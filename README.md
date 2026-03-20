# ZenOS

A Linux-style kernel emulator written in C11 that runs entirely in userspace.

## What it implements

- **HAL** — 16 MiB simulated RAM, timer, IRQ controller, register-based context switching (aarch64 assembly)
- **Scheduler** — round-robin process management with PCBs and READY/RUNNING/WAITING/ZOMBIE states
- **Software MMU** — bitmap frame allocator, per-process page tables, virtual-to-physical translation
- **VFS** — in-memory file system with inodes, directories, file I/O, and an LRU buffer cache

No external dependencies beyond libc.

## Build

```bash
make          # build build/zenos
make test     # run all 68 unit tests
make valgrind # run tests under Valgrind
make clean    # remove build artifacts
```

Requires GCC with C11 support (`-std=c11 -Wall -Wextra -Werror`).

## Project layout

```
include/zen/   — kernel headers (hal, syscall, process, mmu, vfs)
src/           — implementation (hal/, kernel/, lib/)
tests/         — unit tests for each subsystem
docs/          — architecture notes
```

See [ROADMAP.md](ROADMAP.md) for the incremental build plan and [docs/architecture.md](docs/architecture.md) for design details.
# os-mini-project
