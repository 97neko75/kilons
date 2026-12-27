#ifndef KILONS_COMMON_H
#define KILONS_COMMON_H
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static inline int complain(const char *name)
{
    perror(name);
    return 1;
}

static inline int usage(const char *synopsis)
{
    dprintf(2,"usage: %s\n",synopsis);
    return 2;
}

static inline int number(const char *s,unsigned base,unsigned long *result)
{
    if(!s || !isdigit((unsigned char)*s))return -1;
    char *end;
    errno=0;
    unsigned long n=strtoul(s,&end,base);
    if(errno || *end)return -1;
    *result=n;
    return 0;
}

static inline int finish_output(void)
{
    return fflush(stdout)<0 || ferror(stdout)?complain("stdout"):0;
}

static inline int send_bytes(int fd,const void *src,size_t len)
{
    const unsigned char *p=src;
    while(len) {
        ssize_t n=write(fd,p,len);
        if(n<0 && errno==EINTR)continue;
        if(n<=0){if(!n)errno=EIO;return -1;}
        p+=n;
        len-=(size_t)n;
    }
    return 0;
}

static inline FILE *input_file(const char *name)
{
    if(!name || !strcmp(name,"-")){clearerr(stdin);return stdin;}
    return fopen(name,"r");
}

static inline int finish_input(FILE *f,const char *name)
{
    int error=ferror(f)?errno:0;
    if(f!=stdin && fclose(f)<0 && !error)error=errno;
    if(!error)return 0;
    errno=error;
    return complain(name?name:"stdin");
}

static inline char *last_component(char *s)
{
    size_t len=strlen(s);
    while(len>1 && s[len-1]=='/')s[--len]=0;
    char *last=strrchr(s,'/');
    return last && last[1]?last+1:s;
}

static inline const char *destination(const char *dest,int directory,const char *source,char *buffer)
{
    if(!directory)return dest;
    /* Only trim slashes in the destination name. The original argument may
       name a directory or supply the literal contents of a symbolic link. */
    const char *end=source+strlen(source);
    while(end>source && end[-1]=='/')end--;
    const char *base=end;
    while(base>source && base[-1]!='/')base--;
    size_t n=strlen(dest);
    if(end-base>=PATH_MAX){errno=ENAMETOOLONG;return NULL;}
    int len=snprintf(buffer,PATH_MAX,"%s%s%.*s",dest,n && dest[n-1]=='/'?"":"/",(int)(end-base),base);
    if(len<0 || len>=PATH_MAX){errno=ENAMETOOLONG;return NULL;}
    return buffer;
}
#endif
