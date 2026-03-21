#ifndef ZEN_CONFIG_H
#define ZEN_CONFIG_H

/* Simulated physical RAM: 16 MiB */
#define ZEN_PHYS_RAM_SIZE       (16U * 1024U * 1024U)

/* Page size: 4096 bytes */
#define ZEN_PAGE_SIZE           4096U
#define ZEN_PAGE_SHIFT          12U

/* Total page frames */
#define ZEN_TOTAL_FRAMES        (ZEN_PHYS_RAM_SIZE / ZEN_PAGE_SIZE)

/* Max concurrent processes */
#define ZEN_MAX_PROCS           64U

/* Scheduler quantum in ticks */
#define ZEN_SCHED_QUANTUM       10U

/* Max open file descriptors per process */
#define ZEN_MAX_FD              16U

/* Max global inodes */
#define ZEN_MAX_INODES          256U

/* Max filename length */
#define ZEN_MAX_FILENAME        63U

/* Syscall table size */
#define ZEN_MAX_SYSCALLS        32U

/* Preemptive timer interval (microseconds) */
#define ZEN_TIMER_INTERVAL_US   10000U       /* 10 ms */

/* Signal handler alternate stack size */
#define ZEN_SIGSTACK_SIZE       (16U * 1024U)

/* Stack size per simulated process: 8 KiB */
#define ZEN_PROC_STACK_SIZE     (8U * 1024U)

#endif /* ZEN_CONFIG_H */
