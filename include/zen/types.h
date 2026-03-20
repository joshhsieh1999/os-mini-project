#ifndef ZEN_TYPES_H
#define ZEN_TYPES_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef int32_t  zen_pid_t;     /* Process ID (-1 = invalid) */
typedef int32_t  zen_fd_t;      /* File descriptor (-1 = invalid) */
typedef uint32_t zen_ino_t;     /* Inode number (0 = invalid) */
typedef uint32_t zen_addr_t;    /* Simulated virtual address */
typedef uint32_t zen_paddr_t;   /* Simulated physical address */
typedef uint16_t zen_mode_t;    /* Permission bit-mask */
typedef int32_t  zen_ssize_t;   /* Signed size for return values */
typedef uint32_t zen_off_t;     /* File offset */
typedef uint16_t zen_syscall_t; /* System call number */

#endif /* ZEN_TYPES_H */
