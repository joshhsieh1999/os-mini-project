#include "zen/process.h"
#include "zen/kernel.h"
#include "zen/syscall.h"
#include "zen/mmu.h"
#include "zen/errno.h"
#include <string.h>

/* ── Process Table ── */
static zen_pcb_t  g_proc_table[ZEN_MAX_PROCS];
static int32_t    g_ready_head = -1;
static int32_t    g_ready_tail = -1;
static int32_t    g_current_idx = -1;
static zen_pid_t  g_next_pid = 1;

/* Bump allocator for stacks (replaced by frame allocator in Phase 3) */
static zen_paddr_t g_stack_alloc_next = 0;

/* ── Ready Queue (Circular Singly-Linked List) ── */

static void enqueue_ready(int32_t idx)
{
    if (g_ready_head == -1) {
        g_ready_head = idx;
        g_ready_tail = idx;
        g_proc_table[idx].next_idx = idx;
    } else {
        g_proc_table[idx].next_idx = g_ready_head;
        g_proc_table[g_ready_tail].next_idx = idx;
        g_ready_tail = idx;
    }
}

static int32_t dequeue_ready(void)
{
    if (g_ready_head == -1) {
        return -1;
    }

    int32_t idx = g_ready_head;
    if (g_ready_head == g_ready_tail) {
        /* Last element */
        g_ready_head = -1;
        g_ready_tail = -1;
    } else {
        g_ready_head = g_proc_table[g_ready_head].next_idx;
        g_proc_table[g_ready_tail].next_idx = g_ready_head;
    }
    g_proc_table[idx].next_idx = -1;
    return idx;
}

/* ── Find slot index by PID ── */
static int32_t find_idx(zen_pid_t pid)
{
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        if (g_proc_table[i].pid == pid && g_proc_table[i].state != ZEN_PROC_UNUSED) {
            return (int32_t)i;
        }
    }
    return -1;
}

/* ── Syscall Handlers ── */

static int32_t handle_exit(zen_syscall_args_t *args)
{
    sched_exit(args->args[0]);
    /* Not reached if another process exists */
    return ZEN_OK;
}

static int32_t handle_yield(zen_syscall_args_t *args)
{
    (void)args;
    sched_yield();
    return ZEN_OK;
}

static int32_t handle_getpid(zen_syscall_args_t *args)
{
    (void)args;
    zen_pcb_t *cur = sched_current();
    return cur ? cur->pid : -1;
}

static int32_t handle_sleep(zen_syscall_args_t *args)
{
    sched_sleep((uint32_t)args->args[0]);
    return ZEN_OK;
}

/* ── Public Interface ── */

void sched_init(void)
{
    memset(g_proc_table, 0, sizeof(g_proc_table));
    g_ready_head = -1;
    g_ready_tail = -1;
    g_current_idx = -1;
    g_next_pid = 1;

    /* Reserve first page for NULL guard */
    g_stack_alloc_next = ZEN_PAGE_SIZE;

    /* Register process-related syscalls */
    syscall_register(ZEN_SYS_EXIT, handle_exit);
    syscall_register(ZEN_SYS_YIELD, handle_yield);
    syscall_register(ZEN_SYS_GETPID, handle_getpid);
    syscall_register(ZEN_SYS_SLEEP, handle_sleep);
}

void sched_shutdown(void)
{
    /* Mark everything unused */
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        g_proc_table[i].state = ZEN_PROC_UNUSED;
    }
    g_ready_head = -1;
    g_ready_tail = -1;
    g_current_idx = -1;
}

zen_pid_t sched_create_process(void (*entry)(void))
{
    /* Find a free slot */
    int32_t slot = -1;
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        if (g_proc_table[i].state == ZEN_PROC_UNUSED) {
            slot = (int32_t)i;
            break;
        }
    }
    if (slot == -1) {
        return ZEN_ENOPROC;
    }

    /* Allocate stack from simulated RAM (bump allocator) */
    zen_paddr_t stack_base = g_stack_alloc_next;
    if (stack_base + ZEN_PROC_STACK_SIZE > ZEN_PHYS_RAM_SIZE) {
        return ZEN_ENOMEM;
    }
    g_stack_alloc_next += ZEN_PROC_STACK_SIZE;

    /* Initialize PCB */
    zen_pcb_t *pcb = &g_proc_table[slot];
    memset(pcb, 0, sizeof(*pcb));
    pcb->pid               = g_next_pid++;
    pcb->state             = ZEN_PROC_READY;
    pcb->stack_base        = stack_base;
    pcb->stack_size        = ZEN_PROC_STACK_SIZE;
    pcb->quantum_remaining = ZEN_SCHED_QUANTUM;
    pcb->entry             = entry;
    pcb->first_run         = true;
    pcb->next_idx          = -1;
    pcb->exit_code         = 0;

    /* Set initial simulated SP to top of stack */
    pcb->regs.sp = stack_base + ZEN_PROC_STACK_SIZE;
    pcb->regs.flags = 0;

    enqueue_ready(slot);
    return pcb->pid;
}

