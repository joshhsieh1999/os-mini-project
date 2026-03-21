#include "test/test.h"
#include "zen/net.h"
#include "zen/vfs.h"
#include "zen/mmu.h"
#include "zen/process.h"
#include "zen/syscall.h"
#include "zen/hal.h"
#include "zen/kernel.h"
#include "zen/errno.h"
#include <string.h>

/* ── Syscall IRQ handler for test context ── */
static void test_syscall_irq(zen_irq_t irq, void *context)
{
    (void)irq;
    syscall_dispatch((zen_syscall_args_t *)context);
}

/* ── Test results (set by test processes) ── */
static int g_test_result = 0;

/* ── Helper: run kernel loop until no processes remain ── */
static void run_until_done(void)
{
    int loops = 0;
    while (loops < 10000) {
        hal_timer_tick();
        sched_tick();
        zen_pcb_t *cur = sched_current();
        if (!cur) break;
        sched_run_current();
        sched_reap_zombies();
        loops++;
    }
}

/* ── Test: socket creation ── */
static void test_socket_create_proc(void)
{
    g_test_result = 1;

    /* Create AF_INET STREAM socket */
    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) { g_test_result = 0; kernel_request_shutdown(); return; }

    /* Create AF_INET DGRAM socket */
    int32_t fd2 = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_DGRAM, 0, 0);
    if (fd2 < 0) { g_test_result = 0; kernel_request_shutdown(); return; }

    /* Create AF_UNIX STREAM socket */
    int32_t fd3 = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_UNIX, ZEN_SOCK_STREAM, 0, 0);
    if (fd3 < 0) { g_test_result = 0; kernel_request_shutdown(); return; }

    /* Invalid family should fail */
    int32_t bad = zen_syscall(ZEN_SYS_SOCKET, 99, ZEN_SOCK_STREAM, 0, 0);
    if (bad != ZEN_EAFNOSUPPORT) { g_test_result = 0; kernel_request_shutdown(); return; }

    /* FDs should be distinct */
    if (fd == fd2 || fd == fd3 || fd2 == fd3) { g_test_result = 0; }

    /* Close all */
    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
    zen_syscall(ZEN_SYS_CLOSE, fd2, 0, 0, 0);
    zen_syscall(ZEN_SYS_CLOSE, fd3, 0, 0, 0);

    kernel_request_shutdown();
}

/* ── Test: bind and address-in-use ── */
static void test_bind_proc(void)
{
    g_test_result = 1;

    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) { g_test_result = 0; kernel_request_shutdown(); return; }

    zen_sockaddr_in_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = ZEN_AF_INET;
    addr.sin_port   = 80;
    addr.sin_addr   = ZEN_LOOPBACK_ADDR;

    int32_t rc = zen_syscall(ZEN_SYS_BIND, fd,
                             (intptr_t)&addr,
                             (intptr_t)sizeof(addr), 0);
    if (rc != ZEN_OK) { g_test_result = 0; kernel_request_shutdown(); return; }

    /* Second socket trying same port should fail */
    int32_t fd2 = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd2 < 0) { g_test_result = 0; kernel_request_shutdown(); return; }

    rc = zen_syscall(ZEN_SYS_BIND, fd2,
                     (intptr_t)&addr,
                     (intptr_t)sizeof(addr), 0);
    if (rc != ZEN_EADDRINUSE) { g_test_result = 0; }

    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
    zen_syscall(ZEN_SYS_CLOSE, fd2, 0, 0, 0);
    kernel_request_shutdown();
}

/* ── Test: STREAM connect/accept/send/recv ── */

/* Server and client communicate via globals for coordination */
static volatile int g_stream_server_ready = 0;
static volatile int g_stream_client_done  = 0;
static volatile int g_stream_server_ok    = 0;
static volatile int g_stream_client_ok    = 0;

