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

/* Stack size per simulated process: 32 KiB
   (increased from 8 KiB to support heavyweight HAL calls like getaddrinfo) */
#define ZEN_PROC_STACK_SIZE     (32U * 1024U)

/* Networking */
#define ZEN_MAX_SOCKETS         32U
#define ZEN_MAX_SK_BUFFS        64U
#define ZEN_LISTEN_BACKLOG      4U
#define ZEN_SKBUF_QUEUE_MAX     8U
#define ZEN_LOOPBACK_ADDR       0x7F000001U  /* 127.0.0.1 */
#define ZEN_LOOPBACK_MTU        65536U
#define ZEN_MAX_PORTS           256U
#define ZEN_UNIX_PATH_MAX       63U

/* External network */
#define ZEN_ETH0_MTU            1500U
#define ZEN_HAL_NET_MAX_SLOTS   32U

#endif /* ZEN_CONFIG_H */
