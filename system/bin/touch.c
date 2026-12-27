#include "common.h"
int main(int argc,char **argv)
{
    int a=0,m=0,skip=0,c,failed=0;
    const char *spec="touch [-acm] [-r reference] file ...";
    struct timespec ts[2]={{0,UTIME_NOW},{0,UTIME_NOW}};
    while((c=getopt(argc,argv,"acmr:"))!=-1) {
        if(c=='a')a=1;
        else if(c=='m')m=1;
        else if(c=='c')skip=1;
        else if(c=='r') {
            struct stat info;
            if(stat(optarg,&info)<0)return complain(optarg);
            ts[0]=info.st_atim;ts[1]=info.st_mtim;
        } else return usage(spec);
    }
    if(optind==argc)return usage(spec);
    if(a!=m)ts[a?1:0].tv_nsec=UTIME_OMIT;
    for(int i=optind;i<argc;i++) {
        if(!utimensat(AT_FDCWD,argv[i],ts,0))continue;
        if(errno!=ENOENT){failed=complain(argv[i]);continue;}
        if(skip)continue;
        int fd=open(argv[i],O_WRONLY|O_CREAT,0666);
        if(fd<0){failed=complain(argv[i]);continue;}
        if(futimens(fd,ts)<0)failed=complain(argv[i]);
        if(close(fd)<0)failed=complain(argv[i]);
    }
    return failed;
}
