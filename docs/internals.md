# ZenOS Internals — MMU & Process Management

## Memory Management Unit

### Frame Allocator

The frame allocator manages physical memory as fixed-size 4 KiB frames carved from
the 16 MiB HAL RAM block (`ZEN_TOTAL_FRAMES = 4096`).

**Data structure**: A bitmap (`g_frame_bitmap[]`) where each bit represents one frame.
Bit 1 = allocated, bit 0 = free.

**Reserved frames**: Frames 0–3 are marked allocated at init to guard low memory
(NULL-page guard and stack bump region).

**Allocation** (`mmu_frame_alloc`): First-fit scan of the bitmap. Returns the first
free frame number and marks it allocated. The frame's memory is zeroed before return.

**Free** (`mmu_frame_free`): Clears the bitmap bit. No coalescing needed since every
allocation is exactly one frame.

**Introspection** (`mmu_free_frame_count`): Counts clear bits in the bitmap. Used by
the shell's `mem` command.

### Page Tables

Each process gets a single-level page table: 256 entries (`ZEN_PT_ENTRIES`) mapping
256 virtual pages = 1 MiB virtual address space.

**Page Table Entry format** (`zen_pte_t`, 32-bit):

```
 31            12  11       3  2       1        0
┌────────────────┬──────────┬───────┬──────────┬─────────┐
│  Frame Number  │ Reserved │ Dirty │ Accessed │ Present │
└────────────────┴──────────┴───────┴──────────┴─────────┘
```

- `PRESENT` (bit 0): Page is mapped and valid
- `ACCESSED` (bit 1): Set on read/write translation
- `DIRTY` (bit 2): Set on write

**Storage**: The page table itself occupies one physical frame (1024 bytes for 256 ×
4-byte entries, fitting within a 4 KiB frame). Created via `mmu_create_page_table`,
which allocates a frame and returns its physical address.

### Address Translation

`mmu_translate(pt_base, vaddr)`:

1. Extract virtual page number: `vpage = vaddr >> ZEN_PAGE_SHIFT`
2. Bounds check: `vpage < ZEN_PT_ENTRIES`
3. Read PTE from the page table frame
4. Check `PRESENT` flag — if clear, raise `ZEN_IRQ_FAULT` (page fault)
5. Extract frame number, compute `paddr = (frame << 12) | offset`
6. Set `ACCESSED` flag in the PTE

### sbrk (Heap Growth)

`mmu_sbrk(pt_base, &brk, increment)`:

- Computes the range of new pages between the old break and new break
- Maps each new page via `mmu_map_page` (allocates a frame, sets PRESENT)
- Grow-only: negative increment returns `ZEN_EINVAL`
- Updates `*brk` to the new value
- Returns the old break value (like POSIX sbrk)

### Lifecycle

- **Create** (`mmu_create_page_table`): Allocates one frame for the page table,
  zeroes it (all PTEs start non-present).
- **Destroy** (`mmu_destroy_page_table`): Walks all 256 PTEs. For each PRESENT entry,
  frees the mapped frame. Then frees the page table frame itself. This ensures no
  frame leaks when a process exits.

---

## Process Management

### Process Control Block

Each process is represented by a `zen_pcb_t` stored in a fixed-size table
(`g_proc_table[ZEN_MAX_PROCS]`, 64 slots). Key fields:

| Field               | Type             | Purpose                                 |
|---------------------|------------------|-----------------------------------------|
| `pid`               | `zen_pid_t`      | Unique process identifier (monotonic)   |
| `state`             | `zen_proc_state_t` | Current lifecycle state               |
| `context`           | `zen_context_t`  | Saved CPU registers for context switch  |
| `stack_base`        | `zen_paddr_t`    | Physical address of 8 KiB stack         |
| `quantum_remaining` | `uint32_t`       | Ticks left in current time slice        |
| `sleep_ticks`       | `uint32_t`       | Ticks until wakeup (WAITING state)      |
| `page_table_base`   | `zen_paddr_t`    | Physical address of page table frame    |
| `brk`               | `zen_addr_t`     | Current heap break                      |
| `fd_table[]`        | `zen_fd_entry_t` | Per-process file descriptor table       |
| `entry`             | `void (*)(void)` | Entry function pointer                  |
| `name`              | `char[32]`       | Human-readable process name             |
| `next_idx`          | `int32_t`        | Ready queue linkage (circular list)     |

