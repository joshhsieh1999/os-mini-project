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

/* Kernel context for returning from process dispatch.
   Extern'd by process.c for sched_yield/sched_exit/sched_sleep. */
jmp_buf g_kernel_ctx;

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
    zen_syscall(ZEN_SYS_SHUTDOWN, 0, 0, 0, 0);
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

    zen_pcb_t *current = sched_current();
    if (!current) {
        return ZEN_EAGAIN;
    }

    /* Save kernel return point */
    if (hal_context_save(g_kernel_ctx) == 0) {
        /* First return from setjmp: jump into the user process */
        sched_run_current();
        /* NOT REACHED */
    }
    /* Second return: process yielded/exited, we are back in kernel */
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

    /* Main kernel loop */
    while (!kernel_shutdown_requested()) {
        int32_t rc = kernel_tick();
        if (rc == ZEN_EAGAIN) {
            /* No runnable processes and no shutdown — deadlock */
            if (!kernel_shutdown_requested()) {
                kernel_panic("no runnable processes (deadlock)");
            }
        }
        sched_reap_zombies();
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