static void stream_server_proc(void)
{
    g_stream_server_ok = 0;

    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) return;

    zen_sockaddr_in_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = ZEN_AF_INET;
    addr.sin_port   = 100;
    addr.sin_addr   = ZEN_LOOPBACK_ADDR;

    if (zen_syscall(ZEN_SYS_BIND, fd, (intptr_t)&addr,
                    (intptr_t)sizeof(addr), 0) < 0) return;
    if (zen_syscall(ZEN_SYS_LISTEN, fd, (intptr_t)ZEN_LISTEN_BACKLOG, 0, 0) < 0) return;

    g_stream_server_ready = 1;

    /* Accept blocks until client connects */
    int32_t client_fd = zen_syscall(ZEN_SYS_ACCEPT, fd, 0, 0, 0);
    if (client_fd < 0) return;

    /* Receive message */
    char buf[64] = {0};
    int32_t n = zen_syscall(ZEN_SYS_RECV, client_fd,
                            (intptr_t)buf, 63, 0);
    if (n > 0 && memcmp(buf, "hello", 5) == 0) {
        g_stream_server_ok = 1;
    }

    /* Send echo back */
    zen_syscall(ZEN_SYS_SEND, client_fd,
                (intptr_t)"world", 5, 0);

    zen_syscall(ZEN_SYS_CLOSE, client_fd, 0, 0, 0);
    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
}

static void stream_client_proc(void)
{

    g_stream_client_ok = 0;

    /* Wait for server to be ready */
    while (!g_stream_server_ready) {
        zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    }

    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) { kernel_request_shutdown(); return; }

    zen_sockaddr_in_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = ZEN_AF_INET;
    addr.sin_port   = 100;
    addr.sin_addr   = ZEN_LOOPBACK_ADDR;

    int32_t rc = zen_syscall(ZEN_SYS_CONNECT, fd,
                             (intptr_t)&addr,
                             (intptr_t)sizeof(addr), 0);
    if (rc < 0) { kernel_request_shutdown(); return; }

    /* Send message */
    zen_syscall(ZEN_SYS_SEND, fd, (intptr_t)"hello", 5, 0);

    /* Receive echo */
    char buf[64] = {0};
    int32_t n = zen_syscall(ZEN_SYS_RECV, fd,
                            (intptr_t)buf, 63, 0);
    if (n > 0 && memcmp(buf, "world", 5) == 0) {
        g_stream_client_ok = 1;
    }

    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
    g_stream_client_done = 1;
    kernel_request_shutdown();
}

/* ── Test: DGRAM send/recv ── */
static volatile int g_dgram_server_ready = 0;
static volatile int g_dgram_ok = 0;

static void dgram_server_proc(void)
{
    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_DGRAM, 0, 0);
    if (fd < 0) return;

    zen_sockaddr_in_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = ZEN_AF_INET;
    addr.sin_port   = 50;
    addr.sin_addr   = ZEN_LOOPBACK_ADDR;

    if (zen_syscall(ZEN_SYS_BIND, fd, (intptr_t)&addr,
                    (intptr_t)sizeof(addr), 0) < 0) return;

    g_dgram_server_ready = 1;

    /* Receive blocks until data arrives */
    char buf[64] = {0};
    int32_t n = zen_syscall(ZEN_SYS_RECV, fd,
                            (intptr_t)buf, 63, 0);
    if (n == 4 && memcmp(buf, "ping", 4) == 0) {
        g_dgram_ok = 1;
    }

    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
}

static void dgram_client_proc(void)
{


    /* Wait for server */
    while (!g_dgram_server_ready) {
        zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    }

    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_DGRAM, 0, 0);
    if (fd < 0) { kernel_request_shutdown(); return; }

    /* Bind to our own port first */
    zen_sockaddr_in_t our_addr;
    memset(&our_addr, 0, sizeof(our_addr));
    our_addr.sin_family = ZEN_AF_INET;
    our_addr.sin_port   = 51;
    our_addr.sin_addr   = ZEN_LOOPBACK_ADDR;
    zen_syscall(ZEN_SYS_BIND, fd, (intptr_t)&our_addr,
                (intptr_t)sizeof(our_addr), 0);

    /* Connect to server (sets default peer) */
    zen_sockaddr_in_t peer;
    memset(&peer, 0, sizeof(peer));
    peer.sin_family = ZEN_AF_INET;
    peer.sin_port   = 50;
    peer.sin_addr   = ZEN_LOOPBACK_ADDR;

    zen_syscall(ZEN_SYS_CONNECT, fd,
                (intptr_t)&peer,
                (intptr_t)sizeof(peer), 0);

    zen_syscall(ZEN_SYS_SEND, fd, (intptr_t)"ping", 4, 0);

    /* Yield to let server process the data */
    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);

    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
    kernel_request_shutdown();
}

