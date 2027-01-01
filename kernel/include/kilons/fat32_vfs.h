#ifndef KILONS_FAT32_VFS_H
#define KILONS_FAT32_VFS_H
#include <stddef.h>
#include <stdbool.h>
#include <kilons/ramfs.h>
/* Single mounted FAT32 volume. Writes require a writable block device with flush. */
int fat32_vfs_attach(int device);
int fat32_vfs_open(const char *,unsigned,int);
int fat32_vfs_close(int);
int fat32_vfs_read(int,void *,size_t);
int fat32_vfs_seek(int,size_t);
int fat32_vfs_stat(const char *,struct ramfs_info *);
int fat32_vfs_fstat(int,struct ramfs_info *);
int fat32_vfs_readdir(const char *,unsigned,struct ramfs_dirent *);
bool fat32_vfs_writable(void);
int fat32_vfs_sync(void);
int fat32_vfs_detach(void);
int fat32_vfs_write(int,const void *,size_t);
int fat32_vfs_ftruncate(int,size_t);
int fat32_vfs_truncate(const char *,size_t);
int fat32_vfs_mkdir(const char *,unsigned);
int fat32_vfs_unlink(const char *);
int fat32_vfs_rmdir(const char *);
int fat32_vfs_rename(const char *,const char *);
#endif
