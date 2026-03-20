#ifndef ZEN_VFS_H
#define ZEN_VFS_H

#include "zen/types.h"
#include "zen/config.h"

/* ── Inode Types ── */
typedef enum {
    ZEN_INODE_FREE = 0,
    ZEN_INODE_FILE = 1,
    ZEN_INODE_DIR  = 2
} zen_inode_type_t;

/* ── Open Flags ── */
#define ZEN_O_RDONLY    0x0001
#define ZEN_O_WRONLY    0x0002
#define ZEN_O_RDWR     (ZEN_O_RDONLY | ZEN_O_WRONLY)
#define ZEN_O_CREAT    0x0004
#define ZEN_O_TRUNC    0x0008

/* ── Inode Structure ── */
#define ZEN_INODE_DIRECT_BLOCKS  8U
#define ZEN_MAX_FILE_SIZE        (ZEN_INODE_DIRECT_BLOCKS * ZEN_PAGE_SIZE)

typedef struct {
    zen_ino_t         ino;
    zen_inode_type_t  type;
    zen_mode_t        mode;
    uint32_t          size;
    uint32_t          link_count;
    uint32_t          blocks[ZEN_INODE_DIRECT_BLOCKS];
} zen_inode_t;

/* ── Directory Entry ── */
typedef struct {
    zen_ino_t   ino;
    char        name[ZEN_MAX_FILENAME + 1];
} zen_dirent_t;

#define ZEN_DIRENTS_PER_BLOCK  (ZEN_PAGE_SIZE / sizeof(zen_dirent_t))

/* ── Buffer Cache ── */
#define ZEN_BCACHE_SIZE  16U

typedef struct {
    uint32_t    frame;
    bool        dirty;
    uint64_t    last_access;
    uint8_t     data[ZEN_PAGE_SIZE];
} zen_bcache_entry_t;

/* ── Global Open File Table ── */
#define ZEN_MAX_OPEN_FILES  64U

typedef struct {
    zen_ino_t   ino;
    uint32_t    ref_count;
    zen_off_t   offset;
    uint32_t    flags;
} zen_open_file_t;

/* ── VFS Interface ── */
void        vfs_init(void);
void        vfs_shutdown(void);

/* Inode operations */
zen_ino_t    vfs_inode_alloc(zen_inode_type_t type);
void         vfs_inode_free(zen_ino_t ino);
zen_inode_t *vfs_inode_get(zen_ino_t ino);

/* Directory operations */
zen_ino_t vfs_dir_lookup(zen_ino_t dir_ino, const char *name);
int32_t   vfs_dir_link(zen_ino_t dir_ino, const char *name, zen_ino_t ino);
int32_t   vfs_dir_unlink(zen_ino_t dir_ino, const char *name);

/* File operations */
zen_fd_t    vfs_open(const char *path, uint32_t flags);
int32_t     vfs_close(zen_fd_t fd);
zen_ssize_t vfs_read(zen_fd_t fd, void *buf, uint32_t count);
zen_ssize_t vfs_write(zen_fd_t fd, const void *buf, uint32_t count);

/* Buffer cache */
const uint8_t *bcache_read(uint32_t frame);
uint8_t       *bcache_write(uint32_t frame);
void           bcache_flush(void);

#endif /* ZEN_VFS_H */
