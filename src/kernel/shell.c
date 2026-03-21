#include "zen/shell.h"
#include "zen/process.h"
#include "zen/syscall.h"
#include "zen/vfs.h"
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
    zen_syscall(ZEN_SYS_SLEEP, (int32_t)ticks, 0, 0, 0);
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