/* ── Test: AF_UNIX STREAM ── */
static volatile int g_unix_server_ready = 0;
static volatile int g_unix_ok = 0;

static void unix_server_proc(void)
{
    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_UNIX, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) return;

    zen_sockaddr_un_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = ZEN_AF_UNIX;
    strncpy(addr.sun_path, "/tmp/test.sock", ZEN_UNIX_PATH_MAX);

    if (zen_syscall(ZEN_SYS_BIND, fd, (intptr_t)&addr,
                    (intptr_t)sizeof(addr), 0) < 0) return;
    if (zen_syscall(ZEN_SYS_LISTEN, fd, (intptr_t)ZEN_LISTEN_BACKLOG, 0, 0) < 0) return;

    g_unix_server_ready = 1;

    int32_t client_fd = zen_syscall(ZEN_SYS_ACCEPT, fd, 0, 0, 0);
    if (client_fd < 0) return;

    char buf[64] = {0};
    int32_t n = zen_syscall(ZEN_SYS_RECV, client_fd,
                            (intptr_t)buf, 63, 0);
    if (n == 6 && memcmp(buf, "unixhi", 6) == 0) {
        g_unix_ok = 1;
    }

    zen_syscall(ZEN_SYS_CLOSE, client_fd, 0, 0, 0);
    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
}

static void unix_client_proc(void)
{


    while (!g_unix_server_ready) {
        zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    }

    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_UNIX, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) { kernel_request_shutdown(); return; }

    zen_sockaddr_un_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = ZEN_AF_UNIX;
    strncpy(addr.sun_path, "/tmp/test.sock", ZEN_UNIX_PATH_MAX);

    int32_t rc = zen_syscall(ZEN_SYS_CONNECT, fd,
                             (intptr_t)&addr,
                             (intptr_t)sizeof(addr), 0);
    if (rc < 0) { kernel_request_shutdown(); return; }

    zen_syscall(ZEN_SYS_SEND, fd, (intptr_t)"unixhi", 6, 0);

    zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
    kernel_request_shutdown();
}

/* ── Test: connect to non-listening port ── */
static void test_connect_refused_proc(void)
{
    g_test_result = 0;

    int32_t fd = zen_syscall(ZEN_SYS_SOCKET, ZEN_AF_INET, ZEN_SOCK_STREAM, 0, 0);
    if (fd < 0) { kernel_request_shutdown(); return; }

    zen_sockaddr_in_t addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = ZEN_AF_INET;
    addr.sin_port   = 199;
    addr.sin_addr   = ZEN_LOOPBACK_ADDR;

    int32_t rc = zen_syscall(ZEN_SYS_CONNECT, fd,
                             (intptr_t)&addr,
                             (intptr_t)sizeof(addr), 0);
    if (rc == ZEN_ECONNREFUSED) {
        g_test_result = 1;
    }

    zen_syscall(ZEN_SYS_CLOSE, fd, 0, 0, 0);
    kernel_request_shutdown();
}

/* ── Helper: init/shutdown for each test group ── */
static void test_env_init(void)
{
    kernel_reset_shutdown();
    hal_init();
    hal_net_init();
    syscall_init();
    mmu_init();
    sched_init();
    vfs_init();
    net_init();
    hal_irq_register(ZEN_IRQ_SYSCALL, test_syscall_irq);
}

static void test_env_shutdown(void)
{
    net_shutdown();
    vfs_shutdown();
    sched_shutdown();
    mmu_shutdown();
    hal_net_shutdown();
    hal_shutdown();
}