zen_pcb_t *sched_current(void)
{
    if (g_current_idx < 0) {
        return NULL;
    }
    return &g_proc_table[g_current_idx];
}

zen_pcb_t *sched_get_pcb(zen_pid_t pid)
{
    int32_t idx = find_idx(pid);
    if (idx < 0) {
        return NULL;
    }
    return &g_proc_table[idx];
}

void sched_tick(void)
{
    /* Wake sleeping processes */
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        if (g_proc_table[i].state == ZEN_PROC_WAITING) {
            if (g_proc_table[i].sleep_ticks > 0) {
                g_proc_table[i].sleep_ticks--;
                if (g_proc_table[i].sleep_ticks == 0) {
                    g_proc_table[i].state = ZEN_PROC_READY;
                    enqueue_ready((int32_t)i);
                }
            }
        }
    }

    /* If no current process, try to pick one */
    if (g_current_idx < 0) {
        int32_t next = dequeue_ready();
        if (next >= 0) {
            g_current_idx = next;
            g_proc_table[next].state = ZEN_PROC_RUNNING;
            g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
        }
        return;
    }

    /* Decrement quantum of running process */
    zen_pcb_t *cur = &g_proc_table[g_current_idx];
    cur->total_ticks++;

    if (cur->quantum_remaining > 0) {
        cur->quantum_remaining--;
    }

    /* Preempt if quantum expired */
    if (cur->quantum_remaining == 0 && g_ready_head != -1) {
        cur->state = ZEN_PROC_READY;
        cur->quantum_remaining = ZEN_SCHED_QUANTUM;
        enqueue_ready(g_current_idx);

        int32_t next = dequeue_ready();
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    }
}

void sched_run_current(void)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    if (pcb->first_run) {
        pcb->first_run = false;
        pcb->state = ZEN_PROC_RUNNING;
        pcb->entry();
        /* If entry() returns without calling SYS_EXIT */
        sched_exit(0);
    } else {
        hal_context_restore(pcb->context, 1);
    }
}

void sched_yield(void)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_READY;
    pcb->quantum_remaining = ZEN_SCHED_QUANTUM;

    int32_t old_idx = g_current_idx;
    enqueue_ready(old_idx);

    /* Pick next process */
    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    }

    /* Save our context; when restored later we return here */
    if (hal_context_save(pcb->context) == 0) {
        /* Return to kernel */
        extern jmp_buf g_kernel_ctx;
        hal_context_restore(g_kernel_ctx, 1);
    }
    /* Resumed: we're back */
}

void sched_exit(int32_t exit_code)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_ZOMBIE;
    pcb->exit_code = exit_code;

    /* Pick next process */
    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    } else {
        g_current_idx = -1;
    }

    /* Return to kernel */
    extern jmp_buf g_kernel_ctx;
    hal_context_restore(g_kernel_ctx, 1);
}

void sched_sleep(uint32_t ticks)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_WAITING;
    pcb->sleep_ticks = ticks;

    int32_t old_idx = g_current_idx;

    /* Pick next process */
    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    } else {
        g_current_idx = -1;
    }

    /* Save our context */
    if (hal_context_save(g_proc_table[old_idx].context) == 0) {
        extern jmp_buf g_kernel_ctx;
        hal_context_restore(g_kernel_ctx, 1);
    }
    /* Resumed after sleep */
}

void sched_reap_zombies(void)
{
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        if (g_proc_table[i].state == ZEN_PROC_ZOMBIE) {
            g_proc_table[i].state = ZEN_PROC_UNUSED;
            g_proc_table[i].pid = 0;
        }
    }
}

uint32_t sched_count(zen_proc_state_t state)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        if (g_proc_table[i].state == state) {
            count++;
        }
    }
    return count;
}
