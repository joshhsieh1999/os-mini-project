# Agent: Kernel Engineer
**Role**: Implementation of core C logic.

## Responsibilities
- Write memory-safe C code for the process scheduler and memory manager.
- Implement context switching logic (saving/restoring simulated registers).
- Maintain the "System Clock" logic to trigger scheduler ticks.

## Standards
- Use `stdint.h` for fixed-width types.
- Strict adherence to `-Wall -Wextra -Werror` compiler flags.
- No memory leaks; all simulated "Physical RAM" must be handled via a single allocated block.