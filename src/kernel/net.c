#include "zen/net.h"
#include "zen/hal.h"
#include "zen/mmu.h"
#include "zen/process.h"
#include "zen/syscall.h"
#include "zen/kernel.h"
#include "zen/errno.h"
#include <string.h>

/* ── Global State ── */
static zen_socket_t  g_socket_table[ZEN_MAX_SOCKETS];
static zen_sk_buff_t g_skb_pool[ZEN_MAX_SK_BUFFS];
static zen_netif_t   g_loopback;
static zen_netif_t   g_eth0;

/* Port binding: port_map[port] = socket index, 0 = unbound (loopback only) */
static uint16_t      g_inet_port_map[ZEN_MAX_PORTS];

/* ── sk_buff Management ── */

static uint32_t skb_alloc(void)
{
    for (uint32_t i = 1; i < ZEN_MAX_SK_BUFFS; i++) {
        if (g_skb_pool[i].frame == 0) {
            uint32_t frame = mmu_frame_alloc();
            if (frame == 0) return 0;
            memset(&g_skb_pool[i], 0, sizeof(zen_sk_buff_t));
            g_skb_pool[i].frame = frame;
            return i;
        }
    }
    return 0;
}

static void skb_free(uint32_t idx)
{
    if (idx == 0 || idx >= ZEN_MAX_SK_BUFFS) return;
    if (g_skb_pool[idx].frame != 0) {
        mmu_frame_free(g_skb_pool[idx].frame);
    }
    memset(&g_skb_pool[idx], 0, sizeof(zen_sk_buff_t));
}

static zen_ssize_t skb_write_data(uint32_t idx, const void *data, uint32_t len)
{
    if (idx == 0 || idx >= ZEN_MAX_SK_BUFFS) return ZEN_EINVAL;
    zen_sk_buff_t *skb = &g_skb_pool[idx];
    if (len > ZEN_SKBUF_DATA_SIZE) len = ZEN_SKBUF_DATA_SIZE;
    zen_paddr_t paddr = (zen_paddr_t)skb->frame * ZEN_PAGE_SIZE;
    hal_ram_write(paddr, data, len);
    skb->len = len;
    skb->offset = 0;
    return (zen_ssize_t)len;
}

static zen_ssize_t skb_read_data(uint32_t idx, void *data, uint32_t len)
{
    if (idx == 0 || idx >= ZEN_MAX_SK_BUFFS) return ZEN_EINVAL;
    zen_sk_buff_t *skb = &g_skb_pool[idx];
    uint32_t avail = skb->len - skb->offset;
    if (len > avail) len = avail;
    zen_paddr_t paddr = (zen_paddr_t)skb->frame * ZEN_PAGE_SIZE + skb->offset;
    hal_ram_read(data, paddr, len);
    skb->offset += len;
    return (zen_ssize_t)len;
}

/* ── Queue Operations ── */

static int32_t queue_push(zen_sk_queue_t *q, uint32_t skb_idx)
{
    if (q->count >= ZEN_SKBUF_QUEUE_MAX) return ZEN_ENOBUFS;
    g_skb_pool[skb_idx].next = 0;
    if (q->count == 0) {
        q->head = skb_idx;
        q->tail = skb_idx;
    } else {
        g_skb_pool[q->tail].next = skb_idx;
        q->tail = skb_idx;
    }
    q->count++;
    return ZEN_OK;
}

static uint32_t queue_pop(zen_sk_queue_t *q)
{
    if (q->count == 0) return 0;
    uint32_t idx = q->head;
    q->head = g_skb_pool[idx].next;
    q->count--;
    if (q->count == 0) {
        q->head = 0;
        q->tail = 0;
    }
    g_skb_pool[idx].next = 0;
    return idx;
}

static void queue_drain(zen_sk_queue_t *q)
{
    while (q->count > 0) {
        uint32_t idx = queue_pop(q);
        if (idx != 0) skb_free(idx);
    }
}

/* ── Socket Helpers ── */

static uint32_t socket_alloc(void)
{
    for (uint32_t i = 1; i < ZEN_MAX_SOCKETS; i++) {
        if (g_socket_table[i].state == ZEN_SK_CLOSED) {
            return i;
        }
    }
    return 0;
}

