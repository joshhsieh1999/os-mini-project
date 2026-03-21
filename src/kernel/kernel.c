#include "zen/kernel.h"
#include "zen/hal.h"
#include "zen/syscall.h"
#include "zen/process.h"
#include "zen/mmu.h"
#include "zen/vfs.h"
#include "zen/net.h"
#include "zen/shell.h"
#include "zen/errno.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>

static bool g_shutdown = false;

/* Kernel context — saved/restored by hal_context_switch.
   Extern'd by process.c for switching back to the kernel. */
zen_context_t g_kernel_ctx;

/* ── IRQ Handlers ── */

static void timer_irq_handler(zen_irq_t irq, void *context)
{
    (void)irq;
    (void)context;
    sched_tick();
}

static void syscall_irq_handler(zen_irq_t irq, void *context)
{
    (void)irq;
    zen_syscall_args_t *args = (zen_syscall_args_t *)context;
    syscall_dispatch(args);
}

static void fault_irq_handler(zen_irq_t irq, void *context)
{
    (void)irq;
    (void)context;
    kernel_panic("page fault");
}

/* ── Syscall Handlers ── */

static int32_t handle_getline(zen_syscall_args_t *args)
{
    (void)args;
    sched_wait_io();
    /* Resumed: stdin_buf has been filled by the kernel */
    zen_pcb_t *pcb = sched_current();
    return pcb ? pcb->stdin_len : -1;
}

static int32_t handle_shutdown(zen_syscall_args_t *args)
{
    (void)args;
    kernel_request_shutdown();
    sched_yield();
    return ZEN_OK;
}

/* ── Init Process ── */

static void init_process(void)
{
    int32_t pid = zen_syscall(ZEN_SYS_GETPID, 0, 0, 0, 0);
    kprintf("init: PID %d running\n", pid);

    /* init stays alive forever — like Linux PID 1 */
    for (;;) {
        zen_syscall(ZEN_SYS_YIELD, 0, 0, 0, 0);
    }
}

/* ── Kernel Public API ── */

void kernel_panic(const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "[ZEN] PANIC: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    hal_halt("kernel panic");
}

void kernel_request_shutdown(void)
{
    g_shutdown = true;
}

bool kernel_shutdown_requested(void)
{
    return g_shutdown;
}

void kernel_reset_shutdown(void)
{
    g_shutdown = false;
}

int32_t kernel_tick(void)
{
    net_poll_external();
    hal_drain_pending_ticks();
    sched_reap_zombies();
    return ZEN_OK;
}

_Noreturn void kernel_main(void)
{
    kprintf("ZenOS v0.1 booting...\n");

    /* Initialize HAL */
    if (hal_init() != ZEN_OK) {
        kernel_panic("hal_init failed");
    }
    if (hal_net_init() != ZEN_OK) {
        kernel_panic("hal_net_init failed");
    }

    /* Initialize subsystems */
    syscall_init();
    mmu_init();
    sched_init();
    vfs_init();
    net_init();

    /* Register IRQ handlers */
    hal_irq_register(ZEN_IRQ_TIMER, timer_irq_handler);
    hal_irq_register(ZEN_IRQ_SYSCALL, syscall_irq_handler);
    hal_irq_register(ZEN_IRQ_FAULT, fault_irq_handler);

    /* Start preemptive timer (SIGALRM every 10ms) */
    hal_timer_start();

    /* Register kernel syscalls */
    syscall_register(ZEN_SYS_GETLINE, handle_getline);
    syscall_register(ZEN_SYS_SHUTDOWN, handle_shutdown);

    /* Create init process (PID 1) */
    zen_pid_t init_pid = sched_create_process(init_process, "init");
    if (init_pid < 0) {
        kernel_panic("failed to create init process: %d", init_pid);
    }
    kprintf("init process created with PID %d\n", init_pid);

    /* Create interactive shell (PID 2) */
    zen_pid_t shell_pid = sched_create_process(shell_process, "shell");
    if (shell_pid < 0) {
        kernel_panic("failed to create shell process: %d", shell_pid);
    }
    kprintf("shell process created with PID %d\n", shell_pid);

    kprintf("boot complete, entering main loop\n");

    /*
     * Main kernel loop.
     *
     * sched_run_current() calls hal_context_switch which saves
     * the kernel's registers into g_kernel_ctx and switches to
     * the process's stack. When the process yields/exits/sleeps,
     * it switches back and sched_run_current() returns normally.
     */
    for (;;) {
        if (kernel_shutdown_requested()) {
            break;
        }

        kernel_tick();

        zen_pcb_t *current = sched_current();
        if (!current) {
            hal_idle();         /* ~10ms wait */
            hal_timer_tick();   /* one tick per idle cycle */
            continue;
        }

        sched_run_current();
    }

    kprintf("shutting down...\n");

    /* Stop preemptive timer before cleanup */
    hal_timer_stop();

    /* Cleanup in reverse init order */
    net_shutdown();
    vfs_shutdown();
    sched_shutdown();
    mmu_shutdown();
    hal_net_shutdown();
    hal_shutdown();

    kprintf("goodbye\n");
    exit(0);
}
