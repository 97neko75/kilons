/* Bounded, reproducible guest lifecycle stress. All files live in a new
 * private directory under /tmp. No external disks are touched. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static volatile sig_atomic_t stop;
static void interrupt(int n) {(void)n;stop=1;}
static int io(int fd,void *buf,size_t n,int writing) {
    unsigned char *p=buf;
    while(n) {
        ssize_t k=writing?write(fd,p,n):read(fd,p,n);
        if(k<0 && errno==EINTR && !stop)continue;
        if(k<=0)return -1;
        p+=k;n-=(size_t)k;
    }
    return 0;
}
static int collect(pid_t child) {
    int status;
    pid_t result;
    do {result=waitpid(child,&status,0);}while(result<0 && errno==EINTR);
    return result==child && WIFEXITED(status) && !WEXITSTATUS(status)?0:-1;
}
static int cycle(unsigned round,const char *a,const char *b) {
    const size_t size=3*4096;
    int fd=-1,pipefd[2]={-1,-1},result=-1;
    unsigned char *mem=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(mem==MAP_FAILED)return -1;
    for(size_t i=0;i<size;i++)mem[i]=(unsigned char)(i+round);
    if(mprotect(mem+4096,4096,PROT_READ)<0)goto done;
    if(pipe(pipefd)<0)goto done;
    pid_t child=fork();
    if(child<0)goto done;
    if(!child) {
        close(pipefd[0]);
        unsigned char v=mem[4096];
        mem[0]^=0xff;
        int ok=v==(unsigned char)round && mem[0]!=(unsigned char)round &&
               io(pipefd[1],&v,1,1)==0;
        close(pipefd[1]);_exit(ok?0:1);
    }
    close(pipefd[1]);pipefd[1]=-1;
    unsigned char value=0;
    int received=io(pipefd[0],&value,1,0);
    int waited=collect(child);
    if(received || waited || value!=(unsigned char)round || mem[0]!=(unsigned char)round)goto done;
    close(pipefd[0]);pipefd[0]=-1;
    if(mprotect(mem+4096,4096,PROT_READ|PROT_WRITE)<0)goto done;
    fd=open(a,O_CREAT|O_EXCL|O_RDWR,0600);
    if(fd<0 || io(fd,mem,size,1)<0 || ftruncate(fd,size+4096)<0)goto done;
    unsigned char zero=1;
    if(pread(fd,&zero,1,(off_t)size)!=1 || zero)goto done;
    unsigned char *shared=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(shared==MAP_FAILED)goto done;
    shared[4097]=(unsigned char)(round^0x5a);
    int coherent=pread(fd,&value,1,4097)==1 && value==(unsigned char)(round^0x5a);
    if(msync(shared,size,MS_SYNC)<0)coherent=0;
    if(munmap(shared,size)<0)coherent=0;
    if(!coherent || fsync(fd)<0)goto done;
    if(close(fd)<0){fd=-1;goto done;}fd=-1;
    if(rename(a,b)<0 || unlink(b)<0)goto done;
    result=0;
done:
    if(fd>=0)close(fd);
    if(pipefd[0]>=0)close(pipefd[0]);
    if(pipefd[1]>=0)close(pipefd[1]);
    munmap(mem,size);
    if(result){unlink(a);unlink(b);}
    return result;
}
int main(int argc,char **argv) {
    unsigned long rounds=100;
    if(argc>2){fprintf(stderr,"usage: soak [ROUNDS]\n");return 2;}
    if(argc==2) {
        char *end=NULL;errno=0;rounds=strtoul(argv[1],&end,10);
        if(errno || !*argv[1] || *end || rounds<1 || rounds>100000) {
            fprintf(stderr,"soak: rounds must be 1..100000\n");return 2;
        }
    }
    struct sigaction action={0};action.sa_handler=interrupt;sigemptyset(&action.sa_mask);
    if(sigaction(SIGINT,&action,NULL)<0 || sigaction(SIGTERM,&action,NULL)<0)return 1;
    char dir[]="/tmp/kilons-soak-XXXXXX",a[96],b[96];
    if(!mkdtemp(dir)){perror("soak mkdtemp");return 1;}
    if(snprintf(a,sizeof a,"%s/a",dir)<0 || snprintf(b,sizeof b,"%s/b",dir)<0) {
        rmdir(dir);return 1;
    }
    unsigned completed=0;
    for(;completed<rounds && !stop;completed++) {
        if(cycle(completed,a,b)<0)break;
        if((completed+1)%100==0)printf("soak: %u/%lu\n",completed+1,rounds);
    }
    int clean=rmdir(dir);
    if(completed==rounds && !clean){printf("soak: %u rounds PASS\n",completed);return 0;}
    fprintf(stderr,"soak: stopped at %u/%lu rounds\n",completed,rounds);return 1;
}
