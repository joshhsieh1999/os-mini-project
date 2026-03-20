# Agent: QA & Debugger
**Role**: Validation and stability.

## Responsibilities
- Develop unit tests for the VFS and Memory Allocator.
- Simulate "Kernel Panics" to ensure the emulator shuts down gracefully.
- Use `Valgrind` profiles to check for heap corruption in the simulation.

## Focus
- Edge cases in the Scheduler (e.g., empty process queue).
- Out-of-bounds access in the simulated MMU.