# ZenOS — Userspace Kernel Emulator

## Architecture

ZenOS is a C11 monolithic kernel emulator that simulates Linux-style OS abstractions
entirely in userspace. It runs as a single process, using `setjmp`/`longjmp` for
cooperative and preemptive context switching between simulated processes.

### Layering

```
┌─────────────────────────────────────────────┐
│  Simulated User Processes (entry functions) │
├─────────────────────────────────────────────┤
│  Syscall Interface (zen_syscall → dispatch) │
├──────────┬──────────┬───────────┬───────────┤
│ Scheduler│ Software │   VFS     │  kprintf  │
│ (RR PCBs)│   MMU    │ (inodes)  │           │
├──────────┴──────────┴───────────┴───────────┤
│  Hardware Abstraction Layer (HAL)           │
│  - Physical RAM (single calloc block)       │
│  - Timer (monotonic tick counter)           │
│  - IRQ controller (callback dispatch)       │
│  - Context switch (setjmp/longjmp wrappers) │
└─────────────────────────────────────────────┘
```

### Key Design Decisions

- **Single allocation**: The HAL allocates one 16 MiB block via `calloc`. All simulated
  physical memory lives inside this block. No other `malloc` calls in the kernel.
- **HAL boundary**: The kernel never includes `<setjmp.h>`, `<stdlib.h>`, or `<time.h>`
  directly. All hardware-like operations go through `hal_*()` functions.
- **Context switching**: `setjmp` saves kernel/process contexts. `longjmp` switches
  between them. The kernel saves its context in `g_kernel_ctx` before dispatching to
  a process. Processes return to the kernel by saving their own context and `longjmp`-ing
  back to `g_kernel_ctx`.
- **Interrupt model**: Synchronous callback-based. `hal_irq_raise()` calls the registered
  handler immediately. Timer IRQ triggers `sched_tick()`. Syscall IRQ triggers dispatch.
- **Single-level page tables**: 256 entries per process = 1 MiB virtual address space.
  Keeps the MMU simple while demonstrating paging concepts.

### Build

```bash
make          # Build build/zenos
make test     # Build and run tests
make valgrind # Run tests under Valgrind
make clean    # Remove build artifacts
```

### Compiler Flags

All code compiles with: `-std=c11 -Wall -Wextra -Werror -g -Iinclude`

### Conventions

- Use `stdint.h` fixed-width types (`uint32_t`, `int32_t`, etc.)
- All ZenOS types prefixed with `zen_` (e.g., `zen_pid_t`, `zen_addr_t`)
- All HAL functions prefixed with `hal_`
- All scheduler functions prefixed with `sched_`
- All MMU functions prefixed with `mmu_`
- All VFS functions prefixed with `vfs_`
- Error codes defined in `zen/errno.h`, always negative except `ZEN_OK = 0`
- Silence unused parameters with `(void)param;`
- No external libraries beyond libc