static int32_t fd_alloc_socket(uint32_t sock_idx)
{
    zen_pcb_t *proc = sched_current();
    if (!proc) return ZEN_EINVAL;
    for (uint32_t i = 0; i < ZEN_MAX_FD; i++) {
        if (proc->fd_table[i].type == ZEN_FD_NONE) {
            proc->fd_table[i].type     = ZEN_FD_SOCKET;
            proc->fd_table[i].inode    = 0;
            proc->fd_table[i].offset   = 0;
            proc->fd_table[i].flags    = 0;
            proc->fd_table[i].sock_idx = sock_idx;
            return (int32_t)i;
        }
    }
    return ZEN_EBADF;
}

/* Find listening socket by AF_UNIX path */
static uint32_t find_unix_listener(const char *path)
{
    for (uint32_t i = 1; i < ZEN_MAX_SOCKETS; i++) {
        if (g_socket_table[i].family == ZEN_AF_UNIX &&
            g_socket_table[i].state >= ZEN_SK_BOUND &&
            strncmp(g_socket_table[i].local_addr.un.sun_path,
                    path, ZEN_UNIX_PATH_MAX) == 0) {
            return i;
        }
    }
    return 0;
}

/* ── Core Socket Operations ── */

int32_t net_socket(uint16_t family, uint16_t type, uint16_t protocol)
{
    if (family != ZEN_AF_UNIX && family != ZEN_AF_INET) return ZEN_EAFNOSUPPORT;
    if (type != ZEN_SOCK_STREAM && type != ZEN_SOCK_DGRAM) return ZEN_EINVAL;

    uint32_t idx = socket_alloc();
    if (idx == 0) return ZEN_ENOMEM;

    zen_socket_t *sk = &g_socket_table[idx];
    memset(sk, 0, sizeof(*sk));
    sk->family    = family;
    sk->type      = type;
    sk->protocol  = protocol;
    sk->state     = ZEN_SK_UNBOUND;
    sk->ref_count = 1;
    sk->host_slot = -1;

    zen_pcb_t *proc = sched_current();
    if (proc) sk->owner_pid = proc->pid;

    int32_t fd = fd_alloc_socket(idx);
    if (fd < 0) {
        sk->state = ZEN_SK_CLOSED;
        return fd;
    }
    return fd;
}

int32_t net_bind(uint32_t sock_idx, const zen_sockaddr_t *addr,
                 uint32_t addrlen)
{
    if (sock_idx == 0 || sock_idx >= ZEN_MAX_SOCKETS) return ZEN_EINVAL;
    zen_socket_t *sk = &g_socket_table[sock_idx];
    if (sk->state != ZEN_SK_UNBOUND) return ZEN_EINVAL;

    if (sk->family == ZEN_AF_INET) {
        if (addrlen < sizeof(zen_sockaddr_in_t)) return ZEN_EINVAL;
        const zen_sockaddr_in_t *sin = (const zen_sockaddr_in_t *)addr;
        if (sin->sin_port == 0) return ZEN_EINVAL;

        if (sin->sin_addr == ZEN_LOOPBACK_ADDR) {
            /* Loopback-only bind: internal port map */
            if (sin->sin_port >= ZEN_MAX_PORTS) return ZEN_EINVAL;
            if (g_inet_port_map[sin->sin_port] != 0)
                return ZEN_EADDRINUSE;
            sk->local_addr.in = *sin;
            g_inet_port_map[sin->sin_port] = (uint16_t)sock_idx;
        } else {
            /* External bind: delegate to HAL */
            int sock_type = (sk->type == ZEN_SOCK_STREAM) ? 1 : 2;
            int32_t slot = hal_net_socket(2 /* AF_INET */, sock_type,
                                          sk->protocol);
            if (slot < 0) return slot;
            int32_t rc = hal_net_bind(slot, sin->sin_addr, sin->sin_port);
            if (rc < 0) {
                hal_net_close(slot);
                return rc;
            }
            sk->host_slot = slot;
            sk->local_addr.in = *sin;
        }
    } else {
        if (addrlen < sizeof(zen_sockaddr_un_t)) return ZEN_EINVAL;
        const zen_sockaddr_un_t *sun = (const zen_sockaddr_un_t *)addr;
        if (sun->sun_path[0] == '\0') return ZEN_EINVAL;
        if (find_unix_listener(sun->sun_path) != 0)
            return ZEN_EADDRINUSE;
        sk->local_addr.un = *sun;
    }

    sk->state = ZEN_SK_BOUND;
    return ZEN_OK;
}

