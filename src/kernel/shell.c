#include "zen/shell.h"
#include "zen/process.h"
#include "zen/syscall.h"
#include "zen/vfs.h"
#include "zen/net.h"
#include "zen/mmu.h"
#include "zen/kernel.h"
#include "zen/config.h"
#include "zen/errno.h"
#include <stdio.h>
#include <string.h>

#define SHELL_BUF_SIZE   256
#define SHELL_MAX_ARGS   16

/* ── Tokenizer ── */

static int shell_parse(char *line, char *argv[])
{
    int argc = 0;
    char *p = line;

    while (*p && argc < SHELL_MAX_ARGS) {
        /* Skip whitespace */
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            *p++ = '\0';
        }
        if (*p == '\0') {
            break;
        }
        argv[argc++] = p;
        /* Advance to next whitespace */
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
            p++;
        }
    }
    return argc;
}

/* ── State name helper ── */

static const char *state_name(zen_proc_state_t s)
{
    switch (s) {
    case ZEN_PROC_UNUSED:  return "UNUSED";
    case ZEN_PROC_READY:   return "READY";
    case ZEN_PROC_RUNNING: return "RUNNING";
    case ZEN_PROC_WAITING: return "WAITING";
    case ZEN_PROC_ZOMBIE:  return "ZOMBIE";
    default:               return "???";
    }
}

/* ── Demo worker process ── */

static void demo_worker(void)
{
    int32_t pid = zen_syscall(ZEN_SYS_GETPID, 0, 0, 0, 0);
    printf("[worker %d] started\n", pid);
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    printf("[worker %d] running\n", pid);
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    printf("[worker %d] done\n", pid);
}

/* ── Timeout process ── */

static uint32_t g_timeout_ticks = 0;

static void timeout_process(void)
{
    uint32_t ticks = g_timeout_ticks;
    int32_t pid = zen_syscall(ZEN_SYS_GETPID, 0, 0, 0, 0);
    zen_syscall(ZEN_SYS_SLEEP, (intptr_t)ticks, 0, 0, 0);
    printf("[timeout %d] timer fired!\n", pid);
    fflush(stdout);
}

/* ── Command Handlers ── */

static void cmd_help(int argc, char *argv[]);
static void cmd_ps(int argc, char *argv[]);
static void cmd_create(int argc, char *argv[]);
static void cmd_kill(int argc, char *argv[]);
static void cmd_ls(int argc, char *argv[]);
static void cmd_cat(int argc, char *argv[]);
static void cmd_touch(int argc, char *argv[]);
static void cmd_write(int argc, char *argv[]);
static void cmd_rm(int argc, char *argv[]);
static void cmd_mem(int argc, char *argv[]);
static void cmd_timeout(int argc, char *argv[]);
static void cmd_netstat(int argc, char *argv[]);
static void cmd_ifconfig(int argc, char *argv[]);
static void cmd_nc(int argc, char *argv[]);
static void cmd_dns(int argc, char *argv[]);
static void cmd_wget(int argc, char *argv[]);
static void cmd_ping(int argc, char *argv[]);
static void cmd_shutdown(int argc, char *argv[]);
static void cmd_clear(int argc, char *argv[]);

typedef struct {
    const char *name;
    void (*handler)(int argc, char *argv[]);
    const char *help;
} shell_cmd_t;

static const shell_cmd_t commands[] = {
    { "help",     cmd_help,     "Show this help"                  },
    { "ps",       cmd_ps,       "List processes"                  },
    { "create",   cmd_create,   "Spawn a demo worker process"     },
    { "kill",     cmd_kill,     "kill <pid> — terminate a process"},
    { "ls",       cmd_ls,       "List files in /"                 },
    { "cat",      cmd_cat,      "cat <file> — print file contents"},
    { "touch",    cmd_touch,    "touch <file> — create empty file"},
    { "write",    cmd_write,    "write <file> <text...> — write"  },
    { "rm",       cmd_rm,       "rm <file> — remove a file"       },
    { "mem",      cmd_mem,      "Show memory usage"               },
    { "timeout",  cmd_timeout,  "timeout <sec> — fire after N s" },
    { "netstat",  cmd_netstat,  "Show socket table"               },
    { "ifconfig", cmd_ifconfig, "Show network interfaces"         },
    { "nc",       cmd_nc,       "nc <host> <port> [msg] | -l/-L" },
    { "dns",      cmd_dns,      "dns <host> — resolve hostname"  },
    { "wget",     cmd_wget,     "wget <host> [port] [path]"      },
    { "ping",     cmd_ping,     "ping [-c count] <host>"         },
    { "shutdown", cmd_shutdown, "Shut down ZenOS"                 },
    { "clear",    cmd_clear,    "Clear the screen"                },
    { NULL, NULL, NULL }
};

