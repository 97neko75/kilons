#include "common.h"
int main(int argc,char **argv)
{
    int sym=0,force=0,c,failed=0;
    const char *spec="ln [-fs] source ... destination";
    while((c=getopt(argc,argv,"fs"))!=-1) {
        if(c=='f')force=1;
        else if(c=='s')sym=1;
        else return usage(spec);
    }
    if(argc-optind<2)return usage(spec);
    const char *target=argv[argc-1];
    struct stat st;
    int dir=!stat(target,&st) && S_ISDIR(st.st_mode);
    if(!dir && argc-optind>2){errno=ENOTDIR;return complain(target);}
    for(int i=optind;i<argc-1;i++) {
        char path[PATH_MAX];
        const char *src=argv[i],*to=destination(target,dir,argv[i],path);
        if(!to){failed=complain(target);continue;}
        if(!(sym?symlink(src,to):link(src,to)))continue;
        if(errno!=EEXIST || !force){failed=complain(to);continue;}
        struct stat from,old;
        if(lstat(to,&old)<0){failed=complain(to);continue;}
        if(!lstat(src,&from)) {
            if(from.st_dev==old.st_dev && from.st_ino==old.st_ino) {
                dprintf(2,"ln: %s and %s name the same file\n",src,to);
                failed=1;continue;
            }
        } else if(!sym){failed=complain(src);continue;}
        if(unlink(to)<0 || (sym?symlink(src,to):link(src,to))<0)failed=complain(to);
    }
    return failed;
}
