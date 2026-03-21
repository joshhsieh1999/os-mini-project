# ZenOS Networking

## Overview

ZenOS implements a dual-path networking stack that supports both in-memory
loopback communication between simulated processes and real internet
connectivity through the host operating system. The design follows Linux
conventions — BSD socket API, layered architecture, sk_buff-based packet
queuing — while adapting them for a single-process, cooperatively/preemptively
scheduled kernel emulator.

## Architecture

```
┌──────────────────────────────────────────────────┐
│  User Processes (nc, wget, ping, dns)            │
│  - zen_syscall(ZEN_SYS_SOCKET, ...)              │
│  - zen_syscall(ZEN_SYS_CONNECT, ...)             │
│  - zen_syscall(ZEN_SYS_SEND / RECV, ...)         │
├──────────────────────────────────────────────────┤
│  Syscall Dispatch Layer                          │
│  - handle_socket, handle_bind, handle_connect    │
│  - handle_send, handle_recv, handle_accept       │
│  - handle_resolve (DNS)                          │
├──────────────────────────────────────────────────┤
│  Kernel Net Layer  (src/kernel/net.c)            │
│  ┌─────────────────┬──────────────────────┐      │
│  │ Loopback Path   │   External Path      │      │
│  │ (127.0.0.1)     │   (everything else)  │      │
│  │                 │                      │      │
│  │ sk_buff queues  │   hal_net_*() calls  │      │
│  │ in MMU frames   │   to HAL driver      │      │
│  │ port_map[256]   │   host_slot tracking │      │
│  └─────────────────┴──────────────────────┘      │
│                                                  │
│  Interfaces: lo (127.0.0.1, MTU 65536)           │
│              eth0 (external,  MTU 1500)          │
├──────────────────────────────────────────────────┤
│  HAL Network Driver  (src/hal/hal_net.c)         │
│  - Real POSIX socket/connect/send/recv/close     │
│  - Non-blocking I/O (O_NONBLOCK on all FDs)      │
│  - getaddrinfo() for DNS resolution              │
│  - poll() for readiness checking                 │
│  - Error mapping: errno → ZEN_E* codes           │
└──────────────────────────────────────────────────┘
```

## Routing: Loopback vs External

Every socket operation makes a routing decision based on the destination
address:

| Destination       | Path     | Mechanism                          |
|-------------------|----------|------------------------------------|
| `127.0.0.1`       | Loopback | In-memory sk_buff queues           |
| `AF_UNIX` (paths) | Loopback | In-memory sk_buff queues           |
| Any other address  | External | Real POSIX sockets via HAL driver  |

The routing decision happens at bind/connect time. Once a socket is routed,
all subsequent send/recv calls follow that path. The `host_slot` field in
`zen_socket_t` tracks this: `-1` means loopback, `>= 0` means an external
HAL driver slot.

### Comparison with Linux

In Linux, the routing decision is made by the kernel's routing table and
forwarded to the appropriate network device driver (`lo`, `eth0`, etc.).
ZenOS simplifies this to a single `if (addr == 127.0.0.1)` check — there is
no routing table, ARP, or IP forwarding. The conceptual layering is the same:
socket layer → routing → device driver.

## Socket API

### Syscalls

| Syscall            | Number | Arguments                          |
|--------------------|--------|------------------------------------|
| `ZEN_SYS_SOCKET`   | 12     | family, type, protocol             |
| `ZEN_SYS_BIND`     | 13     | fd, addr_ptr, addrlen              |
| `ZEN_SYS_LISTEN`   | 14     | fd, backlog                        |
| `ZEN_SYS_ACCEPT`   | 15     | fd, addr_ptr, addrlen              |
| `ZEN_SYS_CONNECT`  | 16     | fd, addr_ptr, addrlen              |
| `ZEN_SYS_SEND`     | 17     | fd, buf_ptr, len                   |
| `ZEN_SYS_RECV`     | 18     | fd, buf_ptr, len                   |
| `ZEN_SYS_RESOLVE`  | 19     | hostname_ptr, out_addr_ptr         |

