#define _GNU_SOURCE
#include "zen/process.h"
#include "zen/net.h"
#include "zen/kernel.h"
#include "zen/syscall.h"
#include "zen/mmu.h"
#include "zen/errno.h"
#include <string.h>
#include <signal.h>

/* ── Process Table ── */
static zen_pcb_t  g_proc_table[ZEN_MAX_PROCS];
static int32_t    g_ready_head = -1;
static int32_t    g_ready_tail = -1;
static int32_t    g_current_idx = -1;
static zen_pid_t  g_next_pid = 1;

/* Bump allocator for stacks (replaced by frame allocator in Phase 3) */
static zen_paddr_t g_stack_alloc_next = 0;

/* Kernel context for switching back */
extern zen_context_t g_kernel_ctx;

/* ── Signal Mask Helper ── */
static void unblock_sigalrm(void)
{
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGALRM);
    sigprocmask(SIG_UNBLOCK, &set, NULL);
}

/* ── Entry Trampoline ── */
/* hal_context_switch "returns" here on a fresh process.
   Calls the entry function, then sched_exit if it returns. */
static void context_entry_trampoline(void)
{
    zen_pcb_t *pcb = sched_current();

    /* Enable preemption for this process */
    g_in_process = 1;
    unblock_sigalrm();

    pcb->entry();

    /* Process returned — back to kernel mode */
    g_in_process = 0;
    sched_exit(0);
}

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

/* ── Remove arbitrary node from ready queue ── */
static void remove_from_ready(int32_t idx)
{
    if (g_ready_head == -1) {
        return;
    }

    /* Sole element */
    if (g_ready_head == idx && g_ready_tail == idx) {
        g_ready_head = -1;
        g_ready_tail = -1;
        g_proc_table[idx].next_idx = -1;
        return;
    }

    /* Head removal */
    if (g_ready_head == idx) {
        g_ready_head = g_proc_table[idx].next_idx;
        g_proc_table[g_ready_tail].next_idx = g_ready_head;
        g_proc_table[idx].next_idx = -1;
        return;
    }

    /* Find predecessor */
    int32_t prev = g_ready_head;
    while (g_proc_table[prev].next_idx != idx) {
        prev = g_proc_table[prev].next_idx;
        if (prev == g_ready_head) {
            return; /* Not found */
        }
    }

    g_proc_table[prev].next_idx = g_proc_table[idx].next_idx;
    if (g_ready_tail == idx) {
        g_ready_tail = prev;
    }
    g_proc_table[idx].next_idx = -1;
}

/* ── Syscall Handlers ── */

static int32_t handle_exit(zen_syscall_args_t *args)
{
    sched_exit(args->args[0]);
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
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        g_proc_table[i].state = ZEN_PROC_UNUSED;
    }
    g_ready_head = -1;
    g_ready_tail = -1;
    g_current_idx = -1;
}

zen_pid_t sched_create_process(void (*entry)(void), const char *name)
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

    /* Allocate stack from simulated RAM (bump allocator).
       This is real host memory (inside the HAL calloc block),
       so the process runs its C call frames on this stack. */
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
    strncpy(pcb->name, name ? name : "unnamed", 31);
    pcb->name[31]          = '\0';
    pcb->next_idx          = -1;
    pcb->exit_code         = 0;

    /* Set initial simulated SP */
    pcb->regs.sp = stack_base + ZEN_PROC_STACK_SIZE;
    pcb->regs.flags = 0;

    /* Set up the real context: stack pointer + return address.
       On first switch, hal_context_switch "returns" into the trampoline. */
    void *stack_top = (uint8_t *)hal_ram_ptr(stack_base) + ZEN_PROC_STACK_SIZE;
    hal_context_init(&pcb->context, stack_top, context_entry_trampoline);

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
        if (g_proc_table[i].state == ZEN_PROC_WAITING &&
            g_proc_table[i].wait_reason == ZEN_WAIT_SLEEP) {
            if (g_proc_table[i].sleep_ticks > 0) {
                g_proc_table[i].sleep_ticks--;
                if (g_proc_table[i].sleep_ticks == 0) {
                    g_proc_table[i].state = ZEN_PROC_READY;
                    g_proc_table[i].wait_reason = ZEN_WAIT_NONE;
                    enqueue_ready((int32_t)i);
                }
            }
        }
    }

    /* Wake IO-waiting process if stdin has data */
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        if (g_proc_table[i].state == ZEN_PROC_WAITING &&
            g_proc_table[i].wait_reason == ZEN_WAIT_IO) {
            if (hal_stdin_poll()) {
                int32_t n = hal_stdin_read_line(g_proc_table[i].stdin_buf,
                                                sizeof(g_proc_table[i].stdin_buf));
                g_proc_table[i].stdin_len = n;
                g_proc_table[i].state = ZEN_PROC_READY;
                g_proc_table[i].wait_reason = ZEN_WAIT_NONE;
                enqueue_ready((int32_t)i);
            }
            break; /* Only one process reads stdin at a time */
        }
    }

    /* Wake NET-waiting processes if their socket has data */
    for (uint32_t i = 0; i < ZEN_MAX_PROCS; i++) {
        if (g_proc_table[i].state == ZEN_PROC_WAITING &&
            g_proc_table[i].wait_reason == ZEN_WAIT_NET) {
            if (net_socket_has_data(g_proc_table[i].wait_sock_idx)) {
                g_proc_table[i].state = ZEN_PROC_READY;
                g_proc_table[i].wait_reason = ZEN_WAIT_NONE;
                g_proc_table[i].wait_sock_idx = 0;
                enqueue_ready((int32_t)i);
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
    pcb->state = ZEN_PROC_RUNNING;
    hal_context_switch(&g_kernel_ctx, &pcb->context);
    /* Returns here when the process switches back to the kernel */
}

void sched_yield(void)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_READY;
    pcb->quantum_remaining = ZEN_SCHED_QUANTUM;
    enqueue_ready(g_current_idx);

    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    }

    /* Switch back to kernel */
    hal_context_switch(&pcb->context, &g_kernel_ctx);
    /* Resumed: process continues here when re-dispatched */
}

