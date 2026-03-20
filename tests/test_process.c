#include "test/test.h"
#include "zen/process.h"
#include "zen/syscall.h"
#include "zen/mmu.h"
#include "zen/hal.h"
#include "zen/errno.h"

static void dummy_process(void)
{
    /* no-op — will be exited by scheduler or test cleanup */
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
    zen_pid_t pid1 = sched_create_process(dummy_process);
    TEST_ASSERT(pid1 >= 1, "first PID >= 1");
    TEST_ASSERT_EQ(sched_count(ZEN_PROC_READY), 1u, "one process ready");

    /* Create a second process */
    zen_pid_t pid2 = sched_create_process(dummy_process);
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
