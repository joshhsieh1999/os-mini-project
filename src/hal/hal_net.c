#define _GNU_SOURCE
#include "zen/hal.h"
#include "zen/errno.h"
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <time.h>

/* ── Slot Table ── */

#define HAL_NET_MAX_SLOTS  ZEN_HAL_NET_MAX_SLOTS

typedef struct {
    int   fd;           /* Real POSIX fd, -1 = unused */
    bool  listening;
    bool  connected;
} hal_net_slot_t;

static hal_net_slot_t g_net_slots[HAL_NET_MAX_SLOTS];

/* ── Helpers ── */

static int32_t posix_to_zen(int err)
{
    switch (err) {
    case EAGAIN:
#if EAGAIN != EWOULDBLOCK
    case EWOULDBLOCK:
#endif
        return ZEN_EAGAIN;
    case ECONNREFUSED:  return ZEN_ECONNREFUSED;
    case EADDRINUSE:    return ZEN_EADDRINUSE;
    case ENOTCONN:      return ZEN_ENOTCONN;
    case EISCONN:       return ZEN_EISCONN;
    case EPIPE:         return ZEN_EPIPE;
    case ENOBUFS:
    case ENOMEM:        return ZEN_ENOBUFS;
    case EBADF:         return ZEN_EBADF;
    case EINVAL:        return ZEN_EINVAL;
    case EFAULT:        return ZEN_EFAULT;
    case ETIMEDOUT:     return ZEN_ETIMEDOUT;
    case EHOSTUNREACH:  return ZEN_EHOSTUNREACH;
    case ENETUNREACH:   return ZEN_ENETUNREACH;
    default:            return ZEN_EINVAL;
    }
}

static int32_t slot_alloc(void)
{
    for (uint32_t i = 0; i < HAL_NET_MAX_SLOTS; i++) {
        if (g_net_slots[i].fd < 0) return (int32_t)i;
    }
    return ZEN_ENOMEM;
}

