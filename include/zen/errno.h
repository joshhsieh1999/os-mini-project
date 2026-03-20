#ifndef ZEN_ERRNO_H
#define ZEN_ERRNO_H

#define ZEN_OK          0
#define ZEN_ENOMEM     (-1)   /* Out of memory */
#define ZEN_EINVAL     (-2)   /* Invalid argument */
#define ZEN_ENOENT     (-3)   /* No such file or entry */
#define ZEN_EBADF      (-4)   /* Bad file descriptor */
#define ZEN_EAGAIN     (-5)   /* Try again */
#define ZEN_ENOPROC    (-6)   /* No available process slot */
#define ZEN_ENOSYS     (-7)   /* Syscall not implemented */
#define ZEN_EEXIST     (-8)   /* Entry already exists */
#define ZEN_ENOSPC     (-9)   /* No space left */
#define ZEN_EFAULT     (-10)  /* Bad address */
#define ZEN_EPANIC     (-99)  /* Unrecoverable kernel error */

#endif /* ZEN_ERRNO_H */
