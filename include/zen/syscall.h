#ifndef ZEN_SYSCALL_H
#define ZEN_SYSCALL_H

#include "zen/types.h"

/* ── Syscall Numbers ── */
#define ZEN_SYS_EXIT        0
#define ZEN_SYS_YIELD       1
#define ZEN_SYS_GETPID      2
#define ZEN_SYS_FORK        3
#define ZEN_SYS_WRITE       4
#define ZEN_SYS_READ        5
#define ZEN_SYS_OPEN        6
#define ZEN_SYS_CLOSE       7
#define ZEN_SYS_SBRK        8
#define ZEN_SYS_SLEEP       9
#define ZEN_SYS_SHUTDOWN    10
#define ZEN_SYS_GETLINE     11

/* ── Syscall Argument Block ── */
typedef struct {
    zen_syscall_t number;
    int32_t       args[4];
    int32_t       retval;
} zen_syscall_args_t;

/* Handler function pointer */
typedef int32_t (*zen_syscall_handler_t)(zen_syscall_args_t *args);

/* ── Dispatch ── */
void    syscall_init(void);
int32_t syscall_register(zen_syscall_t num, zen_syscall_handler_t handler);
int32_t syscall_dispatch(zen_syscall_args_t *args);

/* Userspace-side syscall trigger */
int32_t zen_syscall(zen_syscall_t number, int32_t a0, int32_t a1,
                    int32_t a2, int32_t a3);

#endif /* ZEN_SYSCALL_H */