void sched_exit(int32_t exit_code)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_ZOMBIE;
    pcb->exit_code = exit_code;

    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    } else {
        g_current_idx = -1;
    }

    /* Switch back to kernel (context saved but never restored) */
    hal_context_switch(&pcb->context, &g_kernel_ctx);
}

void sched_sleep(uint32_t ticks)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_WAITING;
    pcb->wait_reason = ZEN_WAIT_SLEEP;
    pcb->sleep_ticks = ticks;

    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    } else {
        g_current_idx = -1;
    }

    /* Switch back to kernel */
    hal_context_switch(&pcb->context, &g_kernel_ctx);
    /* Resumed after sleep */
}

void sched_wait_io(void)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_WAITING;
    pcb->wait_reason = ZEN_WAIT_IO;

    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    } else {
        g_current_idx = -1;
    }

    /* Switch back to kernel */
    hal_context_switch(&pcb->context, &g_kernel_ctx);
    /* Resumed after IO completes */
}

void sched_wait_net(void)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_WAITING;
    pcb->wait_reason = ZEN_WAIT_NET;

    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    } else {
        g_current_idx = -1;
    }

    /* Switch back to kernel */
    hal_context_switch(&pcb->context, &g_kernel_ctx);
    /* Resumed after net data arrives */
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

int32_t sched_kill(zen_pid_t pid)
{
    int32_t idx = find_idx(pid);
    if (idx < 0) {
        return ZEN_EINVAL;
    }

    zen_pcb_t *pcb = &g_proc_table[idx];

    switch (pcb->state) {
    case ZEN_PROC_READY:
        remove_from_ready(idx);
        pcb->state = ZEN_PROC_ZOMBIE;
        return ZEN_OK;
    case ZEN_PROC_WAITING:
        pcb->sleep_ticks = 0;
        pcb->state = ZEN_PROC_ZOMBIE;
        return ZEN_OK;
    default:
        return ZEN_EINVAL;
    }
}

void sched_preempt(void)
{
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        return;
    }

    pcb->state = ZEN_PROC_READY;
    pcb->quantum_remaining = ZEN_SCHED_QUANTUM;
    enqueue_ready(g_current_idx);

    int32_t next = dequeue_ready();
    if (next >= 0) {
        g_current_idx = next;
        g_proc_table[next].state = ZEN_PROC_RUNNING;
        g_proc_table[next].quantum_remaining = ZEN_SCHED_QUANTUM;
    }

    /* Unblock SIGALRM before switching to kernel */
    unblock_sigalrm();

    /* Switch back to kernel */
    hal_context_switch(&pcb->context, &g_kernel_ctx);
    /* Resumed: process re-dispatched */
}

void hal_preempt_landing_pad(void)
{
    /* Arrive here after sigreturn with redirected PC.
       SIGALRM is blocked, g_in_process is 0. */
    sched_preempt();

    /* Re-dispatched — restore full register state */
    zen_pcb_t *pcb = sched_current();

    g_in_process = 1;
    unblock_sigalrm();

    /* Restore all GPRs and jump to original interrupted PC (never returns) */
    hal_preempt_resume(pcb->preempt_regs, pcb->preempt_pc, pcb->preempt_sp);
}

zen_pcb_t *sched_get_proc_table(void)
{
    return g_proc_table;
}