static void cmd_help(int argc, char *argv[])
{
    (void)argc; (void)argv;
    printf("ZenOS shell commands:\n");
    for (const shell_cmd_t *c = commands; c->name; c++) {
        printf("  %-10s %s\n", c->name, c->help);
    }
}

static void cmd_ps(int argc, char *argv[])
{
    (void)argc; (void)argv;
    zen_pcb_t *table = sched_get_proc_table();
    printf("%-5s %-10s %s\n", "PID", "STATE", "NAME");
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        if (table[i].state != ZEN_PROC_UNUSED) {
            printf("%-5d %-10s %s\n",
                   table[i].pid,
                   state_name(table[i].state),
                   table[i].name);
        }
    }
}

static void cmd_create(int argc, char *argv[])
{
    (void)argc; (void)argv;
    zen_pid_t pid = sched_create_process(demo_worker, "worker");
    if (pid < 0) {
        printf("error: could not create process (%d)\n", pid);
        return;
    }
    printf("created worker process PID %d\n", pid);
    /* Yield 3 times to let the worker run */
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
}

static void cmd_kill(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: kill <pid>\n");
        return;
    }

    int pid = 0;
    for (const char *p = argv[1]; *p; p++) {
        if (*p < '0' || *p > '9') {
            printf("error: invalid PID\n");
            return;
        }
        pid = pid * 10 + (*p - '0');
    }

    if (pid == 1 || pid == 2) {
        printf("error: cannot kill PID %d\n", pid);
        return;
    }

    int32_t rc = sched_kill((zen_pid_t)pid);
    if (rc == ZEN_OK) {
        printf("killed PID %d\n", pid);
    } else {
        printf("error: could not kill PID %d (%d)\n", pid, rc);
    }
}

static void cmd_ls(int argc, char *argv[])
{
    (void)argc; (void)argv;
    zen_inode_t *root = vfs_inode_get(1);
    if (!root) {
        printf("error: cannot read root directory\n");
        return;
    }

    const uint8_t *block = bcache_read(root->blocks[0]);
    if (!block) {
        printf("error: cannot read directory block\n");
        return;
    }

    const zen_dirent_t *entries = (const zen_dirent_t *)block;
    for (uint32_t i = 0; i < ZEN_DIRENTS_PER_BLOCK; i++) {
        if (entries[i].ino != 0) {
            printf("%s\n", entries[i].name);
        }
    }
}

static void cmd_cat(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: cat <file>\n");
        return;
    }

    char path[ZEN_MAX_FILENAME + 2];
    snprintf(path, sizeof(path), "/%s", argv[1]);

    zen_fd_t fd = vfs_open(path, ZEN_O_RDONLY);
    if (fd < 0) {
        printf("error: cannot open '%s' (%d)\n", argv[1], fd);
        return;
    }

    char buf[256];
    zen_ssize_t n;
    while ((n = vfs_read(fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        printf("%s", buf);
    }
    printf("\n");
    vfs_close(fd);
}

static void cmd_touch(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: touch <file>\n");
        return;
    }

    char path[ZEN_MAX_FILENAME + 2];
    snprintf(path, sizeof(path), "/%s", argv[1]);

    zen_fd_t fd = vfs_open(path, ZEN_O_CREAT | ZEN_O_WRONLY);
    if (fd < 0) {
        printf("error: cannot create '%s' (%d)\n", argv[1], fd);
        return;
    }
    vfs_close(fd);
    printf("created '%s'\n", argv[1]);
}

