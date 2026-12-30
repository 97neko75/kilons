/* POSIX named shared memory using the same libc code on the host filesystem. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>
extern int kilons_shm_open(const char *,int,mode_t);
extern int kilons_shm_unlink(const char *);
int main(void)
{
    char name[80],plain[64];
    snprintf(plain,sizeof plain,"test-%ld",(long)getpid());
    snprintf(name,sizeof name,"/%s",plain);
    assert(kilons_shm_open("/",O_RDWR,0600)<0 && errno==EINVAL);
    assert(kilons_shm_open("/a/b",O_RDWR,0600)<0 && errno==EINVAL);
    assert(kilons_shm_open(name,O_WRONLY,0600)<0 && errno==EINVAL);
    int fd=kilons_shm_open(name,O_CREAT|O_EXCL|O_RDWR,0600);
    assert(fd>=0 && (fcntl(fd,F_GETFD)&FD_CLOEXEC));
    assert(kilons_shm_open(plain,O_CREAT|O_EXCL|O_RDWR,0600)<0 && errno==EEXIST);
    assert(!ftruncate(fd,1024*1024));
    unsigned char *a=mmap(NULL,1024*1024,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    int second=kilons_shm_open(plain,O_RDWR,0);
    unsigned char *b=mmap(NULL,1024*1024,PROT_READ|PROT_WRITE,MAP_SHARED,second,0);
    assert(a!=MAP_FAILED && b!=MAP_FAILED);
    a[999999]=42;
    unsigned char value=0;
    assert(b[999999]==42 && pread(second,&value,1,999999)==1 && value==42);
    assert(!kilons_shm_unlink(name));
    assert(kilons_shm_open(name,O_RDWR,0)<0 && errno==ENOENT);
    int fresh=kilons_shm_open(name,O_CREAT|O_EXCL|O_RDWR,0600);
    assert(fresh>=0 && !ftruncate(fresh,4096));
    assert(b[999999]==42);
    assert(!kilons_shm_unlink(plain));
    assert(!munmap(a,1024*1024) && !munmap(b,1024*1024));
    assert(!close(fd) && !close(second) && !close(fresh));
    puts("POSIX named shared memory / mmap / unlink lifetime PASS");
    return 0;
}
