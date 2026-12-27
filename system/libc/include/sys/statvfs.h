#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_STATVFS_H
#define KILONS_SYS_STATVFS_H
typedef unsigned long fsblkcnt_t;
typedef unsigned long fsfilcnt_t;
struct statvfs {
    unsigned long f_bsize,f_frsize;
    fsblkcnt_t f_blocks,f_bfree,f_bavail;
    fsfilcnt_t f_files,f_ffree,f_favail;
    unsigned long f_fsid,f_flag,f_namemax;
};
#define ST_RDONLY 1UL
int statvfs(const char *__restrict,struct statvfs *__restrict);
int fstatvfs(int,struct statvfs *);
#endif

#ifdef __cplusplus
}
#endif