static void cmd_write(int argc, char *argv[])
{
    if (argc < 3) {
        printf("usage: write <file> <text...>\n");
        return;
    }

    char path[ZEN_MAX_FILENAME + 2];
    snprintf(path, sizeof(path), "/%s", argv[1]);

    /* Rejoin argv[2..] into a single string */
    char text[SHELL_BUF_SIZE];
    text[0] = '\0';
    for (int i = 2; i < argc; i++) {
        if (i > 2) {
            strncat(text, " ", sizeof(text) - strlen(text) - 1);
        }
        strncat(text, argv[i], sizeof(text) - strlen(text) - 1);
    }

    zen_fd_t fd = vfs_open(path, ZEN_O_CREAT | ZEN_O_WRONLY | ZEN_O_TRUNC);
    if (fd < 0) {
        printf("error: cannot open '%s' (%d)\n", argv[1], fd);
        return;
    }

    uint32_t len = (uint32_t)strlen(text);
    zen_ssize_t nw = vfs_write(fd, text, len);
    vfs_close(fd);

    if (nw < 0) {
        printf("error: write failed (%d)\n", (int)nw);
    } else {
        printf("wrote %d bytes to '%s'\n", (int)nw, argv[1]);
    }
}

static void cmd_rm(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: rm <file>\n");
        return;
    }

    zen_ino_t ino = vfs_dir_lookup(1, argv[1]);
    if (ino == 0) {
        printf("error: '%s' not found\n", argv[1]);
        return;
    }

    int32_t rc = vfs_dir_unlink(1, argv[1]);
    if (rc != ZEN_OK) {
        printf("error: unlink failed (%d)\n", rc);
        return;
    }
    vfs_inode_free(ino);
    printf("removed '%s'\n", argv[1]);
}

static void cmd_mem(int argc, char *argv[])
{
    (void)argc; (void)argv;
    uint32_t free_frames = mmu_free_frame_count();
    uint32_t total_frames = ZEN_TOTAL_FRAMES;
    printf("frames: %u free / %u total\n", free_frames, total_frames);
    printf("memory: %u KiB free / %u KiB total\n",
           free_frames * (ZEN_PAGE_SIZE / 1024),
           total_frames * (ZEN_PAGE_SIZE / 1024));
}

static void cmd_timeout(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: timeout <seconds>\n");
        return;
    }

    /* Parse seconds */
    uint32_t seconds = 0;
    for (const char *p = argv[1]; *p; p++) {
        if (*p < '0' || *p > '9') {
            printf("error: invalid number\n");
            return;
        }
        seconds = seconds * 10 + (uint32_t)(*p - '0');
    }

    if (seconds == 0) {
        printf("error: seconds must be > 0\n");
        return;
    }

    /* Convert seconds to ticks (1 sec ≈ 1000000/ZEN_TIMER_INTERVAL_US ticks) */
    g_timeout_ticks = seconds * (1000000U / ZEN_TIMER_INTERVAL_US);

    zen_pid_t pid = sched_create_process(timeout_process, "timeout");
    if (pid < 0) {
        printf("error: could not create timeout process (%d)\n", pid);
        return;
    }
    printf("timeout set: PID %d will fire in %u seconds\n", pid, seconds);
}

/* ── IP address helpers ── */

static uint32_t parse_ipv4(const char *s)
{
    uint32_t octets[4] = {0};
    int part = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '.') {
            if (++part > 3) return 0;
        } else if (*p >= '0' && *p <= '9') {
            octets[part] = octets[part] * 10 + (uint32_t)(*p - '0');
            if (octets[part] > 255) return 0;
        } else {
            return 0;
        }
    }
    if (part != 3) return 0;
    return (octets[0] << 24) | (octets[1] << 16) | (octets[2] << 8) | octets[3];
}

static void format_ipv4(uint32_t addr, char *buf, uint32_t size)
{
    snprintf(buf, size, "%u.%u.%u.%u",
             (addr >> 24) & 0xFF, (addr >> 16) & 0xFF,
             (addr >> 8) & 0xFF, addr & 0xFF);
}

/* ── Network helpers ── */

static const char *sock_state_name(zen_sock_state_t s)
{
    switch (s) {
    case ZEN_SK_CLOSED:     return "CLOSED";
    case ZEN_SK_UNBOUND:    return "UNBOUND";
    case ZEN_SK_BOUND:      return "BOUND";
    case ZEN_SK_LISTENING:  return "LISTENING";
    case ZEN_SK_CONNECTING: return "CONNECTING";
    case ZEN_SK_CONNECTED:  return "CONNECTED";
    case ZEN_SK_CLOSING:    return "CLOSING";
    default:                return "???";
    }
}

