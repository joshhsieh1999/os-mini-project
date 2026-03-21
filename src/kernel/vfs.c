#include "zen/vfs.h"
#include "zen/net.h"
#include "zen/hal.h"
#include "zen/mmu.h"
#include "zen/process.h"
#include "zen/syscall.h"
#include "zen/kernel.h"
#include "zen/errno.h"
#include <string.h>

/* ── Global State ── */
static zen_inode_t      g_inode_table[ZEN_MAX_INODES];
static zen_open_file_t  g_open_file_table[ZEN_MAX_OPEN_FILES];
static zen_bcache_entry_t g_bcache[ZEN_BCACHE_SIZE];

/* ── Buffer Cache ── */

static zen_bcache_entry_t *bcache_find(uint32_t frame)
{
    for (uint32_t i = 0; i < ZEN_BCACHE_SIZE; i++) {
        if (g_bcache[i].frame == frame && frame != 0) {
            g_bcache[i].last_access = hal_timer_ticks();
            return &g_bcache[i];
        }
    }
    return NULL;
}

static zen_bcache_entry_t *bcache_evict(void)
{
    /* Find an empty slot first */
    for (uint32_t i = 0; i < ZEN_BCACHE_SIZE; i++) {
        if (g_bcache[i].frame == 0) {
            return &g_bcache[i];
        }
    }

    /* LRU eviction */
    uint32_t lru_idx = 0;
    uint64_t lru_time = g_bcache[0].last_access;
    for (uint32_t i = 1; i < ZEN_BCACHE_SIZE; i++) {
        if (g_bcache[i].last_access < lru_time) {
            lru_time = g_bcache[i].last_access;
            lru_idx = i;
        }
    }

    /* Flush if dirty */
    zen_bcache_entry_t *entry = &g_bcache[lru_idx];
    if (entry->dirty && entry->frame != 0) {
        hal_ram_write(entry->frame * ZEN_PAGE_SIZE, entry->data, ZEN_PAGE_SIZE);
    }

    entry->frame = 0;
    entry->dirty = false;
    return entry;
}

const uint8_t *bcache_read(uint32_t frame)
{
    zen_bcache_entry_t *entry = bcache_find(frame);
    if (entry) {
        return entry->data;
    }

    entry = bcache_evict();
    entry->frame = frame;
    entry->dirty = false;
    entry->last_access = hal_timer_ticks();
    hal_ram_read(entry->data, frame * ZEN_PAGE_SIZE, ZEN_PAGE_SIZE);
    return entry->data;
}

uint8_t *bcache_write(uint32_t frame)
{
    zen_bcache_entry_t *entry = bcache_find(frame);
    if (entry) {
        entry->dirty = true;
        return entry->data;
    }

    entry = bcache_evict();
    entry->frame = frame;
    entry->dirty = true;
    entry->last_access = hal_timer_ticks();
    hal_ram_read(entry->data, frame * ZEN_PAGE_SIZE, ZEN_PAGE_SIZE);
    return entry->data;
}

void bcache_flush(void)
{
    for (uint32_t i = 0; i < ZEN_BCACHE_SIZE; i++) {
        if (g_bcache[i].dirty && g_bcache[i].frame != 0) {
            hal_ram_write(g_bcache[i].frame * ZEN_PAGE_SIZE,
                          g_bcache[i].data, ZEN_PAGE_SIZE);
            g_bcache[i].dirty = false;
        }
    }
}

/* ── Inode Operations ── */

zen_ino_t vfs_inode_alloc(zen_inode_type_t type)
{
    /* Inode 0 is reserved (invalid), start from 1 */
    for (uint32_t i = 1; i < ZEN_MAX_INODES; i++) {
        if (g_inode_table[i].type == ZEN_INODE_FREE) {
            memset(&g_inode_table[i], 0, sizeof(zen_inode_t));
            g_inode_table[i].ino  = i;
            g_inode_table[i].type = type;
            g_inode_table[i].link_count = 1;
            return i;
        }
    }
    return 0;
}