These mirror the Linux socket syscalls (`socket`, `bind`, `listen`, `accept`,
`connect`, `sendto`, `recvfrom`). ZenOS omits `sendto`/`recvfrom` variants
and flags — `send` and `recv` always use the connected peer address.

### Address Families and Socket Types

```
ZEN_AF_UNIX  = 1    (Unix domain — loopback only)
ZEN_AF_INET  = 2    (IPv4)

ZEN_SOCK_STREAM = 1  (TCP-like reliable streams)
ZEN_SOCK_DGRAM  = 2  (UDP-like datagrams)

ZEN_IPPROTO_IP   = 0  (default protocol)
ZEN_IPPROTO_ICMP = 1  (ICMP — used by ping)
```

### Socket States

```
CLOSED ──socket()──→ UNBOUND ──bind()──→ BOUND
                                          │
                        ┌─── listen() ────┘
                        ▼
                    LISTENING ──accept()──→ CONNECTED (new socket)

UNBOUND/BOUND ──connect()──→ CONNECTING ──(async complete)──→ CONNECTED
                                  │
                                  └── (loopback: immediate) ──→ CONNECTED
```

The `CONNECTING` state only appears for external TCP sockets where the POSIX
`connect()` returns `EINPROGRESS`. Loopback connections complete synchronously.

### Comparison with Linux

Linux defines more socket states (e.g., `TCP_SYN_SENT`, `TCP_ESTABLISHED`,
`TCP_FIN_WAIT1`, etc.) because it implements the full TCP state machine.
ZenOS collapses these into six states since the TCP protocol handling is
delegated to the host kernel for external sockets, and loopback sockets
have no wire protocol at all.

## Loopback Path — In-Memory Packet Queuing

### sk_buff (Socket Buffer)

Loopback data transfer uses `zen_sk_buff_t` structures, named after Linux's
`struct sk_buff`. Each sk_buff holds one packet's payload in an MMU frame:

```c
typedef struct zen_sk_buff {
    uint32_t    len;        // payload length
    uint32_t    offset;     // read position (partial reads)
    int32_t     frame;      // MMU frame number (-1 = unused)
    int32_t     next;       // linked list (queue linkage)
    uint32_t    src_inet;   // source IPv4 address
    char        src_unix[ZEN_UNIX_PATH_MAX + 1];
} zen_sk_buff_t;
```

Maximum payload per buffer: `ZEN_SKBUF_DATA_SIZE = ZEN_PAGE_SIZE - 32 = 4064` bytes.

### Receive Queue

Each socket has a receive queue (`zen_sk_queue_t`) — a singly-linked list of
sk_buff indices, capped at `ZEN_SKBUF_QUEUE_MAX = 8` entries:

```
Socket recv_q:
  head ──→ [skb_0] ──→ [skb_1] ──→ [skb_2] ──→ NULL
                                       ↑
                                      tail
```

### Data Flow (STREAM, Loopback)

```
Sender Process                          Receiver Process
─────────────                          ─────────────────
zen_syscall(SEND, fd, buf, len)
  │
  ▼
net_send()
  │ allocate sk_buff
  │ copy data from sender → MMU frame
  │ push sk_buff onto peer socket's recv_q
  │ (via peer_sock_idx linkage)
  │
  └──────────────────────────────────→ recv_q.count++
                                        │
                                        │ (scheduler wakes receiver)
                                        ▼
                                      net_recv()
                                        │ pop sk_buff from recv_q
                                        │ copy data from MMU frame → receiver
                                        │ free sk_buff and MMU frame
                                        ▼
                                      data delivered
```

### Comparison with Linux

Linux's `sk_buff` is the central data structure of the entire networking
stack — every packet traverses the stack as an `sk_buff`, carrying headers,
checksums, and routing metadata. ZenOS's version is far simpler: it stores
only the payload (no headers) and only exists on the loopback path. External
packets never touch an sk_buff — they go directly to POSIX sockets via the
HAL.