static void cmd_netstat(int argc, char *argv[])
{
    (void)argc; (void)argv;
    const zen_socket_t *table = net_get_socket_table();
    printf("%-4s %-6s %-6s %-11s %-20s %-20s %s\n",
           "IDX", "FAMILY", "TYPE", "STATE", "LOCAL", "PEER", "EXT");
    for (uint32_t i = 1; i < ZEN_MAX_SOCKETS; i++) {
        if (table[i].state == ZEN_SK_CLOSED) continue;
        const char *fam = table[i].family == ZEN_AF_INET ? "INET" : "UNIX";
        const char *typ = table[i].type == ZEN_SOCK_STREAM ? "STREAM" : "DGRAM";
        char local[24] = "-";
        char peer[24]  = "-";
        if (table[i].family == ZEN_AF_INET) {
            if (table[i].local_addr.in.sin_port > 0) {
                char ip[16];
                format_ipv4(table[i].local_addr.in.sin_addr, ip, sizeof(ip));
                snprintf(local, sizeof(local), "%s:%u",
                         ip, table[i].local_addr.in.sin_port);
            }
            if (table[i].peer_addr.in.sin_port > 0) {
                char ip[16];
                format_ipv4(table[i].peer_addr.in.sin_addr, ip, sizeof(ip));
                snprintf(peer, sizeof(peer), "%s:%u",
                         ip, table[i].peer_addr.in.sin_port);
            }
        } else {
            if (table[i].local_addr.un.sun_path[0])
                snprintf(local, sizeof(local), "%.20s",
                         table[i].local_addr.un.sun_path);
            if (table[i].peer_addr.un.sun_path[0])
                snprintf(peer, sizeof(peer), "%.20s",
                         table[i].peer_addr.un.sun_path);
        }
        printf("%-4u %-6s %-6s %-11s %-20s %-20s %s\n",
               i, fam, typ, sock_state_name(table[i].state), local, peer,
               table[i].host_slot >= 0 ? "yes" : "no");
    }
}

static void cmd_ifconfig(int argc, char *argv[])
{
    (void)argc; (void)argv;
    const zen_netif_t *lo = net_get_loopback();
    printf("%s: flags=<UP,LOOPBACK,RUNNING>\n", lo->name);
    printf("    inet 127.0.0.1  mtu %u\n", lo->mtu);
    printf("    TX packets: %lu  bytes: %lu\n",
           (unsigned long)lo->tx_packets, (unsigned long)lo->tx_bytes);
    printf("    RX packets: %lu  bytes: %lu\n",
           (unsigned long)lo->rx_packets, (unsigned long)lo->rx_bytes);

    const zen_netif_t *eth = net_get_eth0();
    printf("\n%s: flags=<UP,RUNNING>\n", eth->name);
    printf("    mtu %u\n", eth->mtu);
    printf("    TX packets: %lu  bytes: %lu\n",
           (unsigned long)eth->tx_packets, (unsigned long)eth->tx_bytes);
    printf("    RX packets: %lu  bytes: %lu\n",
           (unsigned long)eth->rx_packets, (unsigned long)eth->rx_bytes);
}

/* nc server/client processes */
static uint16_t g_nc_port = 0;
static uint32_t g_nc_addr = 0;
static char     g_nc_msg[128];
static char     g_nc_host[64];

static void nc_server_process(void)
{
    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) { printf("nc: socket failed (%d)\n", fd); return; }

    zen_sockaddr_in_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = ZEN_AF_INET;
    addr.sin_port   = g_nc_port;
    addr.sin_addr   = g_nc_addr;

    int32_t rc = zen_syscall(ZEN_SYS_BIND, fd,
                             (intptr_t)&addr,
                             (intptr_t)sizeof(addr), 0);
    if (rc < 0) { printf("nc: bind failed (%d)\n", rc); return; }

    rc = zen_syscall(ZEN_SYS_LISTEN, fd, (intptr_t)ZEN_LISTEN_BACKLOG, 0, 0);
    if (rc < 0) { printf("nc: listen failed (%d)\n", rc); return; }

    printf("nc: listening on :%u\n", g_nc_port);
    fflush(stdout);

    int32_t client_fd = zen_syscall(ZEN_SYS_ACCEPT, fd, 0, 0, 0);
    if (client_fd < 0) { printf("nc: accept failed (%d)\n", client_fd); return; }

    printf("nc: connection accepted\n");
    fflush(stdout);

    char buf[256];
    int32_t n = zen_syscall(ZEN_SYS_RECV, client_fd,
                            (intptr_t)buf, (intptr_t)(sizeof(buf) - 1), 0);
    if (n > 0) {
        buf[n] = '\0';
        printf("nc: received: %s\n", buf);
    } else {
        printf("nc: recv returned %d\n", n);
    }
    fflush(stdout);

    zen_syscall(ZEN_SYS_CLOSE, client_fd, 0, 0, 0);
    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
}

