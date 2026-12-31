#include "common.h"
#include <dirent.h>
static int force,recursive,dir_only;
static int remove_path(const char *path,unsigned depth)
{
    if(depth>256){errno=ELOOP;return complain(path);}
    struct stat st;
    if(lstat(path,&st)<0)return force && errno==ENOENT?0:complain(path);
    if(!S_ISDIR(st.st_mode))return unlink(path)<0?complain(path):0;
    const char *base=path+strlen(path);
    while(base>path && base[-1]=='/')base--;
    const char *start=base;while(start>path && start[-1]!='/')start--;
    if((base-start==1 && *start=='.') || (base-start==2 && !memcmp(start,"..",2)) || base==path) {
        dprintf(2,"rm: refusing to remove %s\n",path);return 1;
    }
    if(!recursive && !dir_only){errno=EISDIR;return complain(path);}
    int failed=0;
    if(recursive) {
        DIR *d=opendir(path);if(!d)return complain(path);
        /* Collect names first, since deleting entries can invalidate readdir offsets. */
        char **names=NULL;size_t n=0,cap=0;
        for(;;) {
            errno=0;struct dirent *e=readdir(d);
            if(!e){if(errno)failed=complain(path);break;}
            if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
            if(n==cap) {
                if(cap>SIZE_MAX/(2*sizeof *names)){errno=ENOMEM;failed=complain("rm");break;}
                size_t next=cap?cap*2:16;char **p=realloc(names,next*sizeof *p);
                if(!p){failed=complain("rm");break;}names=p;cap=next;
            }
            names[n]=malloc(strlen(e->d_name)+1);
            if(!names[n]){failed=complain("rm");break;}
            strcpy(names[n++],e->d_name);
        }
        if(closedir(d)<0)failed=complain(path);
        for(size_t i=0;i<n;i++) {
            char child[PATH_MAX];int k=snprintf(child,sizeof child,"%s/%s",path,names[i]);
            if(k<0 || (size_t)k>=sizeof child){errno=ENAMETOOLONG;failed=complain(path);}
            else failed|=remove_path(child,depth+1);
            free(names[i]);
        }
        free(names);
    }
    if(rmdir(path)<0 && !(force && errno==ENOENT))failed=complain(path);
    return failed;
}
int main(int argc,char **argv)
{
    int c,failed=0;
    while((c=getopt(argc,argv,"fRrd"))!=-1) {
        if(c=='f')force=1;else if(c=='r' || c=='R')recursive=1;
        else if(c=='d')dir_only=1;else return usage("rm [-fRrd] path ...");
    }
    if(optind==argc)return force?0:usage("rm [-fRrd] path ...");
    for(int i=optind;i<argc;i++)failed|=remove_path(argv[i],0);
    return failed;
}
