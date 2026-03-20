#include "zen/hal.h"
#include "zen/errno.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* The single physical RAM block */
static uint8_t *g_phys_ram = NULL;

/* IRQ handler table */
static zen_irq_handler_t g_irq_table[ZEN_IRQ_COUNT];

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

int hal_context_save(jmp_buf buf)
{
    return setjmp(buf);
}

void hal_context_restore(jmp_buf buf, int val)
{
    longjmp(buf, val);
}

/* ── Diagnostic ── */

void hal_halt(const char *reason)
{
    fprintf(stderr, "[ZEN] HALT: %s\n", reason);
    exit(1);
}