static void nc_client_process(void)
{
    uint32_t dest_addr = g_nc_addr;

    /* Resolve hostname if not a numeric IP */
    if (dest_addr == 0 && g_nc_host[0] != '\0') {
        int32_t rc = zen_syscall(ZEN_SYS_RESOLVE, (intptr_t)g_nc_host,
                                 (intptr_t)&dest_addr, 0, 0);
        if (rc < 0) {
            printf("nc: resolve '%s' failed (%d)\n", g_nc_host, rc);
            return;
        }
        char ip[16];
        format_ipv4(dest_addr, ip, sizeof(ip));
        printf("nc: resolved %s -> %s\n", g_nc_host, ip);
    }

    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) { printf("nc: socket failed (%d)\n", fd); return; }

    zen_sockaddr_in_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = ZEN_AF_INET;
    addr.sin_port   = g_nc_port;
    addr.sin_addr   = dest_addr;

    int32_t rc = zen_syscall(ZEN_SYS_CONNECT, fd,
                             (intptr_t)&addr,
                             (intptr_t)sizeof(addr), 0);
    if (rc < 0) { printf("nc: connect failed (%d)\n", rc); return; }

    /* Send message */
    uint32_t len = (uint32_t)strlen(g_nc_msg);
    if (len > 0) {
        int32_t nw = zen_syscall(ZEN_SYS_SEND, fd,
                                 (intptr_t)g_nc_msg, (intptr_t)len, 0);
        if (nw > 0) {
            printf("nc: sent %d bytes\n", nw);
        } else {
            printf("nc: send failed (%d)\n", nw);
        }
    }

    /* Receive response */
    char buf[512];
    int32_t n = zen_syscall(ZEN_SYS_RECV, fd,
                            (intptr_t)buf, (intptr_t)(sizeof(buf) - 1), 0);
    if (n > 0) {
        buf[n] = '\0';
        printf("%s", buf);
        /* Keep reading */
        while ((n = zen_syscall(ZEN_SYS_RECV, fd,
                                (intptr_t)buf, (intptr_t)(sizeof(buf) - 1), 0)) > 0) {
            buf[n] = '\0';
            printf("%s", buf);
        }
    }
    printf("\n");
    fflush(stdout);

    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
}

static int shell_parse_uint16(const char *s, uint16_t *out)
{
    uint32_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        v = v * 10 + (uint32_t)(*p - '0');
        if (v > 65535) return -1;
    }
    *out = (uint16_t)v;
    return 0;
}

static void cmd_nc(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: nc -l <port>           (listen on loopback)\n");
        printf("       nc -L <port>           (listen on 0.0.0.0)\n");
        printf("       nc <host> <port> <msg> (connect, send, recv)\n");
        return;
    }

    /* Server modes */
    if (argc >= 3 && (strcmp(argv[1], "-l") == 0 ||
                       strcmp(argv[1], "-L") == 0)) {
        if (shell_parse_uint16(argv[2], &g_nc_port) < 0 || g_nc_port == 0) {
            printf("error: invalid port\n");
            return;
        }
        g_nc_addr = (strcmp(argv[1], "-L") == 0) ? 0 : ZEN_LOOPBACK_ADDR;
        zen_pid_t pid = sched_create_process(nc_server_process, "nc-server");
        if (pid < 0) {
            printf("error: could not create nc server (%d)\n", pid);
            return;
        }
        zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
        return;
    }

    /* Client mode: nc <host> <port> [msg...] */
    if (argc < 3) {
        printf("usage: nc <host> <port> [msg...]\n");
        return;
    }

    /* Parse host — try numeric IP first, otherwise use hostname */
    g_nc_addr = parse_ipv4(argv[1]);
    g_nc_host[0] = '\0';
    if (g_nc_addr == 0) {
        strncpy(g_nc_host, argv[1], sizeof(g_nc_host) - 1);
        g_nc_host[sizeof(g_nc_host) - 1] = '\0';
    }

    if (shell_parse_uint16(argv[2], &g_nc_port) < 0 || g_nc_port == 0) {
        printf("error: invalid port\n");
        return;
    }

    /* Build message from remaining args */
    g_nc_msg[0] = '\0';
    for (int i = 3; i < argc; i++) {
        if (i > 3) strncat(g_nc_msg, " ", sizeof(g_nc_msg) - strlen(g_nc_msg) - 1);
        strncat(g_nc_msg, argv[i], sizeof(g_nc_msg) - strlen(g_nc_msg) - 1);
    }

    zen_pid_t pid = sched_create_process(nc_client_process, "nc-client");
    if (pid < 0) {
        printf("error: could not create nc client (%d)\n", pid);
        return;
    }
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
}

