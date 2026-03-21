#include "zen/syscall.h"
#include "zen/hal.h"
#include "zen/errno.h"
#include "zen/config.h"
#include <string.h>

static zen_syscall_handler_t g_syscall_table[ZEN_MAX_SYSCALLS];

void syscall_init(void)
{
    memset(g_syscall_table, 0, sizeof(g_syscall_table));
}

int32_t syscall_register(zen_syscall_t num, zen_syscall_handler_t handler)
{
    if (num >= ZEN_MAX_SYSCALLS) {
        return ZEN_EINVAL;
    }
    g_syscall_table[num] = handler;
    return ZEN_OK;
}

int32_t syscall_dispatch(zen_syscall_args_t *args)
{
    if (!args || args->number >= ZEN_MAX_SYSCALLS) {
        return ZEN_EINVAL;
    }

    zen_syscall_handler_t handler = g_syscall_table[args->number];
    if (!handler) {
        args->retval = ZEN_ENOSYS;
        return ZEN_ENOSYS;
    }

    args->retval = handler(args);
    return ZEN_OK;
}

int32_t zen_syscall(zen_syscall_t number, intptr_t a0, intptr_t a1,
                    intptr_t a2, intptr_t a3)
{
    zen_syscall_args_t args = {
        .number = number,
        .args   = {a0, a1, a2, a3},
        .retval = 0
    };
    g_in_process = 0;
    hal_irq_raise(ZEN_IRQ_SYSCALL, &args);
    g_in_process = 1;
    return args.retval;
}
