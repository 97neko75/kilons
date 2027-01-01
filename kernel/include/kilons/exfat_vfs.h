#ifndef KILONS_EXFAT_VFS_H
#define KILONS_EXFAT_VFS_H
#include <kilons/ramfs.h>
/* Single mounted exFAT volume. Paths are relative to its root. */
#include <stdbool.h>
int exfat_vfs_attach(int);
int exfat_vfs_detach(void);
int exfat_vfs_open(const char *,unsigned,int);
int exfat_vfs_close(int);
int exfat_vfs_read(int,void *,size_t);
int exfat_vfs_seek(int,size_t);
int exfat_vfs_stat(const char *,struct ramfs_info *);
int exfat_vfs_fstat(int,struct ramfs_info *);
int exfat_vfs_readdir(const char *,unsigned,struct ramfs_dirent *);
bool exfat_vfs_writable(void);
int exfat_vfs_sync(void);
int exfat_vfs_write(int,const void *,size_t);
int exfat_vfs_ftruncate(int,size_t);
int exfat_vfs_truncate(const char *,size_t);
int exfat_vfs_mkdir(const char *,unsigned);
int exfat_vfs_unlink(const char *);
int exfat_vfs_rmdir(const char *);
int exfat_vfs_rename(const char *,const char *);
#endif