/* ── DNS command ── */

static void cmd_dns(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: dns <hostname>\n");
        return;
    }
    uint32_t addr = 0;
    int32_t rc = zen_syscall(ZEN_SYS_RESOLVE, (intptr_t)argv[1],
                             (intptr_t)&addr, 0, 0);
    if (rc < 0) {
        printf("error: resolve failed (%d)\n", rc);
        return;
    }
    char ip[16];
    format_ipv4(addr, ip, sizeof(ip));
    printf("%s -> %s\n", argv[1], ip);
}

/* ── wget command ── */

static char     g_wget_host[64];
static uint16_t g_wget_port = 0;
static char     g_wget_path[128];

static void wget_process(void)
{
    /* Resolve hostname */
    uint32_t addr = parse_ipv4(g_wget_host);
    if (addr == 0) {
        int32_t rc = zen_syscall(ZEN_SYS_RESOLVE, (intptr_t)g_wget_host,
                                 (intptr_t)&addr, 0, 0);
        if (rc < 0) {
            printf("wget: resolve '%s' failed (%d)\n", g_wget_host, rc);
            return;
        }
    }

    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) { printf("wget: socket failed (%d)\n", fd); return; }

    zen_sockaddr_in_t dest;
    memset(&dest, 0, sizeof(dest));
    dest.sin_family = ZEN_AF_INET;
    dest.sin_port   = g_wget_port;
    dest.sin_addr   = addr;

    int32_t rc = zen_syscall(ZEN_SYS_CONNECT, fd,
                             (intptr_t)&dest, (intptr_t)sizeof(dest), 0);
    if (rc < 0) { printf("wget: connect failed (%d)\n", rc); goto done; }

    /* Send HTTP/1.0 GET */
    char req[256];
    int reqlen = snprintf(req, sizeof(req),
        "GET %s HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n",
        g_wget_path, g_wget_host);

    int32_t nw = zen_syscall(ZEN_SYS_SEND, fd,
                             (intptr_t)req, (intptr_t)reqlen, 0);
    if (nw < 0) { printf("wget: send failed (%d)\n", nw); goto done; }

    /* Receive and print response */
    char buf[512];
    int32_t n;
    while ((n = zen_syscall(ZEN_SYS_RECV, fd,
                            (intptr_t)buf, (intptr_t)(sizeof(buf) - 1), 0)) > 0) {
        buf[n] = '\0';
        printf("%s", buf);
    }
    printf("\n");
    fflush(stdout);

done:
    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
}

static void cmd_wget(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: wget <host> [port] [path]\n");
        return;
    }

    strncpy(g_wget_host, argv[1], sizeof(g_wget_host) - 1);
    g_wget_host[sizeof(g_wget_host) - 1] = '\0';

    g_wget_port = 80;
    if (argc >= 3) {
        shell_parse_uint16(argv[2], &g_wget_port);
    }

    strncpy(g_wget_path, "/", sizeof(g_wget_path));
    if (argc >= 4) {
        strncpy(g_wget_path, argv[3], sizeof(g_wget_path) - 1);
        g_wget_path[sizeof(g_wget_path) - 1] = '\0';
    }

    zen_pid_t pid = sched_create_process(wget_process, "wget");
    if (pid < 0) {
        printf("error: could not create wget process (%d)\n", pid);
        return;
    }
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
}

/* ── ping command ── */

/* ICMP Echo Request/Reply header */
typedef struct {
    uint8_t  type;
    uint8_t  code;
    uint16_t checksum;
    uint16_t id;
    uint16_t sequence;
} __attribute__((packed)) icmp_echo_t;

