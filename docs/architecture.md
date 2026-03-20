# ZenOS Architecture

## System Overview

ZenOS emulates a monolithic kernel running in a single userspace process.
All "hardware" is simulated: physical RAM is a heap-allocated block, the timer
is a software counter, interrupts are synchronous callbacks, and context
switches use explicit register save/restore via aarch64 assembly.

## Layer Diagram

```
┌────────────────────────────────────────────────┐
│  User Processes (C functions as entry points)  │
│  - Call zen_syscall() to request kernel service │
├────────────────────────────────────────────────┤
│  System Call Interface                         │
│  - zen_syscall() raises IRQ_SYSCALL            │
│  - Dispatch table routes to handler functions  │
│  - 32 syscall slots (exit, yield, open, etc.)  │
├────────┬──────────┬────────────┬───────────────┤
│Scheduler│ Software │    VFS     │   kprintf     │
│         │   MMU    │            │               │
│ PCB tbl │ Frame    │ Inode tbl  │ Kernel log    │
│ RR queue│ bitmap   │ Dir ops    │ to stderr     │
│ Context │ Page tbl │ File R/W   │               │
│ switch  │ Translate│ Buf cache  │               │
├─────────┴──────────┴────────────┴───────────────┤
│  Hardware Abstraction Layer (HAL)               │
│  - Physical RAM: single calloc(16 MiB)          │
│  - Timer: monotonic tick counter                │
│  - IRQ: callback table (TIMER, SYSCALL, FAULT)  │
│  - Context: asm register save/restore            │
│  - Per-process stacks (from RAM block)           │
└─────────────────────────────────────────────────┘
```

## Boot Sequence

1. `main()` calls `kernel_main()`
2. `hal_init()` — allocates 16 MiB RAM block
3. `syscall_init()` — zeros dispatch table
4. `mmu_init()` — zeros frame bitmap, reserves frames 0-3
5. `sched_init()` — zeros process table, registers process syscalls
6. `vfs_init()` — creates root inode, registers VFS syscalls
7. Register IRQ handlers (timer, syscall, fault)
8. Create init process (PID 1)
9. Enter main loop: `kernel_tick()` + `sched_run_current()`
10. On shutdown: cleanup in reverse init order, `exit(0)`

## Context Switch Flow

Each process has its own stack (8 KiB, carved from the HAL RAM block).
`hal_context_switch(old, new)` is an aarch64 assembly routine that saves
callee-saved registers (x19-x28, fp, lr, sp, d8-d15) into `old`, loads
from `new`, and `ret`s into the new context.

```
kernel_main loop
  │
  ├─ sched_run_current()
  │   └─ hal_context_switch(&g_kernel_ctx, &pcb->context)
  │       [saves kernel regs, loads process regs, ret]
  │
  │   ... process runs on its own stack ...
  │
  │   zen_syscall(SYS_YIELD)
  │     └─ sched_yield()
  │         └─ hal_context_switch(&pcb->context, &g_kernel_ctx)
  │             [saves process regs, loads kernel regs, ret]
  │
  └── sched_run_current() returns ── kernel loop continues
```

For a freshly created process, `hal_context_init` sets `lr` to a
trampoline function that calls `pcb->entry()` then `sched_exit(0)`.

## Memory Model

- **Physical RAM**: 16 MiB (`ZEN_PHYS_RAM_SIZE`), 4 KiB pages (`ZEN_PAGE_SIZE`)
- **Frame allocator**: Bitmap over 4096 frames. Frame 0 reserved (NULL guard).
- **Page tables**: Single-level, 256 entries per process = 1 MiB virtual space
- **PTE format**: `[31:12] frame | [2] dirty | [1] accessed | [0] present`

## File System

- **Inodes**: 256 max, types FILE and DIR
- **Direct blocks**: 8 per inode = 32 KiB max file size
- **Directories**: Entries stored in data blocks, `{ino, name[64]}`
- **Buffer cache**: 16 entries, LRU eviction, write-back on flush
- **FD tables**: 16 per process, 64 global open file entries

## Process Model

- **Max processes**: 64
- **States**: UNUSED → READY ↔ RUNNING → ZOMBIE, RUNNING → WAITING → READY
- **Scheduling**: Round-robin, 10-tick quantum
- **Ready queue**: Intrusive circular singly-linked list
