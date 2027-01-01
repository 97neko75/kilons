#ifndef KILONS_ISO9660_VFS_H
#define KILONS_ISO9660_VFS_H
#include <kilons/ramfs.h>
int iso9660_vfs_attach(int);
void iso9660_vfs_detach(void);
int iso9660_vfs_open(const char *,unsigned,int);
int iso9660_vfs_close(int);
int iso9660_vfs_read(int,void *,size_t);
int iso9660_vfs_seek(int,size_t);
int iso9660_vfs_stat(const char *,struct ramfs_info *);
int iso9660_vfs_fstat(int,struct ramfs_info *);
int iso9660_vfs_readdir(const char *,unsigned,struct ramfs_dirent *);
#endif
