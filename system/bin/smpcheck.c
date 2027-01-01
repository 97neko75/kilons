/* Exercise independent processes on multiple CPUs. No privileged setup. */
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/wait.h>
#include <sys/mman.h>
#define WORKERS 6
struct result { uint64_t mask; int error; };
/* Each child changes mappings while the other CPUs run their own address
 * spaces. The kernel must complete remote TLB invalidations before reuse. */
static int mapping_stress(void) {
    for(unsigned round=0;round<8;round++) {
        size_t n=4096;
        volatile unsigned char *p=mmap(NULL,n,PROT_READ|PROT_WRITE,
                                       MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
        if(p==MAP_FAILED)return -1;
        p[0]=(unsigned char)round;p[n-1]=(unsigned char)(round+17);
        if(mprotect((void *)p,n,PROT_READ)<0 ||
           p[0]!=(unsigned char)round || p[n-1]!=(unsigned char)(round+17) ||
           mprotect((void *)p,n,PROT_READ|PROT_WRITE)<0) {
            (void)munmap((void *)p,n);return -1;
        }
        p[0]=0x5a;
        if(munmap((void *)p,n)<0)return -1;
    }
    return 0;
}
static int transfer(int fd,void *buf,size_t size,int writing) {
    size_t n=0;
    while(n<size) {
        ssize_t rc=writing?write(fd,(char *)buf+n,size-n):read(fd,(char *)buf+n,size-n);
        if(rc<0 && errno==EINTR)continue;
        if(rc<=0)return -1;
        n+=(size_t)rc;
    }
    return 0;
}
int main(int argc,char **argv) {
    int channel[2],started=0,failed=0;pid_t children[WORKERS];
    if(pipe(channel)){perror("smpcheck pipe");return 1;}
    for(int i=0;i<WORKERS;i++) {
        pid_t pid=fork();
        if(pid<0){perror("smpcheck fork");failed=1;break;}
        if(!pid) {
            close(channel[0]);
            struct result r={0};volatile uint64_t value=(unsigned)i+1;
            if(mapping_stress()<0)r.error=1;
            for(unsigned j=0;j<250;j++) {
                int cpu=sched_getcpu();
                if(cpu<0 || cpu>=64){r.error=1;break;}
                r.mask|=UINT64_C(1)<<cpu;
                for(unsigned k=0;k<40000;k++)value=value*1664525U+1013904223U;
            }
            int rc=transfer(channel[1],&r,sizeof r,1);
            close(channel[1]);_exit(rc || r.error?1:0);
        }
        children[started++]=pid;
    }
    close(channel[1]);uint64_t mask=0;
    for(int i=0;i<started;i++) {
        struct result r={0};
        if(transfer(channel[0],&r,sizeof r,0) || r.error) {failed=1;break;}
        mask|=r.mask;
    }
    close(channel[0]);
    for(int i=0;i<started;i++) {
        int status=0;pid_t rc;
        do {rc=waitpid(children[i],&status,0);}while(rc<0 && errno==EINTR);
        if(rc<0 || !WIFEXITED(status) || WEXITSTATUS(status))failed=1;
    }
    int multi=argc>1 && !strcmp(argv[1],"--multi");
    if(!mask || (multi && !(mask&(mask-1))))failed=1;
    printf("smpcheck: CPUs mask=%llx %s\n",(unsigned long long)mask,failed?"FAIL":"PASS");
    return failed;
}
