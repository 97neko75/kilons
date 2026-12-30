#include <semaphore.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "syscall_internal.h"
#include "cancel_internal.h"
#include "../../include/tls_abi.h"

static int error(int e) { errno=e; return -1; }
int sem_init(sem_t *s,int shared,unsigned value)
{
    if(!s || value>SEM_VALUE_MAX)return error(EINVAL);
    if(shared!=0 && shared!=1)return error(EINVAL);
    s->shared=shared;
    __atomic_store_n(&s->value,value,__ATOMIC_RELAXED);
    __atomic_store_n(&s->initialized,1,__ATOMIC_RELEASE);return 0;
}
int sem_destroy(sem_t *s) { return s?0:error(EINVAL); }
int sem_getvalue(sem_t *restrict s,int *restrict value)
{
    if(!s || !value)return error(EINVAL);
    *value=(int)__atomic_load_n(&s->value,__ATOMIC_RELAXED);return 0;
}
int sem_post(sem_t *s)
{
    if(!s)return error(EINVAL);
    unsigned value=__atomic_load_n(&s->value,__ATOMIC_RELAXED);
    do {
        if(value==SEM_VALUE_MAX)return error(EOVERFLOW);
    } while(!__atomic_compare_exchange_n(&s->value,&value,value+1,1,
                                         __ATOMIC_RELEASE,__ATOMIC_RELAXED));
    (void)k_syscall6(KILONS_SYS_FUTEX_WAKE,(long)&s->value,1,0,s->shared,0,0);
    return 0;
}
static int take(sem_t *s)
{
    unsigned value=__atomic_load_n(&s->value,__ATOMIC_RELAXED);
    while(value) {
        if(__atomic_compare_exchange_n(&s->value,&value,value-1,1,
                                       __ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return 1;
    }
    return 0;
}
int sem_trywait(sem_t *s)
{
    if(!s)return error(EINVAL);
    return take(s)?0:error(EAGAIN);
}
int sem_wait(sem_t *s)
{
    if(!s)return error(EINVAL);
    k_cancel_enter();
    for(;;) {
        if(take(s)){k_cancel_leave();return 0;}
        long rc=k_syscall6(KILONS_SYS_FUTEX_WAIT,(long)&s->value,0,0,s->shared,0,0);
        if(rc<0 && rc!=-EAGAIN){k_cancel_leave();return error((int)-rc);}
    }
}
int sem_clockwait(sem_t *restrict s,clockid_t clock,const struct timespec *restrict deadline)
{
    if(!s || !deadline || (clock!=CLOCK_REALTIME && clock!=CLOCK_MONOTONIC) ||
       deadline->tv_nsec<0 || deadline->tv_nsec>=1000000000L)return error(EINVAL);
    k_cancel_enter();
    for(;;) {
        if(take(s)){k_cancel_leave();return 0;}
        struct timespec now,delay;
        if(clock_gettime(clock,&now)<0){k_cancel_leave();return -1;}
        if(deadline->tv_sec<now.tv_sec ||
           (deadline->tv_sec==now.tv_sec && deadline->tv_nsec<=now.tv_nsec))
            {k_cancel_leave();return error(ETIMEDOUT);}
        delay.tv_sec=deadline->tv_sec-now.tv_sec;
        delay.tv_nsec=deadline->tv_nsec-now.tv_nsec;
        if(delay.tv_nsec<0){delay.tv_nsec+=1000000000L;delay.tv_sec--;}
        long rc=k_syscall6(KILONS_SYS_FUTEX_WAIT_TIMED,(long)&s->value,0,(long)&delay,s->shared,0,0);
        if(rc<0 && rc!=-EAGAIN){k_cancel_leave();return error((int)-rc);}
    }
}
int sem_timedwait(sem_t *restrict s,const struct timespec *restrict deadline)
{
    return sem_clockwait(s,CLOCK_REALTIME,deadline);
}

/* Named semaphores live in the writable RAM filesystem. Unlink removes
 * the name while existing mappings retain the inode. */
#define SEM_NAME_MAX 96
static int sem_path(const char *name,char *path)
{
    static const char prefix[]="/tmp/.kilons-sem-";
    if(!name)return error(EFAULT);
    if(*name=='/')name++;
    if(!*name)return error(EINVAL);
    size_t n=0;
    while(name[n]) {
        if(name[n]=='/')return error(EINVAL);
        if(n==SEM_NAME_MAX)return error(ENAMETOOLONG);
        n++;
    }
    for(size_t i=0;i<sizeof prefix-1;i++)path[i]=prefix[i];
    for(size_t i=0;i<=n;i++)path[sizeof prefix-1+i]=name[i];
    return 0;
}
sem_t *sem_open(const char *name,int flags,...)
{
    char path[sizeof "/tmp/.kilons-sem-"+SEM_NAME_MAX];
    if((flags&~(O_CREAT|O_EXCL)) || sem_path(name,path)<0) {
        if(flags&~(O_CREAT|O_EXCL))errno=EINVAL;
        return SEM_FAILED;
    }
    mode_t mode=0;unsigned value=0;
    if(flags&O_CREAT) {
        va_list ap;va_start(ap,flags);
        mode=(mode_t)va_arg(ap,int);value=va_arg(ap,unsigned);va_end(ap);
        if(value>SEM_VALUE_MAX){errno=EINVAL;return SEM_FAILED;}
    }
    int created=0,fd=-1;
    if(flags&O_CREAT) {
        fd=open(path,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,mode);
        if(fd>=0)created=1;
        else if(errno!=EEXIST || (flags&O_EXCL))return SEM_FAILED;
    }
    if(fd<0)fd=open(path,O_RDWR|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return SEM_FAILED;
    if(created && ftruncate(fd,4096)<0) {
        int saved=errno;close(fd);unlink(path);errno=saved;return SEM_FAILED;
    }
    /* The creator may have published the name before sizing the file. */
    if(!created) {
        struct stat st;struct timespec pause={0,10000000};
        unsigned tries=0;
        while(fstat(fd,&st)==0 && st.st_size<4096 && tries++<500)
            (void)nanosleep(&pause,NULL);
        if(fstat(fd,&st)<0 || st.st_size<4096 || !S_ISREG(st.st_mode)) {
            close(fd);errno=EIO;return SEM_FAILED;
        }
    }
    sem_t *s=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    int saved=errno;close(fd);errno=saved;
    if(s==MAP_FAILED){if(created){saved=errno;unlink(path);errno=saved;}return SEM_FAILED;}
    if(created) {
        if(sem_init(s,1,value)<0){saved=errno;munmap(s,4096);unlink(path);errno=saved;return SEM_FAILED;}
    } else {
        struct timespec pause={0,10000000};unsigned tries=0;
        while(!__atomic_load_n(&s->initialized,__ATOMIC_ACQUIRE) && tries++<500)
            (void)nanosleep(&pause,NULL);
        if(!__atomic_load_n(&s->initialized,__ATOMIC_ACQUIRE)) {
            munmap(s,4096);errno=EIO;return SEM_FAILED;
        }
    }
    return s;
}
int sem_close(sem_t *s) {return s?munmap(s,4096):error(EINVAL);}
int sem_unlink(const char *name) {
    char path[sizeof "/tmp/.kilons-sem-"+SEM_NAME_MAX];
    return sem_path(name,path)<0?-1:unlink(path);
}
