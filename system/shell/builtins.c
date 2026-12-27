/* Shared command implementations for /bin/sh, /bin/test and /bin/printf. */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "shell.h"

int sh_send(int fd,const char *str,size_t length)
{
    while(length) {
        ssize_t n=write(fd,str,length);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)return -1;
        str+=n;length-=(size_t)n;
    }
    return 0;
}

static int integer(const char *s,long *number)
{
    char *end;
    errno=0;
    *number=strtol(s,&end,10);
    return !errno && end!=s && !*end;
}

static int unary(const char *op,const char *path)
{
    if(op[0]!='-' || !op[1] || op[2])return 2;
    struct stat st;
    long fd;
    switch(op[1]) {
    case 'n':return !*path;
    case 'z':return !!*path;
    case 'e':return access(path,F_OK)!=0;
    case 'r':return access(path,R_OK)!=0;
    case 'w':return access(path,W_OK)!=0;
    case 'x':return access(path,X_OK)!=0;
    case 'h':case 'L':return lstat(path,&st)<0 || !S_ISLNK(st.st_mode);
    case 't':return !integer(path,&fd) || fd<0 || fd>INT_MAX || !isatty((int)fd);
    default:break;
    }
    if(!strchr("bcdfgkpsSu",op[1]))return 2;
    if(stat(path,&st)<0)return 1;
    switch(op[1]) {
    case 'b':return !S_ISBLK(st.st_mode);
    case 'c':return !S_ISCHR(st.st_mode);
    case 'd':return !S_ISDIR(st.st_mode);
    case 'f':return !S_ISREG(st.st_mode);
    case 'g':return !(st.st_mode&S_ISGID);
    case 'k':return !(st.st_mode&S_ISVTX);
    case 'p':return !S_ISFIFO(st.st_mode);
    case 's':return !st.st_size;
    case 'S':return !S_ISSOCK(st.st_mode);
    case 'u':return !(st.st_mode&S_ISUID);
    default:return 2;
    }
}

static int condition(int n,char **v)
{
    if(!n)return 1;
    if(n==1)return !*v[0];
    if(n==3) {
        const char *op=v[1];
        if(!strcmp(op,"="))return strcmp(v[0],v[2])!=0;
        if(!strcmp(op,"!="))return !strcmp(v[0],v[2]);
        long a,b;
        if(integer(v[0],&a) && integer(v[2],&b)) {
            if(!strcmp(op,"-eq"))return a!=b;
            if(!strcmp(op,"-ne"))return a==b;
            if(!strcmp(op,"-lt"))return a>=b;
            if(!strcmp(op,"-le"))return a>b;
            if(!strcmp(op,"-gt"))return a<=b;
            if(!strcmp(op,"-ge"))return a<b;
        }
        if(!strcmp(v[0],"(") && !strcmp(v[2],")"))return !*v[1];
    }
    if(!strcmp(v[0],"!") && n<=4) {
        int rc=condition(n-1,v+1);
        return rc==2?2:!rc;
    }
    return n==2?unary(v[0],v[1]):2;
}

int sh_test(int count,char **args)
{
    if(!strcmp(*args,"[")) {
        if(count==1 || strcmp(args[count-1],"]"))return 2;
        count--;
    }
    return condition(count-1,args+1);
}

static int escape(const char **source,int argument)
{
    const char *s=*source;
    if(!*s)return '\\';
    const char *codes="abfnrtv\\";
    const char *found=strchr(codes,*s);
    if(found){*source=s+1;return "\a\b\f\n\r\t\v\\"[found-codes];}
    if(argument && *s=='c')return -1;
    if(*s>='0' && *s<='7' && (!argument || *s=='0')) {
        if(argument)s++;
        unsigned n=0;
        for(int i=0;i<3 && *s>='0' && *s<='7';i++)n=n*8+(*s++-'0');
        *source=s;
        return n&255;
    }
    return '\\';
}

static int putbyte(int byte)
{
    char c=(char)byte;
    return sh_send(1,&c,1);
}

int sh_printf(int count,char **args)
{
    if(count<2)return 2;
    int index=2,rc=0;
    do {
        int before=index;
        const char *p=args[1];
        while(*p) {
            if(*p=='\\') {
                p++;
                if(putbyte(escape(&p,0))<0)return 1;
                continue;
            }
            if(*p!='%') {if(putbyte(*p++)<0)return 1;continue;}
            const char *start=p++;
            if(*p=='%'){p++;if(putbyte('%')<0)return 1;continue;}
            while(*p && strchr("#0- +",*p))p++;
            while(*p>='0' && *p<='9')p++;
            if(*p=='.'){p++;while(*p>='0' && *p<='9')p++;}
            if(!*p || !strchr("scbdiouxX",*p) || p-start>28)return 2;
            char spec[32];
            size_t len=(size_t)(p-start);
            memcpy(spec,start,len);
            char type=*p++;
            const char *arg=index<count?args[index++]:NULL;
            int result=0;
            if(type=='b') {
                const char *s=arg?arg:"";
                while(*s) {
                    int c=(unsigned char)*s++;
                    if(c=='\\')c=escape(&s,1);
                    if(c<0)return rc;
                    if(putbyte(c)<0)return 1;
                }
                continue;
            }
            if(type=='s' || type=='c') {
                spec[len++]=type;spec[len]=0;
                if(type=='s')result=dprintf(1,spec,arg?arg:"");
                else result=dprintf(1,spec,arg?(unsigned char)*arg:0);
            } else {
                spec[len++]='l';spec[len++]=type;spec[len]=0;
                long number=0;
                if(arg) {
                    if(*arg=='\'' || *arg=='"')number=(unsigned char)arg[1];
                    else {
                        char *end;
                        errno=0;
                        number=strtol(arg,&end,0);
                        if(errno || end==arg || *end)rc=1;
                    }
                }
                if(type=='d' || type=='i')result=dprintf(1,spec,number);
                else result=dprintf(1,spec,(unsigned long)number);
            }
            if(result<0)return 1;
        }
        if(index==before)break;
    }while(index<count);
    return rc;
}