static int set_nonblock(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

/* ── Lifecycle ── */

int32_t hal_net_init(void)
{
    for (uint32_t i = 0; i < HAL_NET_MAX_SLOTS; i++) {
        g_net_slots[i].fd = -1;
        g_net_slots[i].listening = false;
        g_net_slots[i].connected = false;
    }
    return ZEN_OK;
}

void hal_net_shutdown(void)
{
    for (uint32_t i = 0; i < HAL_NET_MAX_SLOTS; i++) {
        if (g_net_slots[i].fd >= 0) {
            close(g_net_slots[i].fd);
            g_net_slots[i].fd = -1;
        }
    }
}

/* ── Socket Lifecycle ── */

int32_t hal_net_socket(int domain, int type, int protocol)
{
    int32_t slot = slot_alloc();
    if (slot < 0) return slot;

    int fd = socket(domain, type, protocol);
    if (fd < 0) return posix_to_zen(errno);

    if (set_nonblock(fd) < 0) {
        close(fd);
        return ZEN_EINVAL;
    }

    g_net_slots[slot].fd = fd;
    g_net_slots[slot].listening = false;
    g_net_slots[slot].connected = false;
    return slot;
}

int32_t hal_net_close(int32_t slot)
{
    if (slot < 0 || (uint32_t)slot >= HAL_NET_MAX_SLOTS) return ZEN_EINVAL;
    if (g_net_slots[slot].fd < 0) return ZEN_EBADF;
    close(g_net_slots[slot].fd);
    g_net_slots[slot].fd = -1;
    g_net_slots[slot].listening = false;
    g_net_slots[slot].connected = false;
    return ZEN_OK;
}

/* ── Client Operations ── */

int32_t hal_net_connect(int32_t slot, uint32_t addr, uint16_t port)
{
    if (slot < 0 || (uint32_t)slot >= HAL_NET_MAX_SLOTS) return ZEN_EINVAL;
    if (g_net_slots[slot].fd < 0) return ZEN_EBADF;

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(port);
    sin.sin_addr.s_addr = htonl(addr);

    int rc = connect(g_net_slots[slot].fd, (struct sockaddr *)&sin, sizeof(sin));
    if (rc == 0) {
        g_net_slots[slot].connected = true;
        return ZEN_OK;
    }
    if (errno == EINPROGRESS) {
        return ZEN_EAGAIN;  /* Connect in progress — poll for writable */
    }
    return posix_to_zen(errno);
}

int32_t hal_net_connect_result(int32_t slot)
{
    if (slot < 0 || (uint32_t)slot >= HAL_NET_MAX_SLOTS) return ZEN_EINVAL;
    if (g_net_slots[slot].fd < 0) return ZEN_EBADF;

    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(g_net_slots[slot].fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0) {
        return posix_to_zen(errno);
    }
    if (err != 0) {
        return posix_to_zen(err);
    }
    g_net_slots[slot].connected = true;
    return ZEN_OK;
}

zen_ssize_t hal_net_send(int32_t slot, const void *buf, uint32_t len)
{
    if (slot < 0 || (uint32_t)slot >= HAL_NET_MAX_SLOTS) return ZEN_EINVAL;
    if (g_net_slots[slot].fd < 0) return ZEN_EBADF;

    ssize_t n = send(g_net_slots[slot].fd, buf, len, MSG_NOSIGNAL);
    if (n < 0) return posix_to_zen(errno);
    return (zen_ssize_t)n;
}

zen_ssize_t hal_net_recv(int32_t slot, void *buf, uint32_t len)
{
    if (slot < 0 || (uint32_t)slot >= HAL_NET_MAX_SLOTS) return ZEN_EINVAL;
    if (g_net_slots[slot].fd < 0) return ZEN_EBADF;

    ssize_t n = recv(g_net_slots[slot].fd, buf, len, 0);
    if (n < 0) return posix_to_zen(errno);
    return (zen_ssize_t)n;  /* 0 = peer closed (EOF) */
}

/* ── Server Operations ── */

int32_t hal_net_bind(int32_t slot, uint32_t addr, uint16_t port)
{
    if (slot < 0 || (uint32_t)slot >= HAL_NET_MAX_SLOTS) return ZEN_EINVAL;
    if (g_net_slots[slot].fd < 0) return ZEN_EBADF;

    int opt = 1;
    setsockopt(g_net_slots[slot].fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = htons(port);
    sin.sin_addr.s_addr = htonl(addr);

    if (bind(g_net_slots[slot].fd, (struct sockaddr *)&sin, sizeof(sin)) < 0) {
        return posix_to_zen(errno);
    }
    return ZEN_OK;
}

int32_t hal_net_listen(int32_t slot, int backlog)
{
    if (slot < 0 || (uint32_t)slot >= HAL_NET_MAX_SLOTS) return ZEN_EINVAL;
    if (g_net_slots[slot].fd < 0) return ZEN_EBADF;

    if (listen(g_net_slots[slot].fd, backlog) < 0) {
        return posix_to_zen(errno);
    }
    g_net_slots[slot].listening = true;
    return ZEN_OK;
}

int32_t hal_net_accept(int32_t slot, uint32_t *peer_addr, uint16_t *peer_port)
{
    if (slot < 0 || (uint32_t)slot >= HAL_NET_MAX_SLOTS) return ZEN_EINVAL;
    if (g_net_slots[slot].fd < 0) return ZEN_EBADF;

    struct sockaddr_in sin;
    socklen_t slen = sizeof(sin);
    int fd = accept(g_net_slots[slot].fd, (struct sockaddr *)&sin, &slen);
    if (fd < 0) return posix_to_zen(errno);

    if (set_nonblock(fd) < 0) {
        close(fd);
        return ZEN_EINVAL;
    }

    /* Allocate a new slot for the accepted connection */
    int32_t new_slot = slot_alloc();
    if (new_slot < 0) {
        close(fd);
        return new_slot;
    }

    g_net_slots[new_slot].fd = fd;
    g_net_slots[new_slot].listening = false;
    g_net_slots[new_slot].connected = true;

    if (peer_addr) *peer_addr = ntohl(sin.sin_addr.s_addr);
    if (peer_port) *peer_port = ntohs(sin.sin_port);
    return new_slot;
}

/* ── Polling ── */

int32_t hal_net_poll(uint32_t *readable_mask, uint32_t *writable_mask)
{
    struct pollfd fds[HAL_NET_MAX_SLOTS];
    int slot_map[HAL_NET_MAX_SLOTS];
    int nfds = 0;

    *readable_mask = 0;
    *writable_mask = 0;

    for (uint32_t i = 0; i < HAL_NET_MAX_SLOTS; i++) {
        if (g_net_slots[i].fd < 0) continue;
        fds[nfds].fd = g_net_slots[i].fd;
        fds[nfds].events = POLLIN | POLLOUT;
        fds[nfds].revents = 0;
        slot_map[nfds] = i;
        nfds++;
    }

    if (nfds == 0) return ZEN_OK;

    int rc = poll(fds, (nfds_t)nfds, 0);  /* Non-blocking */
    if (rc <= 0) return ZEN_OK;

    for (int i = 0; i < nfds; i++) {
        int s = slot_map[i];
        if (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
            *readable_mask |= (1U << s);
        }
        if (fds[i].revents & POLLOUT) {
            *writable_mask |= (1U << s);
        }
    }
    return ZEN_OK;
}

/* ── DNS Resolution ── */

int32_t hal_net_resolve(const char *hostname, uint32_t *out_addr)
{
    if (!hostname || !out_addr) return ZEN_EINVAL;

    struct addrinfo hints, *res;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    int rc = getaddrinfo(hostname, NULL, &hints, &res);
    if (rc != 0) return ZEN_ENOENT;

    struct sockaddr_in *sin = (struct sockaddr_in *)res->ai_addr;
    *out_addr = ntohl(sin->sin_addr.s_addr);
    freeaddrinfo(res);
    return ZEN_OK;
}

/* ── Monotonic Clock ── */

uint64_t hal_clock_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}