void vfs_inode_free(zen_ino_t ino)
{
    if (ino == 0 || ino >= ZEN_MAX_INODES) {
        return;
    }
    zen_inode_t *ip = &g_inode_table[ino];

    /* Free data blocks */
    for (uint32_t i = 0; i < ZEN_INODE_DIRECT_BLOCKS; i++) {
        if (ip->blocks[i] != 0) {
            mmu_frame_free(ip->blocks[i]);
            ip->blocks[i] = 0;
        }
    }

    ip->type = ZEN_INODE_FREE;
    ip->ino  = 0;
}

zen_inode_t *vfs_inode_get(zen_ino_t ino)
{
    if (ino == 0 || ino >= ZEN_MAX_INODES) {
        return NULL;
    }
    if (g_inode_table[ino].type == ZEN_INODE_FREE) {
        return NULL;
    }
    return &g_inode_table[ino];
}

/* ── Directory Operations ── */

zen_ino_t vfs_dir_lookup(zen_ino_t dir_ino, const char *name)
{
    zen_inode_t *dir = vfs_inode_get(dir_ino);
    if (!dir || dir->type != ZEN_INODE_DIR) {
        return 0;
    }

    /* Scan directory entries in block 0 */
    if (dir->blocks[0] == 0) {
        return 0;
    }

    const uint8_t *data = bcache_read(dir->blocks[0]);
    const zen_dirent_t *entries = (const zen_dirent_t *)data;

    for (uint32_t i = 0; i < ZEN_DIRENTS_PER_BLOCK; i++) {
        if (entries[i].ino != 0 && strncmp(entries[i].name, name, ZEN_MAX_FILENAME) == 0) {
            return entries[i].ino;
        }
    }
    return 0;
}

int32_t vfs_dir_link(zen_ino_t dir_ino, const char *name, zen_ino_t ino)
{
    zen_inode_t *dir = vfs_inode_get(dir_ino);
    if (!dir || dir->type != ZEN_INODE_DIR) {
        return ZEN_EINVAL;
    }

    if (dir->blocks[0] == 0) {
        return ZEN_ENOSPC;
    }

    /* Check for duplicate */
    if (vfs_dir_lookup(dir_ino, name) != 0) {
        return ZEN_EEXIST;
    }

    uint8_t *data = bcache_write(dir->blocks[0]);
    zen_dirent_t *entries = (zen_dirent_t *)data;

    /* Find a free slot */
    for (uint32_t i = 0; i < ZEN_DIRENTS_PER_BLOCK; i++) {
        if (entries[i].ino == 0) {
            entries[i].ino = ino;
            strncpy(entries[i].name, name, ZEN_MAX_FILENAME);
            entries[i].name[ZEN_MAX_FILENAME] = '\0';
            return ZEN_OK;
        }
    }
    return ZEN_ENOSPC;
}

int32_t vfs_dir_unlink(zen_ino_t dir_ino, const char *name)
{
    zen_inode_t *dir = vfs_inode_get(dir_ino);
    if (!dir || dir->type != ZEN_INODE_DIR || dir->blocks[0] == 0) {
        return ZEN_ENOENT;
    }

    uint8_t *data = bcache_write(dir->blocks[0]);
    zen_dirent_t *entries = (zen_dirent_t *)data;

    for (uint32_t i = 0; i < ZEN_DIRENTS_PER_BLOCK; i++) {
        if (entries[i].ino != 0 && strncmp(entries[i].name, name, ZEN_MAX_FILENAME) == 0) {
            entries[i].ino = 0;
            entries[i].name[0] = '\0';
            return ZEN_OK;
        }
    }
    return ZEN_ENOENT;
}

/* ── Open File Table helpers ── */