int32_t net_listen(uint32_t sock_idx, uint32_t backlog)
{
    if (sock_idx == 0 || sock_idx >= ZEN_MAX_SOCKETS) return ZEN_EINVAL;
    zen_socket_t *sk = &g_socket_table[sock_idx];
    if (sk->type != ZEN_SOCK_STREAM) return ZEN_EOPNOTSUPP;
    if (sk->state != ZEN_SK_BOUND) return ZEN_EINVAL;

    if (sk->host_slot >= 0) {
        int32_t rc = hal_net_listen(sk->host_slot, (int)backlog);
        if (rc < 0) return rc;
    }

    sk->state = ZEN_SK_LISTENING;
    sk->backlog_count = 0;
    return ZEN_OK;
}

int32_t net_accept(uint32_t sock_idx, zen_sockaddr_t *addr,
                   uint32_t *addrlen)
{
    if (sock_idx == 0 || sock_idx >= ZEN_MAX_SOCKETS) return ZEN_EINVAL;
    zen_socket_t *sk = &g_socket_table[sock_idx];
    if (sk->type != ZEN_SOCK_STREAM) return ZEN_EOPNOTSUPP;
    if (sk->state != ZEN_SK_LISTENING) return ZEN_EINVAL;

    if (sk->host_slot >= 0) {
        /* ── External accept ── */
        uint32_t peer_addr = 0;
        uint16_t peer_port = 0;
        int32_t new_slot = hal_net_accept(sk->host_slot, &peer_addr,
                                          &peer_port);
        if (new_slot == ZEN_EAGAIN) {
            zen_pcb_t *pcb = sched_current();
            if (!pcb) return ZEN_EINVAL;
            pcb->wait_sock_idx = sock_idx;
            sched_wait_net();
            new_slot = hal_net_accept(sk->host_slot, &peer_addr, &peer_port);
        }
        if (new_slot < 0) return new_slot;

        uint32_t accepted_idx = socket_alloc();
        if (accepted_idx == 0) {
            hal_net_close(new_slot);
            return ZEN_ENOMEM;
        }
        zen_socket_t *ask = &g_socket_table[accepted_idx];
        memset(ask, 0, sizeof(*ask));
        ask->family    = sk->family;
        ask->type      = ZEN_SOCK_STREAM;
        ask->state     = ZEN_SK_CONNECTED;
        ask->host_slot = new_slot;
        ask->ref_count = 1;
        ask->local_addr = sk->local_addr;
        ask->peer_addr.in.sin_family = ZEN_AF_INET;
        ask->peer_addr.in.sin_addr   = peer_addr;
        ask->peer_addr.in.sin_port   = peer_port;

        zen_pcb_t *proc = sched_current();
        if (proc) ask->owner_pid = proc->pid;

        if (addr && addrlen && *addrlen >= sizeof(zen_sockaddr_in_t)) {
            memcpy(addr, &ask->peer_addr.in, sizeof(zen_sockaddr_in_t));
            *addrlen = sizeof(zen_sockaddr_in_t);
        }

        int32_t fd = fd_alloc_socket(accepted_idx);
        if (fd < 0) {
            hal_net_close(new_slot);
            ask->state = ZEN_SK_CLOSED;
            return fd;
        }
        return fd;
    }

    /* ── Loopback accept (existing path) ── */

    /* Block if no pending connections */
    if (sk->backlog_count == 0) {
        zen_pcb_t *pcb = sched_current();
        if (!pcb) return ZEN_EINVAL;
        pcb->wait_sock_idx = sock_idx;
        sched_wait_net();
    }

    if (sk->backlog_count == 0) return ZEN_EAGAIN;

    /* Dequeue from backlog */
    uint32_t accepted_idx = sk->backlog_queue[0];
    for (uint32_t i = 1; i < sk->backlog_count; i++) {
        sk->backlog_queue[i - 1] = sk->backlog_queue[i];
    }
    sk->backlog_count--;

    /* Copy peer address if requested */
    if (addr && addrlen) {
        zen_socket_t *accepted = &g_socket_table[accepted_idx];
        if (accepted->family == ZEN_AF_INET &&
            *addrlen >= sizeof(zen_sockaddr_in_t)) {
            memcpy(addr, &accepted->peer_addr.in, sizeof(zen_sockaddr_in_t));
            *addrlen = sizeof(zen_sockaddr_in_t);
        } else if (accepted->family == ZEN_AF_UNIX &&
                   *addrlen >= sizeof(zen_sockaddr_un_t)) {
            memcpy(addr, &accepted->peer_addr.un, sizeof(zen_sockaddr_un_t));
            *addrlen = sizeof(zen_sockaddr_un_t);
        }
    }

    /* Allocate FD for accepted socket */
    int32_t fd = fd_alloc_socket(accepted_idx);
    if (fd < 0) return fd;
    return fd;
}

