#include "native.h"
#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
struct native_dirent { unsigned long ino; char name[128]; };
long __kilons_getdents(long fd,void *buf,size_t size)
{
    size_t used=0;
    while(used<size) {
        long pos=kilons_raw(8,fd,0,SEEK_CUR,0,0,0);
        if(pos<0)return used?(long)used:pos;
        struct native_dirent in;
        long n=kilons_raw(0,fd,(long)&in,sizeof in,0,0,0);
        if(n<=0)return used?(long)used:n;
        if(n!=sizeof in){(void)kilons_raw(8,fd,pos,SEEK_SET,0,0,0);return used?(long)used:-EIO;}
        size_t len=0;while(len<sizeof in.name && in.name[len])len++;
        if(len==sizeof in.name){(void)kilons_raw(8,fd,pos,SEEK_SET,0,0,0);return used?(long)used:-EIO;}
        size_t reclen=(offsetof(struct dirent,d_name)+len+1+7)&~(size_t)7;
        if(reclen>size-used) {
            (void)kilons_raw(8,fd,pos,SEEK_SET,0,0,0);
            return used?(long)used:-EINVAL;
        }
        long next=kilons_raw(8,fd,0,SEEK_CUR,0,0,0);
        if(next<0)return used?(long)used:next;
        struct dirent *out=(void *)((char *)buf+used);
        memset(out,0,reclen);out->d_ino=in.ino;out->d_off=next;out->d_reclen=reclen;
        memcpy(out->d_name,in.name,len+1);
        used+=reclen;
    }
    return used;
}

static unsigned char mode_type(mode_t mode)
{
    if(S_ISREG(mode))return DT_REG;
    if(S_ISDIR(mode))return DT_DIR;
    if(S_ISLNK(mode))return DT_LNK;
    if(S_ISFIFO(mode))return DT_FIFO;
    if(S_ISCHR(mode))return DT_CHR;
    if(S_ISBLK(mode))return DT_BLK;
    if(S_ISSOCK(mode))return DT_SOCK;
    return DT_UNKNOWN;
}
ssize_t posix_getdents(int fd,void *buf,size_t size,int flags)
{
    struct stat st;
    if(flags&~DT_FORCE_TYPE){errno=EINVAL;return -1;}
    if(!buf && size){errno=EFAULT;return -1;}
    if(fstat(fd,&st)<0)return -1;
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    size_t used=0;
    while(used<size) {
        off_t start=lseek(fd,0,SEEK_CUR);
        if(start<0)return used?(ssize_t)used:-1;
        struct native_dirent entry;
        long n=kilons_raw(0,fd,(long)&entry,sizeof entry,0,0,0);
        if(n<=0){if(n<0)errno=-n;return used?(ssize_t)used:(n<0?-1:0);}
        size_t len=strnlen(entry.name,sizeof entry.name);
        size_t reclen=(offsetof(struct posix_dent,d_name)+len+1+sizeof(ino_t)-1)&~(sizeof(ino_t)-1);
        unsigned char type=DT_UNKNOWN;
        if(n!=sizeof entry || len==sizeof entry.name || reclen>size-used ||
           ((flags&DT_FORCE_TYPE) && fstatat(fd,entry.name,&st,AT_SYMLINK_NOFOLLOW)<0)) {
            int err=(n!=sizeof entry || len==sizeof entry.name)?EIO:
                reclen>size-used?EINVAL:errno;
            (void)lseek(fd,start,SEEK_SET);errno=err;return used?(ssize_t)used:-1;
        }
        if(flags&DT_FORCE_TYPE)type=mode_type(st.st_mode);
        off_t next=lseek(fd,0,SEEK_CUR);
        if(next<0){int err=errno;(void)lseek(fd,start,SEEK_SET);errno=err;return used?(ssize_t)used:-1;}
        unsigned char *p=(unsigned char *)buf+used;
        memset(p,0,reclen);
        struct posix_dent h={.d_ino=entry.ino,.d_off=next,.d_reclen=reclen,.d_type=type};
        memcpy(p,&h,offsetof(struct posix_dent,d_name));
        memcpy(p+offsetof(struct posix_dent,d_name),entry.name,len+1);
        used+=reclen;
    }
    return used;
}
