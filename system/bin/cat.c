#include "common.h"
static int show_all,ends,tabs,numbered,nonblank,squeeze;
static int emit(unsigned char c)
{
    if(c=='\n')return ends?send_bytes(1,"$\n",2):send_bytes(1,&c,1);
    if(c=='\t')return tabs?send_bytes(1,"^I",2):send_bytes(1,&c,1);
    if(show_all && (c<32 || c==127 || c>=128)){
        if(c>=128){if(send_bytes(1,"M-",2)<0)return -1;c-=128;}
        if(c<32 || c==127){unsigned char v[2]={'^',(unsigned char)(c==127?'?':c+64)};
            return send_bytes(1,v,2);}
    }
    return send_bytes(1,&c,1);
}
static int copy(int fd)
{
    unsigned char buf[4096];static unsigned long line=1;static int start=1,blanks;
    for(;;){
        ssize_t n=read(fd,buf,sizeof buf);
        if(n<0 && (errno==EINTR || errno==EAGAIN)){if(errno==EAGAIN){extern int sched_yield(void);sched_yield();}continue;}
        if(n<=0)return n<0?-1:0;
        if(!numbered && !squeeze && !show_all && !ends && !tabs)
            {if(send_bytes(1,buf,(size_t)n)<0)return -1;continue;}
        for(ssize_t i=0;i<n;i++){
            unsigned char c=buf[i];
            if(start){
                if(c=='\n' && squeeze && blanks){continue;}
                if(numbered && (!nonblank || c!='\n')){
                    char prefix[40];int len=snprintf(prefix,sizeof prefix,"%6lu\t",line++);
                    if(len<0 || (size_t)len>=sizeof prefix || send_bytes(1,prefix,(size_t)len)<0)return -1;
                }
                blanks=c=='\n';start=0;
            }
            if(emit(c)<0)return -1;
            if(c=='\n')start=1;
        }
    }
}
int main(int argc,char **argv)
{
    int c,failed=0;
    while((c=getopt(argc,argv,"AbeEnstTv"))!=-1)switch(c){
    case 'A':show_all=ends=tabs=1;break;
    case 'b':numbered=nonblank=1;break;
    case 'e':show_all=ends=1;break;
    case 'E':ends=1;break;
    case 'n':numbered=1;break;
    case 's':squeeze=1;break;
    case 't':show_all=tabs=1;break;
    case 'T':tabs=1;break;
    case 'v':show_all=1;break;
    default:return usage("cat [-AbenstTv] [file ...]");
    }
    if(optind==argc)return copy(0)<0?complain("cat"):0;
    for(int i=optind;i<argc;i++){
        int standard=!strcmp(argv[i],"-"),fd=standard?0:open(argv[i],O_RDONLY);
        if(fd<0){failed|=complain(argv[i]);continue;}
        if(copy(fd)<0)failed|=complain(argv[i]);
        if(!standard && close(fd)<0)failed|=complain(argv[i]);
    }
    return failed;
}