/* ── Main test entry ── */
void test_net(void)
{
    TEST_SUITE("Networking");

    /* Test 1: Socket creation */
    {
        test_env_init();
        g_test_result = 0;
        sched_create_process(test_socket_create_proc, "test_sock");
        run_until_done();
        TEST_ASSERT(g_test_result, "socket creation and FD allocation");
        test_env_shutdown();
    }

    /* Test 2: Bind and EADDRINUSE */
    {
        test_env_init();
        g_test_result = 0;
        sched_create_process(test_bind_proc, "test_bind");
        run_until_done();
        TEST_ASSERT(g_test_result, "bind and address-in-use detection");
        test_env_shutdown();
    }

    /* Test 3: STREAM connect/accept/send/recv */
    {
        test_env_init();
        g_stream_server_ready = 0;
        g_stream_client_done  = 0;
        g_stream_server_ok    = 0;
        g_stream_client_ok    = 0;
        sched_create_process(stream_server_proc, "stream_srv");
        sched_create_process(stream_client_proc, "stream_cli");
        run_until_done();
        TEST_ASSERT(g_stream_server_ok, "STREAM server received data");
        TEST_ASSERT(g_stream_client_ok, "STREAM client received echo");
        test_env_shutdown();
    }

    /* Test 4: DGRAM loopback send/recv */
    {
        test_env_init();
        g_dgram_server_ready = 0;
        g_dgram_ok = 0;
        sched_create_process(dgram_server_proc, "dgram_srv");
        sched_create_process(dgram_client_proc, "dgram_cli");
        run_until_done();
        TEST_ASSERT(g_dgram_ok, "DGRAM loopback send/recv");
        test_env_shutdown();
    }

    /* Test 5: AF_UNIX STREAM */
    {
        test_env_init();
        g_unix_server_ready = 0;
        g_unix_ok = 0;
        sched_create_process(unix_server_proc, "unix_srv");
        sched_create_process(unix_client_proc, "unix_cli");
        run_until_done();
        TEST_ASSERT(g_unix_ok, "AF_UNIX STREAM send/recv");
        test_env_shutdown();
    }

    /* Test 6: Connect refused */
    {
        test_env_init();
        g_test_result = 0;
        sched_create_process(test_connect_refused_proc, "test_refused");
        run_until_done();
        TEST_ASSERT(g_test_result, "connect to non-listening port returns ECONNREFUSED");
        test_env_shutdown();
    }

    /* Test 7: Socket host_slot initialized to -1 */
    {
        test_env_init();
        const zen_socket_t *table = net_get_socket_table();
        for (uint32_t i = 0; i < ZEN_MAX_SOCKETS; i++) {
            TEST_ASSERT_EQ(table[i].host_slot, -1,
                           "socket host_slot init to -1");
        }
        test_env_shutdown();
    }

    /* Test 8: DNS resolve "localhost" → 127.0.0.1 */
    {
        uint32_t addr = 0;
        int32_t rc = hal_net_resolve("localhost", &addr);
        TEST_ASSERT(rc == ZEN_OK, "hal_net_resolve(localhost) succeeds");
        TEST_ASSERT(addr == 0x7F000001U, "localhost resolves to 127.0.0.1");
    }

    /* Test 9: DNS resolve invalid hostname fails */
    {
        uint32_t addr = 0;
        int32_t rc = hal_net_resolve("this.host.definitely.does.not.exist.invalid",
                                     &addr);
        TEST_ASSERT(rc < 0, "hal_net_resolve(invalid) returns error");
    }

    /* Test 10: HAL net slot alloc/close */
    {
        int32_t slot = hal_net_socket(2 /* AF_INET */, 1 /* SOCK_STREAM */, 0);
        TEST_ASSERT(slot >= 0, "hal_net_socket returns valid slot");
        int32_t rc = hal_net_close(slot);
        TEST_ASSERT_EQ(rc, ZEN_OK, "hal_net_close succeeds");
    }

    /* Test 11: net_poll_external with no external sockets */
    {
        test_env_init();
        net_poll_external();  /* Should not crash with no external sockets */
        TEST_ASSERT(1, "net_poll_external with no external sockets");
        test_env_shutdown();
    }
}
