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

/* test's short argument forms take priority over the expression grammar. */
static int binary(const char *a,const char *op,const char *b)
{
    if(!strcmp(op,"=") || !strcmp(op,"=="))return strcmp(a,b)!=0;
    if(!strcmp(op,"!="))return strcmp(a,b)==0;
    if(!strcmp(op,"<"))return strcmp(a,b)>=0;
    if(!strcmp(op,">"))return strcmp(a,b)<=0;
    if(!strcmp(op,"-ef") || !strcmp(op,"-nt") || !strcmp(op,"-ot")) {
        struct stat x,y;
        int first=stat(a,&x)==0,second=stat(b,&y)==0;
        if(!strcmp(op,"-ef"))return !(first && second && x.st_dev==y.st_dev && x.st_ino==y.st_ino);
        if(!strcmp(op,"-nt"))return !(first && (!second || x.st_mtime>y.st_mtime));
        return !(second && (!first || x.st_mtime<y.st_mtime));
    }
    long x,y;
    if(!integer(a,&x) || !integer(b,&y))return 2;
    if(!strcmp(op,"-eq"))return x!=y;
    if(!strcmp(op,"-ne"))return x==y;
    if(!strcmp(op,"-lt"))return x>=y;
    if(!strcmp(op,"-le"))return x>y;
    if(!strcmp(op,"-gt"))return x<=y;
    if(!strcmp(op,"-ge"))return x<y;
    return 2;
}
static int condition(int n,char **v)
{
    if(!n)return 1;
    if(n==1)return !*v[0];
    if(n==2) {
        if(!strcmp(v[0],"!"))return !*v[1]?0:1;
        return unary(v[0],v[1]);
    }
    if(n==3) {
        if(!strcmp(v[0],"(") && !strcmp(v[2],")"))return !*v[1];
        int rc=binary(v[0],v[1],v[2]);
        if(rc!=2)return rc;
        if(!strcmp(v[0],"!")) {
            rc=condition(2,v+1);return rc==2?2:!rc;
        }
    }
    if(n==4 && !strcmp(v[0],"!")) {
        int rc=condition(n-1,v+1);return rc==2?2:!rc;
    }
    int depth=0,outer=0;
    for(int i=0;i<n;i++) {
        if(!strcmp(v[i],"("))depth++;
        else if(!strcmp(v[i],")")) {
            if(!--depth && i<n-1)outer=1;
            if(depth<0)return 2;
        }
    }
    if(depth)return 2;
    if(!outer && !strcmp(v[0],"(") && !strcmp(v[n-1],")"))return condition(n-2,v+1);
    for(int pass=0;pass<2;pass++) {
        depth=0;
        for(int i=n-1;i>0;i--) {
            if(!strcmp(v[i],")"))depth++;
            else if(!strcmp(v[i],"("))depth--;
            else if(!depth && !strcmp(v[i],pass?"-a":"-o")) {
                int a=condition(i,v),b=condition(n-i-1,v+i+1);
                if(a==2 || b==2)return 2;
                return pass?(a || b):(a && b);
            }
        }
    }
    if(!strcmp(v[0],"!")) {
        int rc=condition(n-1,v+1);return rc==2?2:!rc;
    }
    return 2;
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

static int putbyte(int fd,int byte)
{
    char c=(char)byte;
    return sh_send(fd,&c,1);
}

static int shell_quote(int fd,const char *s)
{
    if(!*s)return sh_send(fd,"''",2);
    int ansi=0;
    for(const unsigned char *p=(const unsigned char *)s;*p;p++)
        if(*p<32 || *p==127)ansi=1;
    if(ansi && sh_send(fd,"$'",2)<0)return -1;
    for(const unsigned char *p=(const unsigned char *)s;*p;p++) {
        unsigned c=*p;
        if(ansi) {
            const char *esc=NULL;
            switch(c) {
            case '\n':esc="\\n";break;case '\r':esc="\\r";break;
            case '\t':esc="\\t";break;case '\a':esc="\\a";break;
            case '\b':esc="\\b";break;case '\f':esc="\\f";break;
            case '\v':esc="\\v";break;case 27:esc="\\E";break;
            case '\\':esc="\\\\";break;case '\'':esc="\\'";break;
            }
            if(esc){if(sh_send(fd,esc,2)<0)return -1;}
            else if(c<32 || c==127) {
                char oct[5];snprintf(oct,sizeof oct,"\\%03o",c);
                if(sh_send(fd,oct,4)<0)return -1;
            } else if(putbyte(fd,(int)c)<0)return -1;
        } else {
            int safe=(c>='a' && c<='z') || (c>='A' && c<='Z') ||
                     (c>='0' && c<='9') || (c && strchr("_@%+=:,./-",(int)c));
            if(!safe && c<128 && putbyte(fd,'\\')<0)return -1;
            if(putbyte(fd,(int)c)<0)return -1;
        }
    }
    return ansi?putbyte(fd,'\''):0;
}

int sh_printf_fd(int fd,int count,char **args)
{
    if(count<2)return 2;
    int index=2,rc=0;
    do {
        int before=index;
        const char *p=args[1];
        while(*p) {
            if(*p=='\\') {
                p++;
                if(putbyte(fd,escape(&p,0))<0)return 1;
                continue;
            }
            if(*p!='%') {if(putbyte(fd,*p++)<0)return 1;continue;}
            const char *start=p++;
            if(*p=='%'){p++;if(putbyte(fd,'%')<0)return 1;continue;}
            while(*p && strchr("#0- +",*p))p++;
            while(*p>='0' && *p<='9')p++;
            if(*p=='.'){p++;while(*p>='0' && *p<='9')p++;}
            if(!*p || !strchr("scbqdiouxX",*p) || p-start>28)return 2;
            char spec[32];
            size_t len=(size_t)(p-start);
            memcpy(spec,start,len);
            char type=*p++;
            const char *arg=index<count?args[index++]:NULL;
            int result=0;
            if(type=='q') {
                if(shell_quote(fd,arg?arg:"")<0)return 1;
                continue;
            }
            if(type=='b') {
                const char *s=arg?arg:"";
                while(*s) {
                    int c=(unsigned char)*s++;
                    if(c=='\\')c=escape(&s,1);
                    if(c<0)return rc;
                    if(putbyte(fd,c)<0)return 1;
                }
                continue;
            }
            if(type=='s' || type=='c') {
                spec[len++]=type;spec[len]=0;
                if(type=='s')result=dprintf(fd,spec,arg?arg:"");
                else result=dprintf(fd,spec,arg?(unsigned char)*arg:0);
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
                if(type=='d' || type=='i')result=dprintf(fd,spec,number);
                else result=dprintf(fd,spec,(unsigned long)number);
            }
            if(result<0)return 1;
        }
        if(index==before)break;
    }while(index<count);
    return rc;
}

int sh_printf(int count,char **args)
{
    return sh_printf_fd(1,count,args);
}
int sh_echo(int count,char **args)
{
    int i=1,newline=1,escapes=0;
    for(;i<count && args[i][0]=='-' && args[i][1];i++) {
        const char *p=args[i]+1;
        while(*p && strchr("neE",*p))p++;
        if(*p)break;
        for(p=args[i]+1;*p;p++) {
            if(*p=='n')newline=0;
            else escapes=*p=='e';
        }
    }
    for(int j=i;j<count;j++) {
        if(j>i && sh_send(1," ",1)<0)return 1;
        const char *p=args[j];
        while(*p) {
            int c=(unsigned char)*p++;
            if(c=='\\' && escapes) {
                c=escape(&p,1);
                if(c<0)return 0;
            }
            if(putbyte(1,c)<0)return 1;
        }
    }
    return newline && sh_send(1,"\n",1)<0;
}
