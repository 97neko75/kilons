#include "copyfile.h"
/* Remove only after a complete cross-filesystem copy. Never follow links. */
static int remove_copied(const char *path,unsigned depth)
{
    struct stat s;
    if(depth>256){errno=ELOOP;return complain(path);}
    if(lstat(path,&s)<0)return complain(path);
    if(!S_ISDIR(s.st_mode))return unlink(path)<0?complain(path):0;
    char **names=NULL;size_t n=0;int failed=0;
    if(directory_names(path,&names,&n)<0)return complain(path);
    for(size_t i=0;i<n;i++){
        char p[PATH_MAX];
        if(child_path(p,path,names[i])<0)failed|=complain(path);
        else failed|=remove_copied(p,depth+1);
    }
    free_names(names,n);
    if(!failed && rmdir(path)<0)failed|=complain(path);
    return failed;
}
int main(int argc,char **argv)
{
    int c,failed=0,verbose=0,no_clobber=0;
    while((c=getopt(argc,argv,"fnv"))!=-1)
        if(c=='n')no_clobber=1;else if(c=='v')verbose=1;else if(c!='f')return usage("mv [-fnv] source ... destination");
    if(argc-optind<2)return usage("mv [-fnv] source ... destination");
    const char *target=argv[argc-1];struct stat s;
    int dir=!stat(target,&s) && S_ISDIR(s.st_mode);
    if(!dir && argc-optind>2){errno=ENOTDIR;return complain(target);}
    for(int i=optind;i<argc-1;i++){
        char p[PATH_MAX];const char *to=destination(target,dir,argv[i],p);
        if(!to){failed|=complain(target);continue;}
        if(no_clobber && !lstat(to,&s))continue;
        if(!rename(argv[i],to)){if(verbose)printf("'%s' -> '%s'\n",argv[i],to);continue;}
        if(errno!=EXDEV){failed|=complain(argv[i]);continue;}
        struct copy_options opt={.recursive=1,.preserve=1,.force=1,.verbose=verbose};
        if(copy_into_self(argv[i],to)){errno=EINVAL;failed|=complain(to);continue;}
        if(!copy_entry(argv[i],to,&opt,NULL,0))failed|=remove_copied(argv[i],0);
        else failed=1;
    }
    return failed|finish_output();
}
