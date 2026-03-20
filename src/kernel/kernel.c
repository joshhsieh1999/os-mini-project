#include "zen/kernel.h"
#include "zen/hal.h"
#include "zen/syscall.h"
#include "zen/process.h"
#include "zen/mmu.h"
#include "zen/vfs.h"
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

static int32_t handle_shutdown(zen_syscall_args_t *args)
{
    (void)args;
    kernel_request_shutdown();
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

int32_t kernel_tick(void)
{
    hal_timer_tick();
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

    /* Initialize subsystems */
    syscall_init();
    mmu_init();
    sched_init();
    vfs_init();

    /* Register IRQ handlers */
    hal_irq_register(ZEN_IRQ_TIMER, timer_irq_handler);
    hal_irq_register(ZEN_IRQ_SYSCALL, syscall_irq_handler);
    hal_irq_register(ZEN_IRQ_FAULT, fault_irq_handler);

    /* Register kernel syscalls */
    syscall_register(ZEN_SYS_SHUTDOWN, handle_shutdown);

    /* Create init process (PID 1) */
    zen_pid_t init_pid = sched_create_process(init_process);
    if (init_pid < 0) {
        kernel_panic("failed to create init process: %d", init_pid);
    }
    kprintf("init process created with PID %d\n", init_pid);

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
            continue;
        }

        sched_run_current();
    }

    kprintf("shutting down...\n");

    /* Cleanup in reverse init order */
    vfs_shutdown();
    sched_shutdown();
    mmu_shutdown();
    hal_shutdown();

    kprintf("goodbye\n");
    exit(0);
}