int32_t net_connect(uint32_t sock_idx, const zen_sockaddr_t *addr,
                    uint32_t addrlen)
{
    if (sock_idx == 0 || sock_idx >= ZEN_MAX_SOCKETS) return ZEN_EINVAL;
    zen_socket_t *sk = &g_socket_table[sock_idx];
    if (sk->state == ZEN_SK_CONNECTED) return ZEN_EISCONN;

    if (sk->family == ZEN_AF_INET) {
        if (addrlen < sizeof(zen_sockaddr_in_t)) return ZEN_EINVAL;
        const zen_sockaddr_in_t *sin = (const zen_sockaddr_in_t *)addr;

        /* ── External connect: non-loopback destination ── */
        if (sin->sin_addr != ZEN_LOOPBACK_ADDR) {
            int sock_type = (sk->type == ZEN_SOCK_STREAM) ? 1 : 2;
            int32_t slot = hal_net_socket(2 /* AF_INET */, sock_type,
                                          sk->protocol);
            if (slot < 0) return slot;

            int32_t rc = hal_net_connect(slot, sin->sin_addr, sin->sin_port);
            sk->host_slot = slot;
            sk->peer_addr.in = *sin;

            if (sk->type == ZEN_SOCK_DGRAM) {
                /* UDP connect is instant */
                if (rc < 0 && rc != ZEN_EAGAIN) {
                    hal_net_close(slot);
                    sk->host_slot = -1;
                    return rc;
                }
                sk->state = ZEN_SK_CONNECTED;
                return ZEN_OK;
            }

            /* STREAM: handle async connect */
            if (rc == ZEN_EAGAIN) {
                sk->ext_connect_pending = true;
                sk->state = ZEN_SK_CONNECTING;
                zen_pcb_t *pcb = sched_current();
                if (!pcb) {
                    hal_net_close(slot);
                    sk->host_slot = -1;
                    return ZEN_EINVAL;
                }
                pcb->wait_sock_idx = sock_idx;
                sched_wait_net();

                /* Woken: check connect result */
                rc = hal_net_connect_result(slot);
                sk->ext_connect_pending = false;
            }

            if (rc < 0) {
                hal_net_close(slot);
                sk->host_slot = -1;
                sk->state = ZEN_SK_UNBOUND;
                return rc;
            }
            sk->state = ZEN_SK_CONNECTED;
            return ZEN_OK;
        }
    }

    /* ── Loopback / AF_UNIX connect (existing path) ── */

    if (sk->type == ZEN_SOCK_DGRAM) {
        /* DGRAM connect just sets the default peer */
        if (sk->family == ZEN_AF_INET) {
            sk->peer_addr.in = *(const zen_sockaddr_in_t *)addr;
        } else {
            if (addrlen < sizeof(zen_sockaddr_un_t)) return ZEN_EINVAL;
            sk->peer_addr.un = *(const zen_sockaddr_un_t *)addr;
        }
        sk->state = ZEN_SK_CONNECTED;
        return ZEN_OK;
    }

    /* STREAM: find the listening socket */
    uint32_t listen_idx = 0;
    if (sk->family == ZEN_AF_INET) {
        const zen_sockaddr_in_t *sin = (const zen_sockaddr_in_t *)addr;
        if (sin->sin_port > 0 && sin->sin_port < ZEN_MAX_PORTS) {
            listen_idx = g_inet_port_map[sin->sin_port];
        }
    } else {
        if (addrlen < sizeof(zen_sockaddr_un_t)) return ZEN_EINVAL;
        const zen_sockaddr_un_t *sun = (const zen_sockaddr_un_t *)addr;
        for (uint32_t i = 1; i < ZEN_MAX_SOCKETS; i++) {
            if (g_socket_table[i].state == ZEN_SK_LISTENING &&
                g_socket_table[i].family == ZEN_AF_UNIX &&
                strncmp(g_socket_table[i].local_addr.un.sun_path,
                        sun->sun_path, ZEN_UNIX_PATH_MAX) == 0) {
                listen_idx = i;
                break;
            }
        }
    }

    if (listen_idx == 0) return ZEN_ECONNREFUSED;
    zen_socket_t *listener = &g_socket_table[listen_idx];
    if (listener->state != ZEN_SK_LISTENING) return ZEN_ECONNREFUSED;
    if (listener->backlog_count >= ZEN_LISTEN_BACKLOG) return ZEN_EAGAIN;

    /* Auto-bind if unbound */
    if (sk->state == ZEN_SK_UNBOUND && sk->family == ZEN_AF_INET) {
        for (uint16_t p = 200; p < ZEN_MAX_PORTS; p++) {
            if (g_inet_port_map[p] == 0) {
                sk->local_addr.in.sin_family = ZEN_AF_INET;
                sk->local_addr.in.sin_port   = p;
                sk->local_addr.in.sin_addr   = ZEN_LOOPBACK_ADDR;
                g_inet_port_map[p] = (uint16_t)sock_idx;
                sk->state = ZEN_SK_BOUND;
                break;
            }
        }
    }

    /* Create server-side accepted socket */
    uint32_t server_idx = socket_alloc();
    if (server_idx == 0) return ZEN_ENOMEM;

    zen_socket_t *server_sk = &g_socket_table[server_idx];
    memset(server_sk, 0, sizeof(*server_sk));
    server_sk->family         = sk->family;
    server_sk->type           = ZEN_SOCK_STREAM;
    server_sk->state          = ZEN_SK_CONNECTED;
    server_sk->local_addr     = listener->local_addr;
    server_sk->peer_sock_idx  = sock_idx;
    server_sk->ref_count      = 1;
    server_sk->owner_pid      = listener->owner_pid;
    server_sk->host_slot      = -1;

    /* Link the pair */
    sk->peer_sock_idx = server_idx;
    sk->state         = ZEN_SK_CONNECTED;

    if (sk->family == ZEN_AF_INET) {
        sk->peer_addr.in         = listener->local_addr.in;
        server_sk->peer_addr.in  = sk->local_addr.in;
    } else {
        sk->peer_addr.un         = listener->local_addr.un;
        server_sk->peer_addr.un  = sk->local_addr.un;
    }

    /* Add to listener's backlog */
    listener->backlog_queue[listener->backlog_count++] = server_idx;

    return ZEN_OK;
}

