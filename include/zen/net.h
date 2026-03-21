#ifndef ZEN_NET_H
#define ZEN_NET_H

#include "zen/types.h"
#include "zen/config.h"

/* ── Address Families ── */
#define ZEN_AF_UNIX     1
#define ZEN_AF_INET     2

/* ── Socket Types ── */
#define ZEN_SOCK_STREAM 1
#define ZEN_SOCK_DGRAM  2

/* ── Protocols ── */
#define ZEN_IPPROTO_IP   0
#define ZEN_IPPROTO_ICMP 1

/* ── Socket States ── */
typedef enum {
    ZEN_SK_CLOSED     = 0,
    ZEN_SK_UNBOUND    = 1,
    ZEN_SK_BOUND      = 2,
    ZEN_SK_LISTENING  = 3,
    ZEN_SK_CONNECTING = 4,
    ZEN_SK_CONNECTED  = 5,
    ZEN_SK_CLOSING    = 6
} zen_sock_state_t;

/* ── Socket Addresses ── */

typedef struct {
    uint16_t    sun_family;
    char        sun_path[ZEN_UNIX_PATH_MAX + 1];
} zen_sockaddr_un_t;

typedef struct {
    uint16_t    sin_family;
    uint16_t    sin_port;
    uint32_t    sin_addr;
} zen_sockaddr_in_t;

typedef struct {
    uint16_t    sa_family;
} zen_sockaddr_t;

/* ── Socket Buffer ── */
#define ZEN_SKBUF_DATA_SIZE  (ZEN_PAGE_SIZE - 32)

typedef struct {
    uint32_t           len;
    uint32_t           offset;
    uint32_t           frame;
    uint32_t           next;
    zen_sockaddr_in_t  src_inet;
    zen_sockaddr_un_t  src_unix;
} zen_sk_buff_t;

/* ── Receive Queue ── */
typedef struct {
    uint32_t    head;
    uint32_t    tail;
    uint32_t    count;
} zen_sk_queue_t;

/* ── Socket Structure ── */
typedef struct {
    uint16_t            family;
    uint16_t            type;
    uint16_t            protocol;
    zen_sock_state_t    state;

    union {
        zen_sockaddr_un_t   un;
        zen_sockaddr_in_t   in;
    } local_addr;

    union {
        zen_sockaddr_un_t   un;
        zen_sockaddr_in_t   in;
    } peer_addr;

    zen_sk_queue_t      recv_q;

    uint32_t            backlog_queue[ZEN_LISTEN_BACKLOG];
    uint32_t            backlog_count;

    zen_pid_t           owner_pid;
    uint32_t            ref_count;
    uint32_t            peer_sock_idx;
    bool                peer_closed;

    /* External socket backing (HAL network driver) */
    int32_t             host_slot;          /* HAL net slot, -1 = loopback */
    bool                ext_connect_pending;
    bool                ext_readable;
    bool                ext_writable;
} zen_socket_t;

/* ── Network Interface ── */
typedef struct {
    char        name[8];
    uint32_t    addr;
    uint32_t    mtu;
    uint64_t    tx_packets;
    uint64_t    rx_packets;
    uint64_t    tx_bytes;
    uint64_t    rx_bytes;
} zen_netif_t;

/* ── Net Subsystem Interface ── */
void        net_init(void);
void        net_shutdown(void);

/* Socket operations */
int32_t     net_socket(uint16_t family, uint16_t type, uint16_t protocol);
int32_t     net_bind(uint32_t sock_idx, const zen_sockaddr_t *addr,
                     uint32_t addrlen);
int32_t     net_listen(uint32_t sock_idx, uint32_t backlog);
int32_t     net_accept(uint32_t sock_idx, zen_sockaddr_t *addr,
                       uint32_t *addrlen);
int32_t     net_connect(uint32_t sock_idx, const zen_sockaddr_t *addr,
                        uint32_t addrlen);
zen_ssize_t net_send(uint32_t sock_idx, const void *buf, uint32_t len,
                     uint32_t flags);
zen_ssize_t net_recv(uint32_t sock_idx, void *buf, uint32_t len,
                     uint32_t flags);
int32_t     net_close(uint32_t sock_idx);

/* Query for scheduler wake logic */
bool        net_socket_has_data(uint32_t sock_idx);

/* Poll external sockets (called from kernel tick) */
void        net_poll_external(void);

/* Interface stats (for shell) */
const zen_netif_t  *net_get_loopback(void);
const zen_netif_t  *net_get_eth0(void);
const zen_socket_t *net_get_socket_table(void);

#endif /* ZEN_NET_H */