In Linux, loopback traffic still goes through the full IP stack (routing,
netfilter, checksums). In ZenOS, loopback bypasses everything — data is
copied directly from sender's buffer into an MMU frame and linked to the
receiver's queue.

## External Path — HAL Network Driver

### Design Principle

The HAL boundary is sacred in ZenOS: the kernel never calls POSIX APIs
directly. All real socket operations go through `hal_net_*()` functions in
`src/hal/hal_net.c`. This mirrors how a real OS kernel talks to a NIC
driver — the kernel issues commands and the driver translates them into
hardware operations.

### Slot Table

The HAL maintains a fixed array of 32 slots (`ZEN_HAL_NET_MAX_SLOTS`), each
holding a real POSIX file descriptor:

```c
typedef struct {
    int   fd;          // real POSIX fd, -1 = unused
    bool  listening;   // bound + listening
    bool  connected;   // connection established
} hal_net_slot_t;
```

When the kernel calls `hal_net_socket()`, the HAL allocates a slot, calls the
real `socket()`, sets `O_NONBLOCK` via `fcntl()`, and returns the slot index.
The kernel stores this slot index in `zen_socket_t.host_slot`.

### Non-Blocking I/O

All HAL sockets are non-blocking. This is essential because ZenOS is a
single-threaded cooperative/preemptive scheduler — a blocking `recv()` would
freeze the entire system. Instead:

1. `hal_net_recv()` returns `ZEN_EAGAIN` if no data is available
2. The kernel puts the calling process to sleep (`sched_wait_net()`)
3. On each scheduler tick, `net_poll_external()` calls `hal_net_poll()`
4. When the socket becomes readable, the scheduler wakes the process
5. `hal_net_recv()` is retried and succeeds

### Polling Integration

```c
// Called from kernel_tick() every scheduler tick
void net_poll_external(void)
{
    uint32_t readable = 0, writable = 0;
    hal_net_poll(&readable, &writable);  // Non-blocking poll(2)

    // Update flags on all external sockets
    for each socket with host_slot >= 0:
        socket.ext_readable = (readable >> slot) & 1
        socket.ext_writable = (writable >> slot) & 1
}
```

The scheduler's `sched_tick()` checks `net_socket_has_data()` for each
waiting process. For external sockets, this returns `ext_readable` (or
`ext_writable` for pending connects).

### Comparison with Linux

In Linux, the network driver raises a hardware interrupt (IRQ) when a
packet arrives. The kernel's interrupt handler invokes NAPI (New API)
polling to batch-process received packets, then wakes processes blocked
in `poll()`/`epoll()`.

ZenOS simulates this with software polling: `net_poll_external()` runs
on every scheduler tick and uses POSIX `poll()` with timeout=0 to check
all active file descriptors. This is analogous to NAPI polling mode but
driven by the scheduler timer instead of hardware interrupts.

### Error Mapping

The HAL translates POSIX `errno` values to ZenOS error codes:

| POSIX errno     | ZenOS code          |
|-----------------|---------------------|
| `EAGAIN`        | `ZEN_EAGAIN (-5)`   |
| `ECONNREFUSED`  | `ZEN_ECONNREFUSED`  |
| `EADDRINUSE`    | `ZEN_EADDRINUSE`    |
| `ENOTCONN`      | `ZEN_ENOTCONN`      |
| `EISCONN`       | `ZEN_EISCONN`       |
| `EPIPE`         | `ZEN_EPIPE`         |
| `ETIMEDOUT`     | `ZEN_ETIMEDOUT`     |
| `EHOSTUNREACH`  | `ZEN_EHOSTUNREACH`  |
| `ENETUNREACH`   | `ZEN_ENETUNREACH`   |

### Byte Order

The HAL handles all byte-order conversions (`htons`, `htonl`, `ntohs`,
`ntohl`) internally. The kernel always works in host byte order.

## Network Interfaces

ZenOS tracks two virtual network interfaces with Linux-style counters:

| Interface | Address     | MTU    | Purpose               |
|-----------|-------------|--------|-----------------------|
| `lo`      | 127.0.0.1   | 65536  | Loopback (in-memory)  |
| `eth0`    | (external)  | 1500   | Real internet via HAL |

