#ifndef KILONS_STATVFS_ABI_H
#define KILONS_STATVFS_ABI_H
/* AMD64 system-call result. All fields use the native unsigned long ABI. */
struct kilons_statvfs {
    unsigned long bsize,frsize,blocks,bfree,bavail,files,ffree,favail,fsid,flag,namemax;
};
#define KILONS_ST_RDONLY 1UL
#endif
