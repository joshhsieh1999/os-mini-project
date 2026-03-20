#ifndef ZEN_HAL_H
#define ZEN_HAL_H

#include "zen/types.h"
#include "zen/config.h"
#include <setjmp.h>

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

/* ── Interrupt Controller ── */
void hal_irq_register(zen_irq_t irq, zen_irq_handler_t handler);
void hal_irq_raise(zen_irq_t irq, void *context);

/* ── Context Switching ── */
int         hal_context_save(jmp_buf buf);
_Noreturn void hal_context_restore(jmp_buf buf, int val);

/* ── Diagnostic ── */
_Noreturn void hal_halt(const char *reason);

#endif /* ZEN_HAL_H */
