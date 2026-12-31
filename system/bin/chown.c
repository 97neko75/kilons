#include "fileops.h"
#include <pwd.h>
#include <grp.h>
static int id_value(const char *s,int group,unsigned *out)
{
    unsigned long n;if(!number(s,10,&n) && n<UINT32_MAX){*out=(unsigned)n;return 0;}
    if(group){struct group *g=getgrnam(s);if(g){*out=g->gr_gid;return 0;}}
    else {struct passwd *p=getpwnam(s);if(p){*out=p->pw_uid;return 0;}}
    return -1;
}
static int change(const char *path,unsigned uid,unsigned gid,int recursive,int follow,unsigned depth)
{
    if(depth>256){errno=ELOOP;return complain(path);}
    struct stat st;if(lstat(path,&st)<0)return complain(path);
    int failed=0;
    if(recursive && S_ISDIR(st.st_mode)){
        char **names;size_t n;
        if(directory_names(path,&names,&n)<0)failed|=complain(path);
        else {
            for(size_t i=0;i<n;i++){
                char p[PATH_MAX];if(child_path(p,path,names[i])<0)failed|=complain(path);
                else failed|=change(p,uid,gid,1,0,depth+1);
            }
            free_names(names,n);
        }
    }
    if((follow?chown(path,uid,gid):lchown(path,uid,gid))<0)failed|=complain(path);
    return failed;
}
int main(int argc,char **argv)
{
    int recursive=0,follow=1,c;const char *spec="chown [-Rh] owner[:group] file ...";
    while((c=getopt(argc,argv,"Rh"))!=-1)
        if(c=='R')recursive=1;else if(c=='h')follow=0;else return usage(spec);
    if(argc-optind<2)return usage(spec);
    char *owner=argv[optind++],*group=strchr(owner,':');if(group)*group++=0;
    unsigned uid=UINT32_MAX,gid=UINT32_MAX;
    if(*owner && id_value(owner,0,&uid)<0){dprintf(2,"chown: unknown owner %s\n",owner);return 1;}
    if(group && *group && id_value(group,1,&gid)<0){dprintf(2,"chown: unknown group %s\n",group);return 1;}
    if(!*owner && (!group || !*group))return usage(spec);
    int failed=0;for(;optind<argc;optind++)failed|=change(argv[optind],uid,gid,recursive,follow,0);
    return failed;
}
