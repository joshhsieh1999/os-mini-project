#include "test/test.h"
#include "zen/vfs.h"
#include "zen/mmu.h"
#include "zen/process.h"
#include "zen/syscall.h"
#include "zen/hal.h"
#include "zen/errno.h"

/* VFS tests need a running process context for fd_table access,
   so we set up a minimal environment. */

static bool g_test_ran = false;

static void vfs_test_process(void)
{
    /* Root directory exists */
    zen_inode_t *root = vfs_inode_get(1);
    g_test_ran = (root != NULL && root->type == ZEN_INODE_DIR);

    /* Lookup "." in root */
    zen_ino_t dot = vfs_dir_lookup(1, ".");
    if (dot != 1) g_test_ran = false;

    /* Create a file */
    zen_fd_t fd = vfs_open("/hello.txt", ZEN_O_CREAT | ZEN_O_WRONLY);
    if (fd < 0) g_test_ran = false;

    /* Write to it */
    const char *msg = "Hello ZenOS";
    zen_ssize_t nw = vfs_write(fd, msg, 11);
    if (nw != 11) g_test_ran = false;

    vfs_close(fd);

    /* Reopen and read */
    fd = vfs_open("/hello.txt", ZEN_O_RDONLY);
    if (fd < 0) g_test_ran = false;

    char buf[32] = {0};
    zen_ssize_t nr = vfs_read(fd, buf, sizeof(buf));
    if (nr != 11) g_test_ran = false;
    if (memcmp(buf, "Hello ZenOS", 11) != 0) g_test_ran = false;

    vfs_close(fd);

    /* Open non-existent file without O_CREAT */
    zen_fd_t bad = vfs_open("/nope.txt", ZEN_O_RDONLY);
    if (bad != ZEN_ENOENT) g_test_ran = false;

    /* Unlink */
    int32_t rc = vfs_dir_unlink(1, "hello.txt");
    if (rc != ZEN_OK) g_test_ran = false;

    /* Verify gone */
    if (vfs_dir_lookup(1, "hello.txt") != 0) g_test_ran = false;

    /* Signal done */
    extern void kernel_request_shutdown(void);
    kernel_request_shutdown();
}

void test_vfs(void)
{
    TEST_SUITE("VFS");

    hal_init();
    syscall_init();
    mmu_init();
    sched_init();
    vfs_init();

    /* Inode table basics */
    zen_inode_t *root = vfs_inode_get(1);
    TEST_ASSERT_NOT_NULL(root, "root inode exists");
    TEST_ASSERT_EQ(root->type, ZEN_INODE_DIR, "root is directory");

    /* Directory lookup */
    TEST_ASSERT_EQ(vfs_dir_lookup(1, "."), 1u, ". points to root");
    TEST_ASSERT_EQ(vfs_dir_lookup(1, ".."), 1u, ".. points to root");
    TEST_ASSERT_EQ(vfs_dir_lookup(1, "nonexistent"), 0u,
                   "nonexistent returns 0");

    /* Inode alloc/free */
    zen_ino_t ino = vfs_inode_alloc(ZEN_INODE_FILE);
    TEST_ASSERT_NE(ino, 0u, "inode allocated");
    zen_inode_t *ip = vfs_inode_get(ino);
    TEST_ASSERT_NOT_NULL(ip, "get allocated inode");
    TEST_ASSERT_EQ(ip->type, ZEN_INODE_FILE, "type is FILE");
    vfs_inode_free(ino);
    TEST_ASSERT_NULL(vfs_inode_get(ino), "freed inode is NULL");

    /* Dir link/unlink */
    ino = vfs_inode_alloc(ZEN_INODE_FILE);
    TEST_ASSERT_EQ(vfs_dir_link(1, "test.txt", ino), ZEN_OK,
                   "link succeeds");
    TEST_ASSERT_EQ(vfs_dir_lookup(1, "test.txt"), ino,
                   "lookup after link");
    TEST_ASSERT_EQ(vfs_dir_link(1, "test.txt", ino), ZEN_EEXIST,
                   "duplicate link returns EEXIST");
    TEST_ASSERT_EQ(vfs_dir_unlink(1, "test.txt"), ZEN_OK,
                   "unlink succeeds");
    TEST_ASSERT_EQ(vfs_dir_lookup(1, "test.txt"), 0u,
                   "lookup after unlink returns 0");
    vfs_inode_free(ino);

    /* File I/O requires a process context — tested via vfs_test_process */
    /* (The full open/write/read/close cycle runs inside a process) */
    g_test_ran = false;
    sched_create_process(vfs_test_process);

    /* Run the kernel loop manually */
    extern jmp_buf g_kernel_ctx;
    extern bool kernel_shutdown_requested(void);

    while (!kernel_shutdown_requested()) {
        hal_timer_tick();
        zen_pcb_t *cur = sched_current();
        if (!cur) {
            sched_tick();
            cur = sched_current();
            if (!cur) break;
        }
        if (hal_context_save(g_kernel_ctx) == 0) {
            sched_run_current();
        }
        sched_reap_zombies();
    }

    TEST_ASSERT(g_test_ran, "VFS file I/O test process completed");

    vfs_shutdown();
    sched_shutdown();
    mmu_shutdown();
    hal_shutdown();
}
