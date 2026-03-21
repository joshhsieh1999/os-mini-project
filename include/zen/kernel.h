#ifndef ZEN_KERNEL_H
#define ZEN_KERNEL_H

#include "zen/types.h"

/* Boot the kernel. Does not return on success. */
_Noreturn void kernel_main(void);

/* Kernel panic: log message and halt. */
_Noreturn void kernel_panic(const char *fmt, ...);

/* Kernel log output. */
void kprintf(const char *fmt, ...);

/* Run one iteration of the main loop. */
int32_t kernel_tick(void);

/* Request clean shutdown. */
void kernel_request_shutdown(void);

/* Check if shutdown was requested. */
bool kernel_shutdown_requested(void);

/* Reset shutdown flag (for test harness). */
void kernel_reset_shutdown(void);

#endif /* ZEN_KERNEL_H */