zen_ssize_t net_send(uint32_t sock_idx, const void *buf, uint32_t len,
                     uint32_t flags)
{
    (void)flags;
    if (sock_idx == 0 || sock_idx >= ZEN_MAX_SOCKETS) return ZEN_EINVAL;
    zen_socket_t *sk = &g_socket_table[sock_idx];

    /* ── External send ── */
    if (sk->host_slot >= 0) {
        if (sk->state != ZEN_SK_CONNECTED) return ZEN_ENOTCONN;
        zen_ssize_t sent = hal_net_send(sk->host_slot, buf, len);
        if (sent >= 0) {
            g_eth0.tx_packets++;
            g_eth0.tx_bytes += (uint32_t)sent;
        }
        return sent;
    }

    /* ── Loopback send (existing path) ── */

    /* Find destination socket */
    uint32_t dest_idx = 0;

    if (sk->type == ZEN_SOCK_STREAM) {
        if (sk->state != ZEN_SK_CONNECTED) return ZEN_ENOTCONN;
        dest_idx = sk->peer_sock_idx;
        if (dest_idx != 0 && g_socket_table[dest_idx].peer_closed)
            return ZEN_EPIPE;
    } else {
        /* DGRAM: must be connected (has default peer) */
        if (sk->state != ZEN_SK_CONNECTED) return ZEN_ENOTCONN;
        if (sk->family == ZEN_AF_INET) {
            uint16_t port = sk->peer_addr.in.sin_port;
            if (port > 0 && port < ZEN_MAX_PORTS) {
                dest_idx = g_inet_port_map[port];
            }
        } else {
            dest_idx = find_unix_listener(sk->peer_addr.un.sun_path);
        }
    }

    if (dest_idx == 0) return ZEN_ENOTCONN;
    zen_socket_t *dest = &g_socket_table[dest_idx];
    if (dest->state == ZEN_SK_CLOSED) return ZEN_EPIPE;

    /* Allocate and fill sk_buff */
    uint32_t skb_idx = skb_alloc();
    if (skb_idx == 0) return ZEN_ENOBUFS;

    zen_ssize_t written = skb_write_data(skb_idx, buf, len);
    if (written <= 0) {
        skb_free(skb_idx);
        return written;
    }

    /* Store source address for recvfrom */
    if (sk->family == ZEN_AF_INET) {
        g_skb_pool[skb_idx].src_inet = sk->local_addr.in;
    } else {
        g_skb_pool[skb_idx].src_unix = sk->local_addr.un;
    }

    /* Enqueue */
    int32_t rc = queue_push(&dest->recv_q, skb_idx);
    if (rc != ZEN_OK) {
        skb_free(skb_idx);
        return ZEN_ENOBUFS;
    }

    /* Update loopback stats */
    g_loopback.tx_packets++;
    g_loopback.rx_packets++;
    g_loopback.tx_bytes += (uint32_t)written;
    g_loopback.rx_bytes += (uint32_t)written;

    return written;
}

