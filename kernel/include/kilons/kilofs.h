#ifndef KILONS_KILOFS_H
#define KILONS_KILOFS_H
#include <stddef.h>
#include <kilons/file_time.h>
#include <stdint.h>
#include "../../../include/statvfs_abi.h"
#define KFS_BLOCK 4096U
#define KFS_MAX_BLOCKS 65536U
/* KILOFS v3 is a non-journaled, little-endian block-group format.
 * Every group reserves its first eight blocks for a superblock copy,
 * descriptor table, block bitmap, inode bitmap and 128 fixed-size inodes. */
#define KFS_GROUP_BLOCKS 1024U
#define KFS_GROUP_INODES 128U
#define KFS_GROUP_META 8U
#define KFS_MAX_GROUPS (KFS_MAX_BLOCKS / KFS_GROUP_BLOCKS)
#define KFS_MAX_INODES (KFS_MAX_GROUPS * KFS_GROUP_INODES)
#define KFS_INODES KFS_MAX_INODES
#define KFS_DATA_START KFS_GROUP_META
#define KFS_DIRECT_BLOCKS 16U
#define KFS_POINTERS_PER_BLOCK (KFS_BLOCK/sizeof(uint32_t))
#define KFS_NAME_MAX 121U
#define KFS_HANDLES 256U
#define KFS_FORMAT_VERSION 3U
#define KFS_STATE_CLEAN 1U
#define KFS_STATE_DIRTY 2U
#define KFS_MAX_FILE_BLOCKS (KFS_MAX_BLOCKS-KFS_DATA_START)
#define KFS_CACHE_SLOTS 24U
#define KFS_READ 1U
#define KFS_WRITE 2U
#define KFS_KIND_FILE 1U
#define KFS_KIND_DIR 2U
#define KFS_KIND_SYMLINK 3U
#define KFS_KIND_FIFO 4U
#define KFS_KIND_SOCKET 5U
/* Each callback returns 0 on success, a negative errno on failure.
 * flush must establish durability for a writable mount. Never access a
 * user pointer from these callbacks; they run strictly in Ring 0. */
struct kfs_device {
    void *context;
    uint32_t total_blocks;
    int (*read)(void *, uint32_t, void *);
    int (*write)(void *, uint32_t, const void *);
    int (*flush)(void *);
};
struct kfs_node {
    uint16_t kind,mode;
    uint32_t uid,gid,links,parent;
    uint64_t size;
    uint32_t direct[KFS_DIRECT_BLOCKS];
    uint32_t indirect,double_indirect;
    struct file_times times;
};
struct kfs_info {
    struct file_times times;
    unsigned blocks;
    uint32_t ino,uid,gid,links;
    uint16_t kind,mode;
    uint64_t size;
};
struct kfs_dirent {char name[KFS_NAME_MAX+1];uint32_t ino;uint8_t kind;};
struct kfs_cache_slot {uint32_t block;uint8_t data[KFS_BLOCK];uint8_t valid,dirty,rank;};
struct kfs_handle {uint32_t ino;uint64_t offset;unsigned flags;unsigned used;};
#define KFS_NAME_CACHE_SLOTS 512U
struct kfs_name_cache { uint32_t parent,ino; uint8_t kind,valid; char name[KFS_NAME_MAX+1]; };
struct kilofs {
    struct kfs_device dev;
    struct kfs_name_cache names[KFS_NAME_CACHE_SLOTS];
    struct kfs_cache_slot cache[KFS_CACHE_SLOTS];
    struct kfs_handle handles[KFS_HANDLES];
    uint8_t scratch[KFS_BLOCK];
    uint8_t audit_blocks[KFS_MAX_BLOCKS/8],audit_inodes[KFS_MAX_INODES/8];
    uint8_t audit_seen[KFS_MAX_BLOCKS/8],pending_blocks[KFS_MAX_BLOCKS/8];
    uint8_t pending_inodes[KFS_MAX_INODES/8];
    uint32_t audit_refs[KFS_MAX_INODES],audit_links[KFS_MAX_INODES];
    uint32_t audit_parent[KFS_MAX_INODES],audit_owner[KFS_MAX_INODES];
    uint32_t audit_queue[KFS_MAX_INODES];
    /* Scratch hash table for detecting duplicate names within one directory. */
    uint32_t audit_names[8192];
    uint8_t audit_kind[KFS_MAX_INODES],audit_entry_kind[KFS_MAX_INODES];
    uint32_t cursor,groups,inode_count,data_start;
    unsigned disk_state,io_error;
    /* Re-entrant UP guard for the complete filesystem state. It prevents
     * interrupt re-entry while metadata/cache operations are in flight;
     * SMP ownership is intentionally not claimed by this prototype. */
    unsigned guard_depth;
    uint64_t guard_flags;
    unsigned mounted,readonly;
    uint32_t uid,gid;
};
int kfs_format(struct kilofs *,struct kfs_device);
int kfs_mount(struct kilofs *,struct kfs_device,int readonly);
int kfs_sync(struct kilofs *);
/* Offline growth only. The caller must extend the backing device first and
 * retain a backup. A failed operation leaves the volume dirty. */
int kfs_grow(struct kilofs *,uint32_t new_blocks);
int kfs_space(struct kilofs *,struct kilons_statvfs *);
int kfs_unmount(struct kilofs *);
/* Offline check only. Dirty volumes may be inspected or repaired explicitly. */
int kfs_mount_check(struct kilofs *,struct kfs_device,int readonly);
/* Boot-time recovery for an exclusively owned, writable volume. A dirty
 * volume is checked read-only first. Ambiguous damage is never repaired. */
int kfs_mount_recover(struct kilofs *,struct kfs_device,int *recovered);
int kfs_fsck(struct kilofs *,unsigned *errors);
/* Read-only preflight. structural!=0 means automatic repair must not run. */
int kfs_fsck_assess(struct kilofs *,unsigned *errors,int *structural);
/* Offline repair restores proven allocation bits and link counts, and
 * preserves recoverable orphan non-directories in lost+found. */
int kfs_fsck_repair(struct kilofs *,unsigned *errors);
int kfs_open(struct kilofs *,const char *,unsigned,int create,unsigned mode);
int kfs_close(struct kilofs *,int);
int kfs_read(struct kilofs *,int,void *,size_t);
int kfs_write(struct kilofs *,int,const void *,size_t);
int kfs_seek(struct kilofs *,int,uint64_t);
int kfs_fstat(struct kilofs *,int,struct kfs_info *);
int kfs_stat(struct kilofs *,const char *,struct kfs_info *);
int kfs_readdir(struct kilofs *,const char *,unsigned,struct kfs_dirent *);
int kfs_mknod(struct kilofs *,const char *,unsigned,unsigned);
int kfs_symlink(struct kilofs *,const char *target,const char *path);
int kfs_readlink(struct kilofs *,const char *path,char *buf,size_t size);
int kfs_mkdir(struct kilofs *,const char *,unsigned mode);
int kfs_rmdir(struct kilofs *,const char *);
int kfs_update_metadata(struct kilofs *,const char *,int,const struct inode_update *);
int kfs_link(struct kilofs *,const char *,const char *);
int kfs_unlink(struct kilofs *,const char *);
int kfs_rename(struct kilofs *,const char *,const char *);
int kfs_truncate(struct kilofs *,const char *,uint64_t);
int kfs_ftruncate(struct kilofs *,int,uint64_t);
int kfs_fchmod(struct kilofs *,int,unsigned);
int kfs_chmod(struct kilofs *,const char *,unsigned);
#endif