#define ICMP_ECHO_REQUEST 8
#define ICMP_ECHO_REPLY   0
#define PING_DATA_SIZE    32

static uint16_t icmp_checksum(const void *data, uint32_t len)
{
    const uint16_t *p = (const uint16_t *)data;
    uint32_t sum = 0;
    while (len > 1) {
        sum += *p++;
        len -= 2;
    }
    if (len == 1) {
        sum += *(const uint8_t *)p;
    }
    sum = (sum >> 16) + (sum & 0xFFFF);
    sum += (sum >> 16);
    return (uint16_t)~sum;
}

static char     g_ping_host[64];
static uint32_t g_ping_count = 0;  /* 0 = infinite */

static void ping_process(void)
{
    /* Resolve hostname */
    uint32_t dest_addr = parse_ipv4(g_ping_host);
    if (dest_addr == 0) {
        int32_t rc = zen_syscall(ZEN_SYS_RESOLVE, (intptr_t)g_ping_host,
                                 (intptr_t)&dest_addr, 0, 0);
        if (rc < 0) {
            printf("ping: resolve '%s' failed (%d)\n", g_ping_host, rc);
            return;
        }
    }

    char ip[16];
    format_ipv4(dest_addr, ip, sizeof(ip));
    printf("PING %s (%s): %d data bytes\n", g_ping_host, ip, PING_DATA_SIZE);
    fflush(stdout);

    /* Create ICMP socket (SOCK_DGRAM + IPPROTO_ICMP) */
    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_DGRAM,
                             ZEN_IPPROTO_ICMP, 0);
    if (fd < 0) {
        printf("ping: socket failed (%d)\n", fd);
        return;
    }

    /* Connect to destination (sets default peer for send/recv) */
    zen_sockaddr_in_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = ZEN_AF_INET;
    addr.sin_port   = 0;
    addr.sin_addr   = dest_addr;

    int32_t rc = zen_syscall(ZEN_SYS_CONNECT, fd,
                             (intptr_t)&addr, (intptr_t)sizeof(addr), 0);
    if (rc < 0) {
        printf("ping: connect failed (%d)\n", rc);
        zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
        return;
    }

    uint32_t sent = 0, received = 0;
    uint64_t rtt_total = 0;

    for (uint32_t seq = 0; g_ping_count == 0 || seq < g_ping_count; seq++) {
        /* Build ICMP echo request */
        uint8_t pkt[sizeof(icmp_echo_t) + PING_DATA_SIZE];
        icmp_echo_t *hdr = (icmp_echo_t *)pkt;
        hdr->type     = ICMP_ECHO_REQUEST;
        hdr->code     = 0;
        hdr->checksum = 0;
        hdr->id       = 0;  /* kernel replaces for DGRAM ICMP */
        hdr->sequence = (uint16_t)(seq & 0xFFFF);

        /* Fill data with pattern */
        for (uint32_t i = 0; i < PING_DATA_SIZE; i++) {
            pkt[sizeof(icmp_echo_t) + i] = (uint8_t)(i & 0xFF);
        }

        hdr->checksum = icmp_checksum(pkt, sizeof(pkt));

        uint64_t t0 = hal_clock_us();

        int32_t nw = zen_syscall(ZEN_SYS_SEND, fd,
                                 (intptr_t)pkt, (intptr_t)sizeof(pkt), 0);
        if (nw < 0) {
            printf("ping: send failed (%d)\n", nw);
            break;
        }
        sent++;

        /* Receive reply (blocking — scheduler wakes us when data arrives) */
        uint8_t reply[128];
        int32_t nr = zen_syscall(ZEN_SYS_RECV, fd,
                                 (intptr_t)reply, (intptr_t)sizeof(reply), 0);

        uint64_t t1 = hal_clock_us();

        if (nr < (int32_t)sizeof(icmp_echo_t)) {
            printf("ping: recv failed (%d)\n", nr);
            continue;
        }

        icmp_echo_t *rhdr = (icmp_echo_t *)reply;
        if (rhdr->type == ICMP_ECHO_REPLY) {
            uint64_t rtt = t1 - t0;
            rtt_total += rtt;
            received++;
            printf("%d bytes from %s: seq=%u time=%lu.%03lu ms\n",
                   nr, ip, seq,
                   (unsigned long)(rtt / 1000),
                   (unsigned long)(rtt % 1000));
        } else {
            printf("ping: unexpected ICMP type %u\n", rhdr->type);
        }
        fflush(stdout);

        /* Wait ~1 second between pings */
        if (g_ping_count == 0 || seq + 1 < g_ping_count) {
            zen_syscall(ZEN_SYS_SLEEP,
                        (intptr_t)(1000000U / ZEN_TIMER_INTERVAL_US), 0, 0, 0);
        }
    }

    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);

    /* Print summary */
    printf("\n--- %s ping statistics ---\n", g_ping_host);
    printf("%u packets transmitted, %u received, %u%% packet loss\n",
           sent, received,
           sent > 0 ? ((sent - received) * 100) / sent : 0);
    if (received > 0) {
        uint64_t avg = rtt_total / received;
        printf("rtt avg = %lu.%03lu ms\n",
               (unsigned long)(avg / 1000),
               (unsigned long)(avg % 1000));
    }
    fflush(stdout);
}