zen_ssize_t net_recv(uint32_t sock_idx, void *buf, uint32_t len,
                     uint32_t flags)
{
    (void)flags;
    if (sock_idx == 0 || sock_idx >= ZEN_MAX_SOCKETS) return ZEN_EINVAL;
    zen_socket_t *sk = &g_socket_table[sock_idx];

    /* ── External recv ── */
    if (sk->host_slot >= 0) {
        if (sk->type == ZEN_SOCK_STREAM && sk->state != ZEN_SK_CONNECTED)
            return ZEN_ENOTCONN;

        zen_ssize_t n = hal_net_recv(sk->host_slot, buf, len);
        if (n == ZEN_EAGAIN) {
            zen_pcb_t *pcb = sched_current();
            if (!pcb) return ZEN_EINVAL;
            pcb->wait_sock_idx = sock_idx;
            sched_wait_net();
            n = hal_net_recv(sk->host_slot, buf, len);
            if (n == ZEN_EAGAIN) return ZEN_EAGAIN;
        }
        if (n > 0) {
            g_eth0.rx_packets++;
            g_eth0.rx_bytes += (uint32_t)n;
        }
        return n;  /* 0 = peer closed, >0 = data, <0 = error */
    }

    /* ── Loopback recv (existing path) ── */

    if (sk->type == ZEN_SOCK_STREAM && sk->state != ZEN_SK_CONNECTED)
        return ZEN_ENOTCONN;

    /* Block if empty */
    if (sk->recv_q.count == 0) {
        /* Check for peer closed */
        if (sk->peer_closed) return 0;

        zen_pcb_t *pcb = sched_current();
        if (!pcb) return ZEN_EINVAL;
        pcb->wait_sock_idx = sock_idx;
        sched_wait_net();

        /* Check again after waking */
        if (sk->recv_q.count == 0) {
            if (sk->peer_closed) return 0;
            return ZEN_EAGAIN;
        }
    }

    uint32_t skb_idx = queue_pop(&sk->recv_q);
    if (skb_idx == 0) return 0;

    zen_ssize_t nread = skb_read_data(skb_idx, buf, len);
    skb_free(skb_idx);
    return nread;
}

int32_t net_close(uint32_t sock_idx)
{
    if (sock_idx == 0 || sock_idx >= ZEN_MAX_SOCKETS) return ZEN_EINVAL;
    zen_socket_t *sk = &g_socket_table[sock_idx];
    if (sk->state == ZEN_SK_CLOSED) return ZEN_EBADF;

    sk->ref_count--;
    if (sk->ref_count > 0) return ZEN_OK;

    /* Close external socket if present */
    if (sk->host_slot >= 0) {
        hal_net_close(sk->host_slot);
        sk->host_slot = -1;
    }

    /* Notify peer for STREAM sockets (loopback only) */
    if (sk->type == ZEN_SOCK_STREAM && sk->peer_sock_idx != 0) {
        zen_socket_t *peer = &g_socket_table[sk->peer_sock_idx];
        peer->peer_closed = true;
        peer->peer_sock_idx = 0;
    }

    /* Release port binding (loopback port map) */
    if (sk->family == ZEN_AF_INET && sk->local_addr.in.sin_port > 0 &&
        sk->local_addr.in.sin_port < ZEN_MAX_PORTS) {
        if (g_inet_port_map[sk->local_addr.in.sin_port] == (uint16_t)sock_idx) {
            g_inet_port_map[sk->local_addr.in.sin_port] = 0;
        }
    }

    /* Drain receive queue */
    queue_drain(&sk->recv_q);

    memset(sk, 0, sizeof(*sk));
    sk->host_slot = -1;  /* 0 would look like valid HAL slot */
    return ZEN_OK;
}

