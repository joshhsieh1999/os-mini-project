#include "test/test.h"
#include "zen/syscall.h"
#include "zen/hal.h"
#include "zen/errno.h"

static int32_t mock_handler(zen_syscall_args_t *args)
{
    return args->args[0] + args->args[1];
}

static void syscall_irq(zen_irq_t irq, void *ctx)
{
    (void)irq;
    syscall_dispatch((zen_syscall_args_t *)ctx);
}

void test_syscall(void)
{
    TEST_SUITE("Syscall Dispatch");

    hal_init();
    syscall_init();

    /* Register a mock syscall at slot 20 */
    TEST_ASSERT_EQ(syscall_register(20, mock_handler), ZEN_OK,
                   "register succeeds");

    /* Dispatch it */
    zen_syscall_args_t args = {
        .number = 20,
        .args = {10, 32, 0, 0},
        .retval = 0
    };
    TEST_ASSERT_EQ(syscall_dispatch(&args), ZEN_OK, "dispatch succeeds");
    TEST_ASSERT_EQ(args.retval, 42, "retval = 10 + 32 = 42");

    /* Unregistered syscall */
    zen_syscall_args_t bad = { .number = 25, .args = {0}, .retval = 0 };
    TEST_ASSERT_EQ(syscall_dispatch(&bad), ZEN_ENOSYS,
                   "unregistered returns ENOSYS");
    TEST_ASSERT_EQ(bad.retval, ZEN_ENOSYS, "retval is ENOSYS");

    /* Out of bounds */
    zen_syscall_args_t oob = { .number = 99, .args = {0}, .retval = 0 };
    TEST_ASSERT_EQ(syscall_dispatch(&oob), ZEN_EINVAL,
                   "out of bounds returns EINVAL");

    /* NULL args */
    TEST_ASSERT_EQ(syscall_dispatch(NULL), ZEN_EINVAL,
                   "NULL args returns EINVAL");

    /* Register at out of bounds slot */
    TEST_ASSERT_EQ(syscall_register(ZEN_MAX_SYSCALLS, mock_handler), ZEN_EINVAL,
                   "register OOB returns EINVAL");

    /* zen_syscall integration (needs IRQ_SYSCALL handler) */
    hal_irq_register(ZEN_IRQ_SYSCALL, syscall_irq);

    int32_t result = zen_syscall(20, 7, 8, 0, 0);
    TEST_ASSERT_EQ(result, 15, "zen_syscall returns 7 + 8 = 15");

    hal_irq_register(ZEN_IRQ_SYSCALL, NULL);
    hal_shutdown();
}
