/* POSIX named shared memory uses the writable RAM filesystem namespace.
 * open/unlink retain the usual inode lifetime across unlink and close. */
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stddef.h>

#ifndef KILONS_SHM_PREFIX
#define KILONS_SHM_PREFIX "/tmp/.kilons-shm-"
#endif
#define SHM_NAME_MAX 96

static int shm_path(const char *name,char *path)
{
    static const char prefix[]=KILONS_SHM_PREFIX;
    if(!name){errno=EFAULT;return -1;}
    if(*name=='/')name++;
    if(!*name){errno=EINVAL;return -1;}
    size_t n=0;
    while(name[n]) {
        unsigned char c=(unsigned char)name[n];
        if(c=='/'){errno=EINVAL;return -1;}
        if(n==SHM_NAME_MAX){errno=ENAMETOOLONG;return -1;}
        n++;
    }
    for(size_t i=0;i<sizeof prefix-1;i++)path[i]=prefix[i];
    for(size_t i=0;i<=n;i++)path[sizeof prefix-1+i]=name[i];
    return 0;
}

int shm_open(const char *name,int flags,mode_t mode)
{
    char path[sizeof KILONS_SHM_PREFIX+SHM_NAME_MAX];
    int access=flags&O_ACCMODE;
    if((access!=O_RDONLY && access!=O_RDWR) ||
       (flags&~(O_ACCMODE|O_CREAT|O_EXCL|O_TRUNC|O_CLOEXEC))) {
        errno=EINVAL;return -1;
    }
    if(shm_path(name,path)<0)return -1;
    int fd=open(path,flags|O_CLOEXEC|O_NOFOLLOW,mode);
    if(fd<0)return -1;
    struct stat st;
    if(fstat(fd,&st)<0) {
        int saved=errno;(void)close(fd);errno=saved;return -1;
    }
    if(!S_ISREG(st.st_mode)) {
        (void)close(fd);errno=EINVAL;return -1;
    }
    return fd;
}

int shm_unlink(const char *name)
{
    char path[sizeof KILONS_SHM_PREFIX+SHM_NAME_MAX];
    if(shm_path(name,path)<0)return -1;
    return unlink(path);
}