static int32_t oft_alloc(zen_ino_t ino, uint32_t flags)
{
    for (uint32_t i = 0; i < ZEN_MAX_OPEN_FILES; i++) {
        if (g_open_file_table[i].ino == 0) {
            g_open_file_table[i].ino = ino;
            g_open_file_table[i].ref_count = 1;
            g_open_file_table[i].offset = 0;
            g_open_file_table[i].flags = flags;
            return (int32_t)i;
        }
    }
    return -1;
}

static void oft_release(int32_t idx)
{
    if (idx < 0 || idx >= (int32_t)ZEN_MAX_OPEN_FILES) {
        return;
    }
    zen_open_file_t *of = &g_open_file_table[idx];
    if (of->ref_count > 0) {
        of->ref_count--;
    }
    if (of->ref_count == 0) {
        of->ino = 0;
    }
}

/* ── File Operations ── */

zen_fd_t vfs_open(const char *path, uint32_t flags)
{
    if (!path || path[0] != '/') {
        return ZEN_EINVAL;
    }

    /* Path resolution from root (inode 1) */
    zen_ino_t current_ino = 1;
    const char *p = path + 1; /* Skip leading '/' */

    /* Handle root path */
    if (*p == '\0') {
        /* Opening root directory itself */
        int32_t oft_idx = oft_alloc(1, flags);
        if (oft_idx < 0) {
            return ZEN_ENOMEM;
        }
        /* Find FD slot in current process */
        zen_pcb_t *proc = sched_current();
        if (!proc) {
            oft_release(oft_idx);
            return ZEN_EINVAL;
        }
        for (uint32_t i = 0; i < ZEN_MAX_FD; i++) {
            if (proc->fd_table[i].type == ZEN_FD_NONE) {
                proc->fd_table[i].type   = ZEN_FD_FILE;
                proc->fd_table[i].inode  = 1;
                proc->fd_table[i].offset = 0;
                proc->fd_table[i].flags  = flags;
                return (zen_fd_t)i;
            }
        }
        oft_release(oft_idx);
        return ZEN_EBADF;
    }

    /* Walk path components */
    char component[ZEN_MAX_FILENAME + 1];
    while (*p) {
        /* Extract next component */
        uint32_t len = 0;
        while (*p && *p != '/' && len < ZEN_MAX_FILENAME) {
            component[len++] = *p++;
        }
        component[len] = '\0';

        /* Skip trailing slash */
        if (*p == '/') {
            p++;
        }

        bool is_last = (*p == '\0');

        zen_ino_t found = vfs_dir_lookup(current_ino, component);

        if (found == 0) {
            if (is_last && (flags & ZEN_O_CREAT)) {
                /* Create new file */
                zen_ino_t new_ino = vfs_inode_alloc(ZEN_INODE_FILE);
                if (new_ino == 0) {
                    return ZEN_ENOSPC;
                }
                int32_t rc = vfs_dir_link(current_ino, component, new_ino);
                if (rc != ZEN_OK) {
                    vfs_inode_free(new_ino);
                    return rc;
                }
                found = new_ino;
            } else {
                return ZEN_ENOENT;
            }
        }

        if (!is_last) {
            /* Must be a directory to continue traversal */
            zen_inode_t *ip = vfs_inode_get(found);
            if (!ip || ip->type != ZEN_INODE_DIR) {
                return ZEN_ENOENT;
            }
        }

        current_ino = found;
    }

    /* Truncate if requested */
    if (flags & ZEN_O_TRUNC) {
        zen_inode_t *ip = vfs_inode_get(current_ino);
        if (ip && ip->type == ZEN_INODE_FILE) {
            for (uint32_t i = 0; i < ZEN_INODE_DIRECT_BLOCKS; i++) {
                if (ip->blocks[i] != 0) {
                    mmu_frame_free(ip->blocks[i]);
                    ip->blocks[i] = 0;
                }
            }
            ip->size = 0;
        }
    }

    /* Allocate open file table entry */
    int32_t oft_idx = oft_alloc(current_ino, flags);
    if (oft_idx < 0) {
        return ZEN_ENOMEM;
    }

    /* Allocate FD in process table */
    zen_pcb_t *proc = sched_current();
    if (!proc) {
        oft_release(oft_idx);
        return ZEN_EINVAL;
    }

    for (uint32_t i = 0; i < ZEN_MAX_FD; i++) {
        if (proc->fd_table[i].type == ZEN_FD_NONE) {
            proc->fd_table[i].type   = ZEN_FD_FILE;
            proc->fd_table[i].inode  = current_ino;
            proc->fd_table[i].offset = 0;
            proc->fd_table[i].flags  = flags;
            return (zen_fd_t)i;
        }
    }

    oft_release(oft_idx);
    return ZEN_EBADF;
}

