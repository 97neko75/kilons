#ifndef KILONS_PUBLIC_DIRENT_H
#define KILONS_PUBLIC_DIRENT_H
#include <sys/types.h>
#include <stddef.h>
typedef unsigned short reclen_t;
struct posix_dent {
    ino_t d_ino;
    off_t d_off;
    reclen_t d_reclen;
    unsigned char d_type;
    char d_name[];
};
#define DT_UNKNOWN 0
#define DT_FIFO 1
#define DT_CHR 2
#define DT_DIR 4
#define DT_BLK 6
#define DT_REG 8
#define DT_LNK 10
#define DT_SOCK 12
#define DT_FORCE_TYPE 1
ssize_t posix_getdents(int,void *,size_t,int);

/* The kernel and libc share the fixed-size readdir record. */
#ifndef KILONS_DIRENT_H
#define KILONS_DIRENT_H
struct dirent { unsigned long d_ino; char d_name[128]; };
typedef struct directory_stream DIR;
DIR *fdopendir(int);
int dirfd(DIR *);
void rewinddir(DIR *);
void seekdir(DIR *,long);
long telldir(DIR *);
DIR *opendir(const char *);
struct dirent *readdir(DIR *);
int closedir(DIR *);
int alphasort(const struct dirent **,const struct dirent **);
int scandir(const char *__restrict,struct dirent ***__restrict,
            int (*)(const struct dirent *),int (*)(const struct dirent **,const struct dirent **));
#endif
#endif
