#include "common.h"
int main(int argc,char **argv)
{
    int c,failed=0;
    const char *spec="mv [-f] source ... destination";
    while((c=getopt(argc,argv,"f"))!=-1)if(c!='f')return usage(spec);
    if(argc-optind<2)return usage(spec);
    const char *target=argv[argc-1];
    struct stat st;
    int dir=!stat(target,&st) && S_ISDIR(st.st_mode);
    if(!dir && argc-optind>2){errno=ENOTDIR;return complain(target);}
    for(int i=optind;i<argc-1;i++) {
        char path[PATH_MAX];
        const char *to=destination(target,dir,argv[i],path);
        if(!to || rename(argv[i],to)<0)failed=complain(argv[i]);
    }
    return failed;
}
