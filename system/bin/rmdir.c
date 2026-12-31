#include "common.h"
static int remove_empty(const char *path,int parents,int ignore)
{
    char buf[PATH_MAX];size_t n=strlen(path);
    if(!n || n>=sizeof buf){errno=ENAMETOOLONG;return complain(path);}
    memcpy(buf,path,n+1);
    while(n>1 && buf[n-1]=='/')buf[--n]=0;
    for(;;){
        if(rmdir(buf)<0){
            if(ignore && (errno==ENOTEMPTY || errno==EEXIST))return 0;
            return complain(buf);
        }
        if(!parents)break;
        char *p=strrchr(buf,'/');if(!p || p==buf)break;
        *p=0;n=(size_t)(p-buf);while(n>1 && buf[n-1]=='/')buf[--n]=0;
        if(!n || !strcmp(buf,".") || !strcmp(buf,".."))break;
    }
    return 0;
}
int main(int argc,char **argv)
{
    int c,parents=0,ignore=0,failed=0;
    while((c=getopt(argc,argv,"p"))!=-1)if(c=='p')parents=1;else return usage("rmdir [-p] directory ...");
    if(optind==argc)return usage("rmdir [-p] directory ...");
    for(;optind<argc;optind++)failed|=remove_empty(argv[optind],parents,ignore);
    return failed;
}