bool net_socket_has_data(uint32_t sock_idx)
{
    if (sock_idx == 0 || sock_idx >= ZEN_MAX_SOCKETS) return false;
    zen_socket_t *sk = &g_socket_table[sock_idx];
    if (sk->state == ZEN_SK_CLOSED) return false;

    /* External socket: check poll flags */
    if (sk->host_slot >= 0) {
        if (sk->ext_readable) return true;
        if (sk->ext_connect_pending && sk->ext_writable) return true;
        return false;
    }

    /* Loopback */
    if (sk->recv_q.count > 0) return true;
    if (sk->state == ZEN_SK_LISTENING && sk->backlog_count > 0) return true;
    if (sk->peer_closed) return true;
    return false;
}

const zen_netif_t *net_get_loopback(void)
{
    return &g_loopback;
}

const zen_netif_t *net_get_eth0(void)
{
    return &g_eth0;
}

const zen_socket_t *net_get_socket_table(void)
{
    return g_socket_table;
}

void net_poll_external(void)
{
    uint32_t readable = 0, writable = 0;
    hal_net_poll(&readable, &writable);

    for (uint32_t i = 1; i < ZEN_MAX_SOCKETS; i++) {
        if (g_socket_table[i].host_slot < 0) continue;
        int32_t slot = g_socket_table[i].host_slot;
        if (slot >= 0 && slot < (int32_t)ZEN_HAL_NET_MAX_SLOTS) {
            g_socket_table[i].ext_readable = (readable >> slot) & 1;
            g_socket_table[i].ext_writable = (writable >> slot) & 1;
        }
    }
}

/* ── Syscall Handlers ── */

static int32_t handle_socket(zen_syscall_args_t *args)
{
    return net_socket((uint16_t)args->args[0], (uint16_t)args->args[1],
                      (uint16_t)args->args[2]);
}

static int32_t handle_bind(zen_syscall_args_t *args)
{
    zen_fd_t fd = (zen_fd_t)args->args[0];
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) return ZEN_EBADF;
    if (proc->fd_table[fd].type != ZEN_FD_SOCKET) return ZEN_EBADF;
    uint32_t sock_idx = proc->fd_table[fd].sock_idx;
    const zen_sockaddr_t *addr = (const zen_sockaddr_t *)args->args[1];
    uint32_t addrlen = (uint32_t)args->args[2];
    return net_bind(sock_idx, addr, addrlen);
}

static int32_t handle_listen(zen_syscall_args_t *args)
{
    zen_fd_t fd = (zen_fd_t)args->args[0];
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) return ZEN_EBADF;
    if (proc->fd_table[fd].type != ZEN_FD_SOCKET) return ZEN_EBADF;
    uint32_t sock_idx = proc->fd_table[fd].sock_idx;
    return net_listen(sock_idx, (uint32_t)args->args[1]);
}

static int32_t handle_accept(zen_syscall_args_t *args)
{
    zen_fd_t fd = (zen_fd_t)args->args[0];
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) return ZEN_EBADF;
    if (proc->fd_table[fd].type != ZEN_FD_SOCKET) return ZEN_EBADF;
    uint32_t sock_idx = proc->fd_table[fd].sock_idx;
    zen_sockaddr_t *addr = (zen_sockaddr_t *)args->args[1];
    uint32_t *addrlen = (uint32_t *)args->args[2];
    return net_accept(sock_idx, addr, addrlen);
}

static int32_t handle_connect(zen_syscall_args_t *args)
{
    zen_fd_t fd = (zen_fd_t)args->args[0];
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) return ZEN_EBADF;
    if (proc->fd_table[fd].type != ZEN_FD_SOCKET) return ZEN_EBADF;
    uint32_t sock_idx = proc->fd_table[fd].sock_idx;
    const zen_sockaddr_t *addr = (const zen_sockaddr_t *)args->args[1];
    uint32_t addrlen = (uint32_t)args->args[2];
    return net_connect(sock_idx, addr, addrlen);
}