Both interfaces maintain `tx_packets`, `rx_packets`, `tx_bytes`, and
`rx_bytes` counters, visible via the `ifconfig` shell command. Loopback
counts both TX and RX for each send (since the packet never leaves the
host). External traffic updates `eth0` counters.

### Comparison with Linux

Linux network interfaces (`struct net_device`) carry driver callbacks,
hardware addresses, queuing disciplines, and traffic shaping. ZenOS
interfaces are statistics-only structs with no driver callbacks — the
routing decision is hardcoded rather than table-driven.

## DNS Resolution

DNS is handled by the `ZEN_SYS_RESOLVE` syscall, which calls
`hal_net_resolve()` in the HAL. The HAL calls `getaddrinfo()` — this is
a blocking call, acceptable because DNS lookups are brief and ZenOS has
no async DNS infrastructure.

```
Process                  Kernel                  HAL
───────                  ──────                  ───
zen_syscall(RESOLVE,     handle_resolve()        hal_net_resolve()
  "example.com",           │                       │
  &addr)                   └─── delegates ────────→│ getaddrinfo()
                                                   │ extract IPv4
                                                   │ freeaddrinfo()
                           addr = result ←─────────┘
```

### Comparison with Linux

Linux userspace DNS resolution happens entirely in libc (`getaddrinfo` →
`/etc/resolv.conf` → UDP to DNS server). The kernel has no DNS syscall.
ZenOS adds `SYS_RESOLVE` as a convenience syscall since simulated
processes cannot call libc networking functions directly — all network
access must go through the kernel/HAL.

## ICMP Ping

ZenOS implements ping using Linux's unprivileged ICMP socket mechanism:

```c
socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)
```

This creates a datagram socket that the kernel routes as ICMP. The host
Linux kernel handles ICMP protocol details (ID assignment, checksum
verification) while ZenOS constructs the ICMP Echo Request payload:

```
┌──────┬──────┬──────────┬──────┬──────────┬──────────────┐
│ Type │ Code │ Checksum │  ID  │ Sequence │ Data (32 B)  │
│  8   │  0   │ computed │  0   │  seq++   │ pattern fill │
└──────┴──────┴──────────┴──────┴──────────┴──────────────┘
```

RTT is measured using `hal_clock_us()` which wraps `clock_gettime(CLOCK_MONOTONIC)`.

### Comparison with Linux

Linux `ping` traditionally requires root or `CAP_NET_RAW` for raw ICMP
sockets. Since kernel 3.0, Linux supports unprivileged ICMP via
`SOCK_DGRAM + IPPROTO_ICMP` (controlled by `net.ipv4.ping_group_range`).
ZenOS uses this exact mechanism — the ICMP socket created by the HAL is a
real unprivileged ICMP socket on the host.

## Connection Lifecycle Examples

### External TCP Connection (e.g., `wget`)

```
1. socket(AF_INET, SOCK_STREAM, 0)
   → kernel: allocate zen_socket_t, state = UNBOUND

2. resolve("example.com")
   → HAL: getaddrinfo() → 93.184.216.34

3. connect(fd, 93.184.216.34:80)
   → kernel: hal_net_socket() + hal_net_connect()
   → HAL: socket(AF_INET, SOCK_STREAM, 0) + fcntl(O_NONBLOCK)
   → HAL: connect() returns EINPROGRESS → ZEN_EAGAIN
   → kernel: ext_connect_pending = true, sched_wait_net()
   → (scheduler ticks, net_poll_external() sees writable)
   → kernel: hal_net_connect_result() → ZEN_OK
   → state = CONNECTED

4. send(fd, "GET / HTTP/1.0\r\n...")
   → kernel: hal_net_send() → real send()
   → eth0.tx_packets++

5. recv(fd, buf, len)
   → kernel: hal_net_recv() → ZEN_EAGAIN → sched_wait_net()
   → (scheduler ticks, net_poll_external() sees readable)
   → kernel: hal_net_recv() → real recv() → data
   → eth0.rx_packets++

6. close(fd)
   → kernel: hal_net_close() → real close()
   → state = CLOSED, host_slot = -1
```

