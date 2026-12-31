#include "copyfile.h"
int main(int argc,char **argv)
{
    struct copy_options opt={.follow=-1};int c,failed=0;
    const char *spec="cp [-aRrLPfpv] source ... destination";
    while((c=getopt(argc,argv,"aRrLPfpv"))!=-1)switch(c){
        case 'a':opt.recursive=opt.preserve=1;opt.follow=0;break;
        case 'R':case 'r':opt.recursive=1;break;
        case 'L':opt.follow=1;break;
        case 'P':opt.follow=0;break;
        case 'f':opt.force=1;break;
        case 'p':opt.preserve=1;break;
        case 'v':opt.verbose=1;break;
        default:return usage(spec);
    }
    if(argc-optind<2)return usage(spec);
    const char *target=argv[argc-1];struct stat st;
    int dir=!stat(target,&st) && S_ISDIR(st.st_mode);
    if(!dir && argc-optind>2){errno=ENOTDIR;return complain(target);}
    for(int i=optind;i<argc-1;i++){
        char path[PATH_MAX];const char *to=destination(target,dir,argv[i],path);
        if(!to){failed|=complain(target);continue;}
        if(opt.recursive && copy_into_self(argv[i],to)){
            dprintf(2,"cp: cannot copy %s into itself\n",argv[i]);failed=1;continue;
        }
        failed|=copy_entry(argv[i],to,&opt,NULL,0);
    }
    return failed|finish_output();
}
