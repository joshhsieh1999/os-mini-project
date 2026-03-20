# Skill: Virtual File System (VFS)
**Context**: Simulating a persistent storage layer in memory.

## Capabilities
- **Inode Mapping**: Designing a lookup table for filenames to Inode numbers.
- **Buffer Cache**: Implementing a simple cache to simulate "Disk I/O" delays.
- **File Descriptors**: Managing a per-process file descriptor table that maps to global Inodes.