### Loopback STREAM Connection (e.g., `nc -l` + `nc`)

```
Server:                              Client:
1. socket() → fd=3
2. bind(127.0.0.1:8080)
   → port_map[8080] = sock_idx
3. listen(fd=3)
   → state = LISTENING
4. accept(fd=3)                      1. socket() → fd=3
   → sched_wait_net() (blocks)       2. connect(127.0.0.1:8080)
                                        → auto-bind port 200+
                                        → create server-side socket
                                        → add to listener backlog
   → wakes, pops from backlog           → state = CONNECTED
   → returns fd=4 (accepted)         3. send(fd=3, "hello")
5. recv(fd=4)                           → sk_buff → peer recv_q
   → pops sk_buff → "hello"
```

## Shell Commands

| Command                        | Description                              |
|--------------------------------|------------------------------------------|
| `nc <host> <port> [msg]`      | Connect, send message, print response    |
| `nc -l <port>`                | Listen on loopback, accept one connection|
| `nc -L <port>`                | Listen on 0.0.0.0 (external)             |
| `dns <hostname>`              | Resolve hostname to IP address           |
| `wget <host> [port] [path]`   | HTTP/1.0 GET request                     |
| `ping [-c count] <host>`      | ICMP echo with RTT stats (Enter to stop) |
| `ifconfig`                    | Show lo and eth0 interfaces              |
| `netstat`                     | Show socket table with states            |

## Configuration Constants

```c
ZEN_MAX_SOCKETS       32    // Global socket table size
ZEN_MAX_SK_BUFFS      64    // sk_buff pool size
ZEN_LISTEN_BACKLOG     4    // Max pending connections per listener
ZEN_SKBUF_QUEUE_MAX    8    // Max buffered packets per socket
ZEN_MAX_PORTS        256    // Loopback port map size
ZEN_LOOPBACK_ADDR    0x7F000001U  // 127.0.0.1
ZEN_LOOPBACK_MTU     65536
ZEN_ETH0_MTU         1500
ZEN_HAL_NET_MAX_SLOTS 32   // HAL driver slots for real sockets
ZEN_UNIX_PATH_MAX     63   // Unix domain socket path length
```

## Summary: ZenOS vs Linux Networking

| Aspect             | Linux                            | ZenOS                              |
|--------------------|----------------------------------|------------------------------------|
| Socket API         | POSIX (socket, bind, ...)        | Matching syscalls (ZEN_SYS_*)      |
| Routing            | Routing table + FIB              | Hardcoded 127.0.0.1 check          |
| Loopback           | Full IP stack traversal          | Direct sk_buff queue copy          |
| External I/O       | NIC driver + DMA                 | HAL wrapping POSIX sockets         |
| Packet buffers     | sk_buff (headers + payload)      | sk_buff (payload only, MMU frames) |
| TCP state machine  | Full (SYN/ACK/FIN/RST/...)      | Delegated to host kernel           |
| Polling            | epoll / NAPI interrupts          | poll() on each scheduler tick      |
| DNS                | Userspace libc                   | Kernel syscall (SYS_RESOLVE)       |
| ICMP               | Raw or DGRAM+ICMP                | DGRAM+ICMP (unprivileged)          |
| Interfaces         | net_device with driver callbacks | Statistics-only structs             |
| Address families   | AF_INET, AF_INET6, AF_UNIX, ... | AF_INET, AF_UNIX                   |
| Non-blocking I/O   | Per-FD O_NONBLOCK / epoll       | All HAL sockets forced O_NONBLOCK  |
| Byte order         | Network byte order on wire       | HAL converts; kernel uses host     |

The key architectural insight: ZenOS preserves the *shape* of the Linux
networking stack (layered, driver-based, sk_buff-mediated) while delegating
protocol complexity (TCP, IP, ICMP) to the host kernel. This makes the system
educational — the code reads like a real OS network stack — without requiring
a from-scratch TCP implementation.