int32_t vfs_close(zen_fd_t fd)
{
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) {
        return ZEN_EBADF;
    }
    zen_fd_entry_t *fde = &proc->fd_table[fd];

    if (fde->type == ZEN_FD_SOCKET) {
        int32_t rc = net_close(fde->sock_idx);
        fde->type     = ZEN_FD_NONE;
        fde->sock_idx = 0;
        fde->flags    = 0;
        return rc;
    }

    if (fde->type != ZEN_FD_FILE) {
        return ZEN_EBADF;
    }

    fde->type   = ZEN_FD_NONE;
    fde->inode  = 0;
    fde->offset = 0;
    fde->flags  = 0;
    return ZEN_OK;
}

zen_ssize_t vfs_read(zen_fd_t fd, void *buf, uint32_t count)
{
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) {
        return ZEN_EBADF;
    }
    zen_fd_entry_t *fde = &proc->fd_table[fd];
    if (fde->type != ZEN_FD_FILE) {
        return ZEN_EBADF;
    }

    zen_inode_t *ip = vfs_inode_get(fde->inode);
    if (!ip || ip->type != ZEN_INODE_FILE) {
        return ZEN_EINVAL;
    }

    /* Clamp to available data */
    if (fde->offset >= ip->size) {
        return 0;
    }
    uint32_t avail = ip->size - fde->offset;
    if (count > avail) {
        count = avail;
    }

    uint8_t *dst = (uint8_t *)buf;
    uint32_t bytes_read = 0;

    while (bytes_read < count) {
        uint32_t block_idx   = fde->offset / ZEN_PAGE_SIZE;
        uint32_t block_off   = fde->offset % ZEN_PAGE_SIZE;
        uint32_t chunk       = ZEN_PAGE_SIZE - block_off;
        if (chunk > count - bytes_read) {
            chunk = count - bytes_read;
        }

        if (block_idx >= ZEN_INODE_DIRECT_BLOCKS || ip->blocks[block_idx] == 0) {
            break;
        }

        const uint8_t *data = bcache_read(ip->blocks[block_idx]);
        memcpy(dst + bytes_read, data + block_off, chunk);
        bytes_read += chunk;
        fde->offset += chunk;
    }

    return (zen_ssize_t)bytes_read;
}

