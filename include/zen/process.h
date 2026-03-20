#ifndef ZEN_PROCESS_H
#define ZEN_PROCESS_H

#include "zen/types.h"
#include "zen/config.h"
#include "zen/hal.h"
#include <setjmp.h>

/* ── Process States ── */
typedef enum {
    ZEN_PROC_UNUSED  = 0,
    ZEN_PROC_READY   = 1,
    ZEN_PROC_RUNNING = 2,
    ZEN_PROC_WAITING = 3,
    ZEN_PROC_ZOMBIE  = 4
} zen_proc_state_t;

/* ── Per-process File Descriptor Table Entry ── */
typedef struct {
    zen_ino_t   inode;      /* Global inode number (0 = unused) */
    zen_off_t   offset;     /* Current read/write position */
    uint32_t    flags;      /* Open flags */
} zen_fd_entry_t;

/* ── Process Control Block ── */
typedef struct zen_pcb {
    zen_pid_t         pid;
    zen_proc_state_t  state;

    /* Simulated CPU state */
    zen_cpu_regs_t    regs;

    /* Context switch buffer */
    jmp_buf           context;

    /* Stack region in simulated RAM */
    zen_paddr_t       stack_base;
    uint32_t          stack_size;

    /* Scheduling */
    uint32_t          quantum_remaining;
    uint32_t          total_ticks;
    uint32_t          sleep_ticks;

    /* Memory (Phase 3) */
    zen_paddr_t       page_table_base;
    zen_addr_t        brk;

    /* File descriptors (Phase 4) */
    zen_fd_entry_t    fd_table[ZEN_MAX_FD];

    /* Exit code */
    int32_t           exit_code;

    /* Entry function */
    void            (*entry)(void);

    /* First run flag */
    bool              first_run;

    /* Ready queue linkage (index into proc table, -1 = none) */
    int32_t           next_idx;
} zen_pcb_t;

/* ── Scheduler Interface ── */
void        sched_init(void);
void        sched_shutdown(void);
zen_pid_t   sched_create_process(void (*entry)(void));
zen_pcb_t  *sched_current(void);
zen_pcb_t  *sched_get_pcb(zen_pid_t pid);
void        sched_tick(void);
void        sched_run_current(void);
void        sched_yield(void);
void        sched_exit(int32_t exit_code);
void        sched_sleep(uint32_t ticks);
void        sched_reap_zombies(void);
uint32_t    sched_count(zen_proc_state_t state);

#endif /* ZEN_PROCESS_H */
