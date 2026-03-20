#include "zen/hal.h"

static uint64_t g_tick_count = 0;

uint64_t hal_timer_ticks(void)
{
    return g_tick_count;
}

void hal_timer_tick(void)
{
    g_tick_count++;
    hal_irq_raise(ZEN_IRQ_TIMER, NULL);
}
