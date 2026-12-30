#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "syscall_internal.h"

char *realpath(const char *restrict path,char *restrict resolved)
{
    char canonical[PATH_MAX];
    if(k_posix_result(k_syscall3(512,(long)path,(long)canonical,sizeof canonical))<0)return NULL;
    if(!resolved)return strdup(canonical);
    return strcpy(resolved,canonical);
}

static uint64_t temp_serial;

static void temp_suffix(char *suffix,uint64_t serial)
{
    static const char alphabet[]="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for(unsigned i=0;i<6;i++){suffix[i]=alphabet[serial%62];serial/=62;}
}

static int temporary(char *pattern,int directory,int flags)
{
    size_t len=strlen(pattern);
    if(len<6 || strcmp(pattern+len-6,"XXXXXX")){errno=EINVAL;return -1;}
    struct timespec now={0};
    (void)clock_gettime(CLOCK_MONOTONIC,&now);
    uint64_t serial=(uint64_t)now.tv_sec*1000000000+(unsigned long)now.tv_nsec+
        (uint64_t)getpid()*104729+temp_serial++;
    for(unsigned tries=0;tries<256;tries++) {
        temp_suffix(pattern+len-6,serial+tries);
        int result=directory?mkdir(pattern,0700):open(pattern,O_RDWR|O_CREAT|O_EXCL|flags,0600);
        if(result>=0)return result;
        if(errno!=EEXIST)break;
    }
    memcpy(pattern+len-6,"XXXXXX",6);
    return -1;
}

int mkstemp(char *pattern){return temporary(pattern,0,0);}
int mkostemp(char *pattern,int flags)
{
    const int allowed=O_APPEND|O_SYNC|O_DSYNC|O_RSYNC|O_CLOEXEC|O_CLOFORK;
    if(flags&~allowed){errno=EINVAL;return -1;}
    return temporary(pattern,0,flags);
}
char *mkdtemp(char *pattern){return temporary(pattern,1,0)<0?NULL:pattern;}

