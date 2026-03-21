#define _GNU_SOURCE
#include "zen/hal.h"
#include "zen/process.h"
#include "zen/errno.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <signal.h>
#include <sys/time.h>
#include <errno.h>
#include <poll.h>
#include <unistd.h>

/* The single physical RAM block */
static uint8_t *g_phys_ram = NULL;

/* IRQ handler table */
static zen_irq_handler_t g_irq_table[ZEN_IRQ_COUNT];

/* Preemptive timer state */
volatile int g_in_process = 0;
static volatile sig_atomic_t g_pending_ticks = 0;
static uint8_t *g_sigstack = NULL;

int32_t hal_init(void)
{
    if (g_phys_ram != NULL) {
        return ZEN_EINVAL;
    }

    g_phys_ram = calloc(1, ZEN_PHYS_RAM_SIZE);
    if (!g_phys_ram) {
        return ZEN_ENOMEM;
    }

    memset(g_irq_table, 0, sizeof(g_irq_table));
    return ZEN_OK;
}

void hal_shutdown(void)
{
    free(g_phys_ram);
    g_phys_ram = NULL;
    memset(g_irq_table, 0, sizeof(g_irq_table));
}

void *hal_ram_ptr(zen_paddr_t paddr)
{
    if (paddr >= ZEN_PHYS_RAM_SIZE) {
        return NULL;
    }
    return &g_phys_ram[paddr];
}

zen_ssize_t hal_ram_read(void *dst, zen_paddr_t src, uint32_t len)
{
    if (src + len > ZEN_PHYS_RAM_SIZE || src + len < src) {
        return ZEN_EFAULT;
    }
    memcpy(dst, &g_phys_ram[src], len);
    return (zen_ssize_t)len;
}

zen_ssize_t hal_ram_write(zen_paddr_t dst, const void *src, uint32_t len)
{
    if (dst + len > ZEN_PHYS_RAM_SIZE || dst + len < dst) {
        return ZEN_EFAULT;
    }
    memcpy(&g_phys_ram[dst], src, len);
    return (zen_ssize_t)len;
}

/* ── SIGALRM Handler ── */

static void sigalrm_handler(int sig, siginfo_t *info, void *ucontext)
{
    (void)sig;
    (void)info;

    if (!g_in_process) {
        g_pending_ticks++;
        return;
    }

    /* Preempt the running process */
    zen_pcb_t *pcb = sched_current();
    if (!pcb) {
        g_pending_ticks++;
        return;
    }

    ucontext_t *uc = (ucontext_t *)ucontext;

    /* Save full register state from ucontext into PCB */
    for (int i = 0; i < 31; i++) {
        pcb->preempt_regs[i] = uc->uc_mcontext.regs[i];
    }
    pcb->preempt_sp = uc->uc_mcontext.sp;
    pcb->preempt_pc = uc->uc_mcontext.pc;
    pcb->preempted = true;

    g_in_process = 0;
    g_pending_ticks++;

    /* Block SIGALRM until landing pad is ready */
    sigaddset(&uc->uc_sigmask, SIGALRM);

    /* Redirect execution to landing pad after sigreturn */
    uc->uc_mcontext.pc = (uint64_t)(uintptr_t)hal_preempt_landing_pad;
}

/* ── Preemptive Timer ── */

void hal_timer_start(void)
{
    /* Alternate signal stack */
    g_sigstack = malloc(ZEN_SIGSTACK_SIZE);
    if (!g_sigstack) {
        hal_halt("sigstack alloc failed");
    }

    stack_t ss = {
        .ss_sp = g_sigstack,
        .ss_size = ZEN_SIGSTACK_SIZE,
        .ss_flags = 0
    };
    sigaltstack(&ss, NULL);

    /* Install signal handler */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = sigalrm_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGALRM, &sa, NULL);

    /* Arm the interval timer: 10ms repeating */
    struct itimerval it = {
        .it_interval = { .tv_sec = 0, .tv_usec = ZEN_TIMER_INTERVAL_US },
        .it_value    = { .tv_sec = 0, .tv_usec = ZEN_TIMER_INTERVAL_US }
    };
    setitimer(ITIMER_REAL, &it, NULL);
}

void hal_timer_stop(void)
{
    /* Disarm timer */
    struct itimerval it = { {0, 0}, {0, 0} };
    setitimer(ITIMER_REAL, &it, NULL);

    /* Restore default handler */
    signal(SIGALRM, SIG_DFL);

    /* Free signal stack */
    if (g_sigstack) {
        stack_t ss = { .ss_sp = g_sigstack, .ss_size = ZEN_SIGSTACK_SIZE,
                       .ss_flags = SS_DISABLE };
        sigaltstack(&ss, NULL);
        free(g_sigstack);
        g_sigstack = NULL;
    }
}

int32_t hal_drain_pending_ticks(void)
{
    int32_t drained = 0;
    while (g_pending_ticks > 0) {
        g_pending_ticks--;
        hal_timer_tick();
        drained++;
    }
    return drained;
}

/* ── Interrupt Controller ── */

void hal_irq_register(zen_irq_t irq, zen_irq_handler_t handler)
{
    if (irq < ZEN_IRQ_COUNT) {
        g_irq_table[irq] = handler;
    }
}

void hal_irq_raise(zen_irq_t irq, void *context)
{
    if (irq < ZEN_IRQ_COUNT && g_irq_table[irq]) {
        g_irq_table[irq](irq, context);
    }
}

/* ── Context Switching ── */
/* hal_context_switch is in context_switch.S (assembly) */

void hal_context_init(zen_context_t *ctx, void *stack_top,
                      void (*trampoline)(void))
{
    memset(ctx, 0, sizeof(*ctx));
    /* Align stack down to 16 bytes (aarch64 ABI requirement) */
    uintptr_t sp = (uintptr_t)stack_top & ~(uintptr_t)0xF;
    ctx->sp  = sp;
    ctx->x30 = (uint64_t)(uintptr_t)trampoline;
    ctx->x29 = 0;
}

/* ── Standard Input ── */

bool hal_stdin_poll(void)
{
    struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
    return poll(&pfd, 1, 0) > 0 && (pfd.revents & (POLLIN | POLLHUP));
}

int32_t hal_stdin_read_line(char *buf, uint32_t size)
{
    for (;;) {
        errno = 0;
        if (fgets(buf, (int)size, stdin)) {
            return (int32_t)strlen(buf);
        }
        if (errno == EINTR) {
            clearerr(stdin);
            continue;
        }
        return -1;
    }
}

void hal_idle(void)
{
    struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
    poll(&pfd, 1, 10);
}

/* ── Diagnostic ── */

void hal_halt(const char *reason)
{
    fprintf(stderr, "[ZEN] HALT: %s\n", reason);
    exit(1);
}