### State Machine

```
                  sched_create_process
                         │
                         ▼
  ┌────────┐    ┌────────────────┐    ┌─────────────┐
  │ UNUSED │───►│     READY      │◄───│   WAITING   │
  └────────┘    └───────┬────────┘    └──────▲──────┘
                        │                     │
                 dequeue│              sched_sleep
                        ▼                     │
                ┌────────────────┐            │
                │    RUNNING     │────────────┘
                └───────┬────────┘
                        │
                  sched_exit
                        │
                        ▼
                ┌────────────────┐    ┌────────┐
                │    ZOMBIE      │───►│ UNUSED │
                └────────────────┘    └────────┘
                            sched_reap_zombies
```

Transitions:
- **UNUSED → READY**: `sched_create_process` initializes PCB and enqueues
- **READY → RUNNING**: Scheduler dequeues from ready queue on tick or yield
- **RUNNING → READY**: Quantum expires (preemption) or voluntary `sched_yield`
- **RUNNING → WAITING**: `sched_sleep(ticks)` — decremented each tick
- **WAITING → READY**: Sleep ticks reach zero, re-enqueued
- **RUNNING → ZOMBIE**: `sched_exit` or `sched_kill`
- **ZOMBIE → UNUSED**: `sched_reap_zombies` clears the slot for reuse

### Scheduling Algorithm

Round-robin with a 10-tick quantum (`ZEN_SCHED_QUANTUM`).

**Ready queue**: Circular singly-linked list using array indices (`next_idx` field).
`g_ready_head` and `g_ready_tail` track the front and back. Enqueue appends to tail;
dequeue removes from head.

**`sched_tick()`** (called on every timer IRQ):
1. Walk the process table, decrement `sleep_ticks` for WAITING processes.
   If any reach zero, move them to READY and enqueue.
2. If no process is running, dequeue one and set it RUNNING.
3. Otherwise, decrement the current process's quantum. If expired and the
   ready queue is non-empty, preempt: move current to READY, dequeue next.

### Context Switching

Context switching uses a hand-written aarch64 assembly routine
(`hal_context_switch`) that saves and restores callee-saved registers:

**Saved registers**: x19–x28, fp (x29), lr (x30), sp, d8–d15 (SIMD/FP callee-saved)

**Mechanism**:
1. `hal_context_switch(&from_ctx, &to_ctx)` saves all callee-saved registers into
   `from_ctx` (a `zen_context_t` struct).
2. Loads all callee-saved registers from `to_ctx`.
3. Returns via the restored `lr` — effectively "returning" into the target context.

This avoids `setjmp`/`longjmp` (which have portability issues and interact poorly
with compiler optimizations) in favor of explicit register manipulation.

### Entry Trampoline

New processes cannot be switched into directly because they have no saved context
to restore. Instead:

1. `sched_create_process` calls `hal_context_init`, which sets the context's `lr`
   to `context_entry_trampoline` and `sp` to the top of the allocated stack.
2. On first `hal_context_switch` into this context, the CPU "returns" to the
   trampoline.
3. The trampoline sets `g_in_process = 1` and unblocks SIGALRM (enabling
   preemption), then calls `pcb->entry()`.
4. If the entry function returns, the trampoline sets `g_in_process = 0` and calls
   `sched_exit(0)`.

### Stack Allocation

Each process receives an 8 KiB stack (`ZEN_PROC_STACK_SIZE`) allocated from the
HAL RAM block via a bump allocator. The first page (4 KiB) is skipped as a NULL
guard. Stacks are real host memory, so process C code runs on them natively — the
"simulated" aspect is that the kernel controls which stack is active via context
switching.

---

## Preemptive Timer Interrupts

### Overview

ZenOS uses POSIX `SIGALRM` + `setitimer(ITIMER_REAL)` to deliver asynchronous
timer interrupts every 10ms (`ZEN_TIMER_INTERVAL_US = 10000`). This enables true
preemption: a process stuck in `while(1){}` will be interrupted and the scheduler
can run other processes.

### g_in_process Flag

A volatile global `g_in_process` tracks whether process code or kernel code is
executing:

