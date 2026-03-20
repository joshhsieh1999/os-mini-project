# ZenOS Architecture

## System Overview

ZenOS emulates a monolithic kernel running in a single userspace process.
All "hardware" is simulated: physical RAM is a heap-allocated block, the timer
is a software counter, interrupts are synchronous callbacks, and context
switches use `setjmp`/`longjmp`.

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
│  - Context: setjmp/longjmp wrappers             │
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
9. Enter main loop: `kernel_tick()` + `sched_reap_zombies()`
10. On shutdown: cleanup in reverse init order, `exit(0)`

## Context Switch Flow

```
kernel_tick()
  │
  ├─ setjmp(g_kernel_ctx) ─── saves kernel return point
  │
  ├─ sched_run_current() ──── jumps into process
  │   │
  │   ├─ [first run] ──────── call entry(), sched_exit(0) on return
  │   └─ [resumed] ────────── longjmp(pcb->context)
  │
  │   ... process runs ...
  │
  │   zen_syscall(SYS_YIELD)
  │     │
  │     └─ sched_yield()
  │         ├─ setjmp(pcb->context) ── saves process state
  │         └─ longjmp(g_kernel_ctx) ── returns to kernel
  │
  └── back in kernel_tick() after setjmp returns non-zero
```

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
