#ifndef ZEN_PROCESS_H
#define ZEN_PROCESS_H

#include "zen/types.h"
#include "zen/config.h"
#include "zen/hal.h"

/* ── Process States ── */
typedef enum {
    ZEN_PROC_UNUSED  = 0,
    ZEN_PROC_READY   = 1,
    ZEN_PROC_RUNNING = 2,
    ZEN_PROC_WAITING = 3,
    ZEN_PROC_ZOMBIE  = 4
} zen_proc_state_t;

/* ── Wait Reasons ── */
typedef enum {
    ZEN_WAIT_NONE  = 0,
    ZEN_WAIT_SLEEP = 1,
    ZEN_WAIT_IO    = 2,
    ZEN_WAIT_NET   = 3
} zen_wait_reason_t;

/* ── File Descriptor Types ── */
typedef enum {
    ZEN_FD_NONE   = 0,
    ZEN_FD_FILE   = 1,
    ZEN_FD_SOCKET = 2
} zen_fd_type_t;

/* ── Per-process File Descriptor Table Entry ── */
typedef struct {
    zen_fd_type_t type;     /* FD type discriminator */
    zen_ino_t   inode;      /* Global inode number (files only) */
    zen_off_t   offset;     /* Current read/write position (files only) */
    uint32_t    flags;      /* Open flags */
    uint32_t    sock_idx;   /* Socket table index (sockets only) */
} zen_fd_entry_t;

/* ── Process Control Block ── */
typedef struct zen_pcb {
    zen_pid_t         pid;
    zen_proc_state_t  state;

    /* Simulated CPU state */
    zen_cpu_regs_t    regs;

    /* Context switch state (callee-saved regs + SP) */
    zen_context_t     context;

    /* Stack region in simulated RAM */
    zen_paddr_t       stack_base;
    uint32_t          stack_size;

    /* Scheduling */
    uint32_t          quantum_remaining;
    uint32_t          total_ticks;
    uint32_t          sleep_ticks;
    zen_wait_reason_t wait_reason;

    /* Memory (Phase 3) */
    zen_paddr_t       page_table_base;
    zen_addr_t        brk;

    /* File descriptors (Phase 4) */
    zen_fd_entry_t    fd_table[ZEN_MAX_FD];

    /* Exit code */
    int32_t           exit_code;

    /* Entry function */
    void            (*entry)(void);

    /* Process name */
    char              name[32];

    /* Stdin buffer (filled by kernel for IO-waiting processes) */
    char              stdin_buf[256];
    int32_t           stdin_len;

    /* Network wait context */
    uint32_t          wait_sock_idx;

    /* Ready queue linkage (index into proc table, -1 = none) */
    int32_t           next_idx;

    /* Preemption: full register snapshot from SIGALRM ucontext */
    bool              preempted;
    uint64_t          preempt_regs[31]; /* x0-x30 */
    uint64_t          preempt_sp;
    uint64_t          preempt_pc;
} zen_pcb_t;

/* ── Scheduler Interface ── */
void        sched_init(void);
void        sched_shutdown(void);
zen_pid_t   sched_create_process(void (*entry)(void), const char *name);
zen_pcb_t  *sched_current(void);
zen_pcb_t  *sched_get_pcb(zen_pid_t pid);
int32_t     sched_kill(zen_pid_t pid);
zen_pcb_t  *sched_get_proc_table(void);
void        sched_tick(void);
void        sched_run_current(void);
void        sched_yield(void);
void        sched_exit(int32_t exit_code);
void        sched_sleep(uint32_t ticks);
void        sched_wait_io(void);
void        sched_wait_net(void);
void        sched_reap_zombies(void);
void        sched_preempt(void);
uint32_t    sched_count(zen_proc_state_t state);

#endif /* ZEN_PROCESS_H */
