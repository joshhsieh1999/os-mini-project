#ifndef ZEN_HAL_H
#define ZEN_HAL_H

#include "zen/types.h"
#include "zen/config.h"

/* ── Simulated CPU Register File ── */
typedef struct {
    uint32_t    gpr[8];     /* General-purpose registers r0-r7 */
    zen_addr_t  pc;         /* Program counter */
    zen_addr_t  sp;         /* Stack pointer */
    uint32_t    flags;      /* Status flags */
} zen_cpu_regs_t;

#define ZEN_CPU_FLAG_SUPERVISOR  (1U << 0)
#define ZEN_CPU_FLAG_INTERRUPT   (1U << 1)

/* ── Interrupt Vector Numbers ── */
typedef enum {
    ZEN_IRQ_TIMER   = 0,
    ZEN_IRQ_SYSCALL = 1,
    ZEN_IRQ_FAULT   = 2,
    ZEN_IRQ_COUNT   = 3
} zen_irq_t;

/* Interrupt handler callback */
typedef void (*zen_irq_handler_t)(zen_irq_t irq, void *context);

/* ── HAL Lifecycle ── */
int32_t hal_init(void);
void    hal_shutdown(void);

/* ── Physical RAM Access ── */
void       *hal_ram_ptr(zen_paddr_t paddr);
zen_ssize_t hal_ram_read(void *dst, zen_paddr_t src, uint32_t len);
zen_ssize_t hal_ram_write(zen_paddr_t dst, const void *src, uint32_t len);

/* ── Timer ── */
uint64_t hal_timer_ticks(void);
void     hal_timer_tick(void);

/* ── Preemptive Timer ── */
void    hal_timer_start(void);
void    hal_timer_stop(void);
int32_t hal_drain_pending_ticks(void);

/* Process context flag (volatile for signal handler access) */
extern volatile int g_in_process;

/* Full-state resume after preemption (assembly, never returns) */
void hal_preempt_resume(uint64_t *regs, uint64_t pc, uint64_t sp);

/* Preemption landing pad (called via modified ucontext after signal) */
void hal_preempt_landing_pad(void);

/* ── Interrupt Controller ── */
void hal_irq_register(zen_irq_t irq, zen_irq_handler_t handler);
void hal_irq_raise(zen_irq_t irq, void *context);

/* ── Context Switching ── */

/* Saved callee-saved registers for aarch64.
   Written/read by the assembly routine in context_switch.S. */
typedef struct {
    uint64_t x19, x20, x21, x22, x23, x24;
    uint64_t x25, x26, x27, x28;
    uint64_t x29;   /* frame pointer */
    uint64_t x30;   /* link register (return address) */
    uint64_t sp;
    uint64_t d8, d9, d10, d11, d12, d13, d14, d15;
} zen_context_t;

/* Save current callee-saved regs into old_ctx, load from new_ctx, ret. */
void hal_context_switch(zen_context_t *old_ctx, zen_context_t *new_ctx);

/* Set up a fresh context: when switched to, execution starts at
   trampoline() on the given stack. */
void hal_context_init(zen_context_t *ctx, void *stack_top,
                      void (*trampoline)(void));

/* ── Standard Input (host stdin) ── */
bool    hal_stdin_poll(void);
int32_t hal_stdin_read_line(char *buf, uint32_t size);
void    hal_idle(void);

/* ── Diagnostic ── */
_Noreturn void hal_halt(const char *reason);

/* ── HAL Network Driver ── */
int32_t     hal_net_init(void);
void        hal_net_shutdown(void);

int32_t     hal_net_socket(int domain, int type, int protocol);
int32_t     hal_net_close(int32_t slot);

int32_t     hal_net_connect(int32_t slot, uint32_t addr, uint16_t port);
int32_t     hal_net_connect_result(int32_t slot);
zen_ssize_t hal_net_send(int32_t slot, const void *buf, uint32_t len);
zen_ssize_t hal_net_recv(int32_t slot, void *buf, uint32_t len);

int32_t     hal_net_bind(int32_t slot, uint32_t addr, uint16_t port);
int32_t     hal_net_listen(int32_t slot, int backlog);
int32_t     hal_net_accept(int32_t slot, uint32_t *peer_addr,
                           uint16_t *peer_port);

int32_t     hal_net_poll(uint32_t *readable_mask, uint32_t *writable_mask);
int32_t     hal_net_resolve(const char *hostname, uint32_t *out_addr);

/* Monotonic clock in microseconds (for RTT measurement) */
uint64_t    hal_clock_us(void);

#endif /* ZEN_HAL_H */
