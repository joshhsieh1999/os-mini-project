# ZenOS — Development Roadmap

## Overview

ZenOS is a C-based Linux-style kernel emulator that runs entirely in userspace.
It implements core OS concepts — process scheduling, virtual memory, and a file
system — as a monolithic kernel simulation built on a Hardware Abstraction Layer.

---

## Phase 1: Core Loop & System Call Interface

**Goal:** Boot the kernel, establish the HAL, and dispatch system calls.

### Deliverables
- Hardware Abstraction Layer: physical RAM (16 MiB block), timer, IRQ controller,
  context-switch primitives (aarch64 register save/restore assembly)
- System call dispatch table (32 slots) with software interrupt mechanism
- `kernel_main()` boot sequence and tick-based main loop
- `kprintf()` kernel logging utility
- Unit tests for HAL and syscall dispatch

### Milestone
`make && ./build/zenos` prints boot message and exits cleanly.
`make test` passes all HAL and syscall tests. Zero Valgrind leaks.

---

## Phase 2: Process Management

**Goal:** Create, schedule, and context-switch between simulated processes.

### Deliverables
- Process Control Block (PCB) with states: UNUSED, READY, RUNNING, WAITING, ZOMBIE
- Round-robin scheduler with configurable quantum (circular ready queue)
- Context switching: kernel <-> process via explicit register save/restore
- Syscalls: `exit`, `yield`, `getpid`, `sleep`, `shutdown`
- Zombie reaping and process slot recycling

### Milestone
PID 1 (`init`) boots, prints its PID, and shuts down.
Three processes demonstrate round-robin rotation via kprintf output.

---

## Phase 3: Virtual Memory

**Goal:** Simulate paged virtual memory with a software MMU.

### Deliverables
- Bitmap frame allocator (4096 frames from the 16 MiB RAM block)
- Single-level page tables (256 entries per process = 1 MiB virtual space)
- Page table entry format: frame number, present/accessed/dirty bits
- `mmu_translate()` with page fault generation on unmapped access
- `sbrk` syscall for dynamic memory allocation
- Process stacks allocated via frame allocator (replaces Phase 2 bump allocator)

### Milestone
Frame alloc/free works. Per-process page tables created/destroyed.
Virtual-to-physical translation resolves correctly. `sbrk` syscall operational.

---

## Phase 4: Virtual File System

**Goal:** Implement an in-memory file system with Unix-like semantics.

### Deliverables
- Inode table (256 inodes, file and directory types)
- Directory operations: lookup, link, unlink
- File operations via syscalls: `open`, `close`, `read`, `write`
- Per-process file descriptor tables (16 FDs per process)
- Global open file table (64 entries)
- LRU buffer cache (16 entries) over physical RAM blocks
- Root directory (inode 1) with `.` and `..` entries

### Milestone
Full integration: boot -> create file -> write -> read -> verify -> shutdown.
All tests pass. Zero Valgrind leaks on complete lifecycle.

---

## Directory Structure

```
josh-os/
├── CLAUDE.md              # Architecture and conventions
├── ROADMAP.md             # This file
├── Makefile               # Build orchestration
├── docs/
│   └── architecture.md    # Detailed design document
├── include/
│   ├── zen/
│   │   ├── types.h        # Fixed-width typedefs
│   │   ├── errno.h        # Error codes
│   │   ├── config.h       # Compile-time constants
│   │   ├── hal.h          # HAL interface
│   │   ├── kernel.h       # Kernel entry and control
│   │   ├── syscall.h      # Syscall numbers and dispatch
│   │   ├── process.h      # PCB and scheduler
│   │   ├── mmu.h          # Virtual memory
│   │   └── vfs.h          # File system
│   └── test/
│       └── test.h         # Test assertion macros
├── src/
│   ├── main.c             # Entry point
│   ├── hal/
│   │   ├── hal.c          # HAL core implementation
│   │   └── hal_timer.c    # System clock
│   ├── kernel/
│   │   ├── kernel.c       # Boot sequence and main loop
│   │   ├── syscall.c      # Syscall dispatch
│   │   ├── process.c      # Scheduler
│   │   ├── mmu.c          # Software MMU
│   │   └── vfs.c          # File system
│   └── lib/
│       └── kprintf.c      # Kernel print utility
└── tests/
    ├── test_main.c        # Test runner
    ├── test_hal.c         # HAL tests
    ├── test_syscall.c     # Syscall tests
    ├── test_process.c     # Scheduler tests
    ├── test_mmu.c         # MMU tests
    └── test_vfs.c         # VFS tests
```