| Value | Meaning | Set by |
|-------|---------|--------|
| 1 | Process code (preemptible) | `context_entry_trampoline`, `zen_syscall` after dispatch, landing pad before resume |
| 0 | Kernel code (deferred) | `zen_syscall` before dispatch, signal handler during preemption, trampoline before `sched_exit` |

### Signal Handler (`sigalrm_handler`)

When SIGALRM fires:

- **If `g_in_process == 0`** (kernel code): increment `g_pending_ticks`, return.
  The kernel drains these ticks later via `hal_drain_pending_ticks()`.
- **If `g_in_process == 1`** (process code): capture full register state
  (x0–x30, SP, PC) from `ucontext_t` into the PCB's `preempt_*` fields. Set
  `g_in_process = 0`, increment `g_pending_ticks`, add SIGALRM to
  `uc->uc_sigmask` (blocks SIGALRM after sigreturn), redirect
  `uc->uc_mcontext.pc` to `hal_preempt_landing_pad`.

### Preemption Flow

```
Process running (g_in_process=1)
        │
   SIGALRM fires
        │
        ▼
Signal handler:
  1. Save full regs from ucontext → pcb->preempt_*
  2. g_in_process = 0
  3. Block SIGALRM via uc->uc_sigmask
  4. Redirect uc->uc_mcontext.pc → hal_preempt_landing_pad
        │
   sigreturn (all regs restored except PC)
        │
        ▼
hal_preempt_landing_pad():
  1. sched_preempt() → enqueue READY, unblock SIGALRM, hal_context_switch to kernel
  2. [kernel runs other processes...]
  3. Re-dispatched: set g_in_process=1, unblock SIGALRM
  4. hal_preempt_resume(regs, pc, sp) → restore all GPRs, branch to original PC
```

### hal_preempt_resume (Assembly)

A second assembly routine in `context_switch.S` that restores ALL 31 general-purpose
registers (not just callee-saved) from a preemption snapshot:

- Uses x16/x17 as scratch (AAPCS64 IP-scratch registers)
- Loads x2–x15, x18–x30 via `ldp` pairs
- Loads x0 and x1 last (since x0 holds the base pointer)
- Sets SP and branches to the saved PC

### Pending Ticks

`hal_drain_pending_ticks()` processes accumulated signal-generated ticks. Each call
to the drain invokes `hal_timer_tick()` → `hal_irq_raise(ZEN_IRQ_TIMER)` →
`sched_tick()`, preserving the existing IRQ chain. `kernel_tick()` falls back to a
manual `hal_timer_tick()` when no signal ticks are pending, ensuring the scheduler
always makes progress.

### Syscall Guard

`zen_syscall()` sets `g_in_process = 0` before dispatching and restores it to `1`
after. This prevents the signal handler from trying to preempt mid-syscall.

### Known Limitations

- **x16/x17 not restored**: Used as scratch in `hal_preempt_resume`. Per AAPCS64
  these are IP-scratch registers — no compiler-generated code preserves them across
  calls.
- **FP caller-saved regs (d0–d7, d16–d31)**: Not saved/restored across preemption.
  Callee-saved FP regs (d8–d15) are preserved by `hal_context_switch`.

---

## Shell Commands

The interactive shell (`shell_process`) runs as PID 2 and provides:

| Command | Description |
|---------|-------------|
| `help` | List all commands |
| `ps` | Show process table (PID, state, name) |
| `create` | Spawn a demo worker process |
| `kill <pid>` | Terminate a process |
| `timeout <sec>` | Set a timer that prints after N seconds |
| `ls` | List files in root directory |
| `cat <file>` | Print file contents |
| `touch <file>` | Create an empty file |
| `write <file> <text>` | Write text to a file |
| `rm <file>` | Remove a file |
| `mem` | Show free/total memory frames |
| `shutdown` | Clean shutdown |
| `clear` | Clear the terminal |

### timeout Command

`timeout <seconds>` creates a background process that sleeps for the given number
of seconds, then prints a message. Internally, the seconds are converted to ticks
via `seconds * (1000000 / ZEN_TIMER_INTERVAL_US)` — approximately 100 ticks per
second at the 10ms timer interval. The timeout process uses the standard
`ZEN_SYS_SLEEP` syscall, which puts it in WAITING state until the tick count expires.