static int32_t handle_send(zen_syscall_args_t *args)
{
    zen_fd_t fd = (zen_fd_t)args->args[0];
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) return ZEN_EBADF;
    if (proc->fd_table[fd].type != ZEN_FD_SOCKET) return ZEN_EBADF;
    uint32_t sock_idx = proc->fd_table[fd].sock_idx;
    const void *buf = (const void *)args->args[1];
    uint32_t len = (uint32_t)args->args[2];
    return net_send(sock_idx, buf, len, 0);
}

static int32_t handle_recv(zen_syscall_args_t *args)
{
    zen_fd_t fd = (zen_fd_t)args->args[0];
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) return ZEN_EBADF;
    if (proc->fd_table[fd].type != ZEN_FD_SOCKET) return ZEN_EBADF;
    uint32_t sock_idx = proc->fd_table[fd].sock_idx;
    void *buf = (void *)args->args[1];
    uint32_t len = (uint32_t)args->args[2];
    return net_recv(sock_idx, buf, len, 0);
}

static int32_t handle_resolve(zen_syscall_args_t *args)
{
    const char *hostname = (const char *)args->args[0];
    uint32_t *out_addr   = (uint32_t *)args->args[1];
    if (!hostname || !out_addr) return ZEN_EINVAL;
    return hal_net_resolve(hostname, out_addr);
}

/* ── Lifecycle ── */

void net_init(void)
{
    memset(g_socket_table, 0, sizeof(g_socket_table));
    memset(g_skb_pool, 0, sizeof(g_skb_pool));
    memset(g_inet_port_map, 0, sizeof(g_inet_port_map));

    /* Initialize host_slot = -1 for all sockets */
    for (uint32_t i = 0; i < ZEN_MAX_SOCKETS; i++) {
        g_socket_table[i].host_slot = -1;
    }

    strncpy(g_loopback.name, "lo", sizeof(g_loopback.name));
    g_loopback.addr       = ZEN_LOOPBACK_ADDR;
    g_loopback.mtu        = ZEN_LOOPBACK_MTU;
    g_loopback.tx_packets = 0;
    g_loopback.rx_packets = 0;
    g_loopback.tx_bytes   = 0;
    g_loopback.rx_bytes   = 0;

    strncpy(g_eth0.name, "eth0", sizeof(g_eth0.name));
    g_eth0.addr       = 0;
    g_eth0.mtu        = ZEN_ETH0_MTU;
    g_eth0.tx_packets = 0;
    g_eth0.rx_packets = 0;
    g_eth0.tx_bytes   = 0;
    g_eth0.rx_bytes   = 0;

    syscall_register(ZEN_SYS_SOCKET,  handle_socket);
    syscall_register(ZEN_SYS_BIND,    handle_bind);
    syscall_register(ZEN_SYS_LISTEN,  handle_listen);
    syscall_register(ZEN_SYS_ACCEPT,  handle_accept);
    syscall_register(ZEN_SYS_CONNECT, handle_connect);
    syscall_register(ZEN_SYS_SEND,    handle_send);
    syscall_register(ZEN_SYS_RECV,    handle_recv);
    syscall_register(ZEN_SYS_RESOLVE, handle_resolve);
}

void net_shutdown(void)
{
    /* Close external sockets first */
    for (uint32_t i = 1; i < ZEN_MAX_SOCKETS; i++) {
        if (g_socket_table[i].host_slot >= 0) {
            hal_net_close(g_socket_table[i].host_slot);
            g_socket_table[i].host_slot = -1;
        }
    }

    for (uint32_t i = 1; i < ZEN_MAX_SOCKETS; i++) {
        if (g_socket_table[i].state != ZEN_SK_CLOSED) {
            queue_drain(&g_socket_table[i].recv_q);
        }
    }

    for (uint32_t i = 1; i < ZEN_MAX_SK_BUFFS; i++) {
        if (g_skb_pool[i].frame != 0) {
            mmu_frame_free(g_skb_pool[i].frame);
        }
    }

    memset(g_socket_table, 0, sizeof(g_socket_table));
    memset(g_skb_pool, 0, sizeof(g_skb_pool));
    memset(g_inet_port_map, 0, sizeof(g_inet_port_map));
}
