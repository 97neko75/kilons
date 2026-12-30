#include <dirent.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <limits.h>

static unsigned char file_type(unsigned long mode)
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

ssize_t posix_getdents(int fd,void *buffer,size_t size,int flags)
{
    struct stat st;
    if(flags&~DT_FORCE_TYPE){errno=EINVAL;return -1;}
    if(!buffer && size){errno=EFAULT;return -1;}
    if(fstat(fd,&st)<0)return -1;
    if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
    size_t used=0;
    while(used<size) {
        off_t start=lseek(fd,0,SEEK_CUR);
        if(start<0)return used?(ssize_t)used:-1;
        struct dirent entry;
        ssize_t n=read(fd,&entry,sizeof entry);
        if(n<=0)return used?(ssize_t)used:n;
        if(n!=(ssize_t)sizeof entry) {errno=EIO;return used?(ssize_t)used:-1;}
        size_t name=0;
        while(name<sizeof entry.d_name && entry.d_name[name])name++;
        if(name==sizeof entry.d_name){(void)lseek(fd,start,SEEK_SET);errno=EIO;return used?(ssize_t)used:-1;}
        size_t length=(offsetof(struct posix_dent,d_name)+name+1+sizeof(ino_t)-1)&~(sizeof(ino_t)-1);
        if(length>size-used) {
            if(lseek(fd,start,SEEK_SET)<0)return used?(ssize_t)used:-1;
            if(!used){errno=EINVAL;return -1;}
            break;
        }
        off_t next=lseek(fd,0,SEEK_CUR);
        if(next<0){(void)lseek(fd,start,SEEK_SET);return used?(ssize_t)used:-1;}
        unsigned char type=DT_UNKNOWN;
        if(flags&DT_FORCE_TYPE) {
            if(fstatat(fd,entry.d_name,&st,AT_SYMLINK_NOFOLLOW)<0) {
                int error=errno;(void)lseek(fd,start,SEEK_SET);errno=error;
                return used?(ssize_t)used:-1;
            }
            type=file_type(st.st_mode);
        }
        unsigned char *dest=(unsigned char *)buffer+used;
        memset(dest,0,length);
        struct posix_dent header={.d_ino=entry.d_ino,.d_off=next,
                                 .d_reclen=(reclen_t)length,.d_type=type};
        memcpy(dest,&header,offsetof(struct posix_dent,d_name));
        memcpy(dest+offsetof(struct posix_dent,d_name),entry.d_name,name+1);
        used+=length;
    }
    return (ssize_t)used;
}
