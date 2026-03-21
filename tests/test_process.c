#define _GNU_SOURCE
#include "test/test.h"
#include "zen/process.h"
#include "zen/syscall.h"
#include "zen/mmu.h"
#include "zen/hal.h"
#include "zen/errno.h"
#include "zen/kernel.h"
#include <signal.h>

static void dummy_process(void)
{
    /* no-op — will be exited by scheduler or test cleanup */
}

/* ── Preemption Test ── */

static volatile int g_observer_ran = 0;

static void spinner_process(void)
{
    for (;;) {
        /* Infinite loop — can only be preempted by SIGALRM */
    }
}

static void observer_process(void)
{
    g_observer_ran = 1;
    /* Returns → trampoline calls sched_exit(0) */
}

static void test_timer_irq(zen_irq_t irq, void *context)
{
    (void)irq;
    (void)context;
    sched_tick();
}

/* Kernel context (defined in kernel.c, linked into test binary) */
extern zen_context_t g_kernel_ctx;

void test_preemption(void)
{
    TEST_SUITE("Preemptive Scheduling");

    hal_init();
    syscall_init();
    mmu_init();
    sched_init();

    hal_irq_register(ZEN_IRQ_TIMER, test_timer_irq);

    zen_pid_t spinner_pid = sched_create_process(spinner_process, "spinner");
    TEST_ASSERT(spinner_pid >= 1, "spinner created");

    zen_pid_t observer_pid = sched_create_process(observer_process, "observer");
    TEST_ASSERT(observer_pid >= 1, "observer created");
    (void)observer_pid;

    g_observer_ran = 0;

    /* Start the preemptive timer */
    hal_timer_start();

    /* Bootstrap: manual tick so the scheduler picks the first process */
    hal_timer_tick();

    /* Mini kernel loop — will exit when observer has run */
    for (int i = 0; i < 2000 && !g_observer_ran; i++) {
        hal_drain_pending_ticks();
        sched_reap_zombies();

        zen_pcb_t *current = sched_current();
        if (!current) {
            hal_idle();
            hal_timer_tick();
            continue;
        }

        sched_run_current();
    }

    hal_timer_stop();

    TEST_ASSERT(g_observer_ran, "observer ran (spinner was preempted)");

    /* Kill spinner if still alive */
    zen_pcb_t *sp = sched_get_pcb(spinner_pid);
    if (sp && sp->state == ZEN_PROC_READY) {
        sched_kill(spinner_pid);
    }

    sched_shutdown();
    mmu_shutdown();
    hal_shutdown();
}

void test_process(void)
{
    TEST_SUITE("Process Management");

    hal_init();
    syscall_init();
    mmu_init();
    sched_init();

    /* All slots should be unused */
    TEST_ASSERT_EQ(sched_count(ZEN_PROC_UNUSED), ZEN_MAX_PROCS,
                   "all slots unused after init");

    /* Create a process */
    zen_pid_t pid1 = sched_create_process(dummy_process, "dummy");
    TEST_ASSERT(pid1 >= 1, "first PID >= 1");
    TEST_ASSERT_EQ(sched_count(ZEN_PROC_READY), 1u, "one process ready");

    /* Create a second process */
    zen_pid_t pid2 = sched_create_process(dummy_process, "dummy");
    TEST_ASSERT_NE(pid2, pid1, "second PID is different");
    TEST_ASSERT_EQ(sched_count(ZEN_PROC_READY), 2u, "two processes ready");

    /* Get PCB */
    zen_pcb_t *pcb1 = sched_get_pcb(pid1);
    TEST_ASSERT_NOT_NULL(pcb1, "get PCB for pid1");
    TEST_ASSERT_EQ(pcb1->pid, pid1, "PCB pid matches");
    TEST_ASSERT_EQ(pcb1->state, ZEN_PROC_READY, "state is READY");

    /* Invalid PID */
    TEST_ASSERT_NULL(sched_get_pcb(-1), "invalid PID returns NULL");
    TEST_ASSERT_NULL(sched_get_pcb(9999), "nonexistent PID returns NULL");

    /* No current process yet */
    TEST_ASSERT_NULL(sched_current(), "no current before tick");

    /* Tick should pick a process */
    sched_tick();
    TEST_ASSERT_NOT_NULL(sched_current(), "current set after tick");

    /* Cleanup */
    sched_shutdown();
    mmu_shutdown();
    hal_shutdown();
}