static void cmd_ping(int argc, char *argv[])
{
    if (argc < 2) {
        printf("usage: ping [-c count] <host>\n");
        return;
    }

    /* Parse arguments: ping [-c count] <host> */
    g_ping_count = 0;  /* default: infinite */
    const char *host = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            uint32_t v = 0;
            bool valid = true;
            for (const char *p = argv[++i]; *p; p++) {
                if (*p < '0' || *p > '9') { valid = false; break; }
                v = v * 10 + (uint32_t)(*p - '0');
            }
            if (!valid || v == 0) {
                printf("ping: invalid count\n");
                return;
            }
            g_ping_count = v;
        } else {
            host = argv[i];
        }
    }

    if (!host) {
        printf("usage: ping [-c count] <host>\n");
        return;
    }

    strncpy(g_ping_host, host, sizeof(g_ping_host) - 1);
    g_ping_host[sizeof(g_ping_host) - 1] = '\0';

    zen_pid_t pid = sched_create_process(ping_process, "ping");
    if (pid < 0) {
        printf("error: could not create ping process (%d)\n", pid);
        return;
    }

    /* Wait for ping process to exit; pressing Enter stops it */
    zen_pcb_t *pcb = sched_get_pcb(pid);
    while (pcb && pcb->state != ZEN_PROC_UNUSED &&
           pcb->state != ZEN_PROC_ZOMBIE) {
        if (hal_stdin_poll()) {
            /* User pressed a key — stop ping */
            char discard[64];
            hal_stdin_read_line(discard, sizeof(discard));
            sched_kill(pid);
            break;
        }
        zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    }
}

static void cmd_shutdown(int argc, char *argv[])
{
    (void)argc; (void)argv;
    printf("shutting down...\n");
    zen_syscall(ZEN_SYS_SHUTDOWN, 0, 0, 0, 0);
}

static void cmd_clear(int argc, char *argv[])
{
    (void)argc; (void)argv;
    printf("\033[2J\033[H");
    fflush(stdout);
}

/* ── Shell Main Loop ── */

void shell_process(void)
{
    printf("\n");
    printf("  ______          ___  ____\n");
    printf(" |_  /  \\/ _ \\/ _ \\/ __|\n");
    printf("  / /| |\\/| / / | |\\__ \\\n");
    printf(" /___|_|  |_|\\___/|___/\n");
    printf("\n");
    printf("ZenOS interactive shell — type 'help' for commands\n\n");

    for (;;) {
        printf("zen> ");
        fflush(stdout);

        int32_t n = zen_syscall(ZEN_SYS_GETLINE, 0, 0, 0, 0);
        if (n <= 0) {
            /* EOF (Ctrl+D) or error — shut down gracefully */
            printf("\n");
            zen_syscall(ZEN_SYS_SHUTDOWN, 0, 0, 0, 0);
            break;
        }

        char *argv[SHELL_MAX_ARGS];
        int argc = shell_parse(sched_current()->stdin_buf, argv);
        if (argc == 0) {
            continue;
        }

        /* Look up command */
        bool found = false;
        for (const shell_cmd_t *c = commands; c->name; c++) {
            if (strcmp(argv[0], c->name) == 0) {
                c->handler(argc, argv);
                found = true;
                break;
            }
        }

        if (!found) {
            printf("unknown command: '%s' — type 'help'\n", argv[0]);
        }
    }
}
