#include "test/test.h"
#include "zen/hal.h"
#include "zen/errno.h"

static int g_irq_fired = 0;

static void test_irq_handler(zen_irq_t irq, void *context)
{
    (void)irq;
    (void)context;
    g_irq_fired++;
}

void test_hal(void)
{
    TEST_SUITE("HAL");

    /* Init / shutdown */
    TEST_ASSERT_EQ(hal_init(), ZEN_OK, "hal_init succeeds");
    TEST_ASSERT_EQ(hal_init(), ZEN_EINVAL, "double init returns EINVAL");

    /* RAM bounds check */
    TEST_ASSERT_NOT_NULL(hal_ram_ptr(0), "address 0 is valid");
    TEST_ASSERT_NOT_NULL(hal_ram_ptr(ZEN_PHYS_RAM_SIZE - 1), "last byte valid");
    TEST_ASSERT_NULL(hal_ram_ptr(ZEN_PHYS_RAM_SIZE), "past-end is NULL");

    /* RAM read/write */
    uint32_t val = 0xDEADBEEF;
    zen_ssize_t written = hal_ram_write(0x1000, &val, sizeof(val));
    TEST_ASSERT_EQ(written, (zen_ssize_t)sizeof(val), "write 4 bytes");

    uint32_t readback = 0;
    zen_ssize_t nread = hal_ram_read(&readback, 0x1000, sizeof(readback));
    TEST_ASSERT_EQ(nread, (zen_ssize_t)sizeof(readback), "read 4 bytes");
    TEST_ASSERT_EQ(readback, 0xDEADBEEFU, "data matches");

    /* RAM out of bounds */
    TEST_ASSERT_EQ(hal_ram_write(ZEN_PHYS_RAM_SIZE, &val, 1), ZEN_EFAULT,
                   "write past end returns EFAULT");
    TEST_ASSERT_EQ(hal_ram_read(&readback, ZEN_PHYS_RAM_SIZE, 1), ZEN_EFAULT,
                   "read past end returns EFAULT");

    /* Timer */
    uint64_t t0 = hal_timer_ticks();
    hal_timer_tick();
    hal_timer_tick();
    TEST_ASSERT_EQ(hal_timer_ticks(), t0 + 2, "tick count incremented by 2");

    /* IRQ */
    g_irq_fired = 0;
    hal_irq_register(ZEN_IRQ_TIMER, test_irq_handler);
    hal_irq_raise(ZEN_IRQ_TIMER, NULL);
    TEST_ASSERT_EQ(g_irq_fired, 1, "IRQ handler called");
    hal_irq_register(ZEN_IRQ_TIMER, NULL); /* unregister */
    hal_irq_raise(ZEN_IRQ_TIMER, NULL);
    TEST_ASSERT_EQ(g_irq_fired, 1, "no call after unregister");

    hal_shutdown();
}