zen_ssize_t vfs_write(zen_fd_t fd, const void *buf, uint32_t count)
{
    zen_pcb_t *proc = sched_current();
    if (!proc || fd < 0 || fd >= (zen_fd_t)ZEN_MAX_FD) {
        return ZEN_EBADF;
    }
    zen_fd_entry_t *fde = &proc->fd_table[fd];
    if (fde->type != ZEN_FD_FILE) {
        return ZEN_EBADF;
    }

    zen_inode_t *ip = vfs_inode_get(fde->inode);
    if (!ip || ip->type != ZEN_INODE_FILE) {
        return ZEN_EINVAL;
    }

    /* Check max file size */
    if (fde->offset + count > ZEN_MAX_FILE_SIZE) {
        if (fde->offset >= ZEN_MAX_FILE_SIZE) {
            return ZEN_ENOSPC;
        }
        count = ZEN_MAX_FILE_SIZE - fde->offset;
    }

    const uint8_t *src = (const uint8_t *)buf;
    uint32_t bytes_written = 0;

    while (bytes_written < count) {
        uint32_t block_idx = fde->offset / ZEN_PAGE_SIZE;
        uint32_t block_off = fde->offset % ZEN_PAGE_SIZE;
        uint32_t chunk     = ZEN_PAGE_SIZE - block_off;
        if (chunk > count - bytes_written) {
            chunk = count - bytes_written;
        }

        if (block_idx >= ZEN_INODE_DIRECT_BLOCKS) {
            break;
        }

        /* Allocate block on demand */
        if (ip->blocks[block_idx] == 0) {
            uint32_t frame = mmu_frame_alloc();
            if (frame == 0) {
                break;
            }
            ip->blocks[block_idx] = frame;
        }

        uint8_t *data = bcache_write(ip->blocks[block_idx]);
        memcpy(data + block_off, src + bytes_written, chunk);
        bytes_written += chunk;
        fde->offset += chunk;

        /* Update file size */
        if (fde->offset > ip->size) {
            ip->size = fde->offset;
        }
    }

    return bytes_written > 0 ? (zen_ssize_t)bytes_written : ZEN_ENOSPC;
}

/* ── Syscall Handlers ── */

static int32_t handle_open(zen_syscall_args_t *args)
{
    /* args[0] = pointer to path string (in real address space),
       args[1] = flags */
    const char *path = (const char *)args->args[0];
    uint32_t flags = (uint32_t)args->args[1];
    return vfs_open(path, flags);
}

static int32_t handle_close(zen_syscall_args_t *args)
{
    return vfs_close((zen_fd_t)args->args[0]);
}

static int32_t handle_read(zen_syscall_args_t *args)
{
    zen_fd_t fd = (zen_fd_t)args->args[0];
    void *buf   = (void *)args->args[1];
    uint32_t count = (uint32_t)args->args[2];
    return vfs_read(fd, buf, count);
}

static int32_t handle_write(zen_syscall_args_t *args)
{
    zen_fd_t fd      = (zen_fd_t)args->args[0];
    const void *buf  = (const void *)args->args[1];
    uint32_t count   = (uint32_t)args->args[2];
    return vfs_write(fd, buf, count);
}

/* ── VFS Lifecycle ── */

void vfs_init(void)
{
    memset(g_inode_table, 0, sizeof(g_inode_table));
    memset(g_open_file_table, 0, sizeof(g_open_file_table));
    memset(g_bcache, 0, sizeof(g_bcache));

    /* Create root directory (inode 1) */
    zen_ino_t root = vfs_inode_alloc(ZEN_INODE_DIR);
    if (root != 1) {
        kprintf("vfs_init: root inode is %u, expected 1\n", root);
    }
    g_inode_table[root].mode = 0755;

    /* Allocate a data block for root directory entries */
    uint32_t frame = mmu_frame_alloc();
    if (frame == 0) {
        kprintf("vfs_init: failed to allocate root dir block\n");
        return;
    }
    g_inode_table[root].blocks[0] = frame;

    /* Add "." and ".." entries */
    vfs_dir_link(root, ".", root);
    vfs_dir_link(root, "..", root);

    /* Register VFS syscalls */
    syscall_register(ZEN_SYS_OPEN, handle_open);
    syscall_register(ZEN_SYS_CLOSE, handle_close);
    syscall_register(ZEN_SYS_READ, handle_read);
    syscall_register(ZEN_SYS_WRITE, handle_write);
}

void vfs_shutdown(void)
{
    bcache_flush();

    /* Free all inodes */
    for (uint32_t i = 1; i < ZEN_MAX_INODES; i++) {
        if (g_inode_table[i].type != ZEN_INODE_FREE) {
            vfs_inode_free(i);
        }
    }

    memset(g_open_file_table, 0, sizeof(g_open_file_table));
    memset(g_bcache, 0, sizeof(g_bcache));
}
