#ifndef KILONS_COPYFILE_H
#define KILONS_COPYFILE_H
#include "fileops.h"
#include <time.h>

struct copy_options {int recursive,follow,preserve,force,verbose;};
struct copy_ancestor {unsigned long dev,ino;const struct copy_ancestor *parent;};
static int copy_times(const char *dest,const struct stat *s)
{
    struct timespec ts[2]={s->st_atim,s->st_mtim};
    return utimensat(AT_FDCWD,dest,ts,AT_SYMLINK_NOFOLLOW);
}
static int copy_entry(const char *src,const char *dst,const struct copy_options *opt,
                      const struct copy_ancestor *parents,unsigned depth)
{
    if(depth>256){errno=ELOOP;return complain(src);
        }
    struct stat s,d;
    int follow=opt->follow>0 || (opt->follow<0 && !opt->recursive && depth==0);
    if((follow?stat(src,&s):lstat(src,&s))<0)return complain(src);
    int exists=lstat(dst,&d)==0;
    if(!exists && errno!=ENOENT)return complain(dst);
    if(exists && s.st_dev==d.st_dev && s.st_ino==d.st_ino){
        dprintf(2,"cp: %s and %s are the same file\n",src,dst);return 1;
    }
    if(opt->verbose)printf("'%s' -> '%s'\n",src,dst);
    if(S_ISLNK(s.st_mode)){
        char link[PATH_MAX];ssize_t n=readlink(src,link,sizeof link-1);
        if(n<0)return complain(src);
        if((size_t)n>=sizeof link-1){errno=ENAMETOOLONG;return complain(src);
        }
        link[n]=0;
        if(exists && unlink(dst)<0)return complain(dst);
        if(symlink(link,dst)<0)return complain(dst);
        if(opt->preserve){
            struct stat created;
            if(lstat(dst,&created)<0)return complain(dst);
            if((created.st_uid!=s.st_uid || created.st_gid!=s.st_gid) &&
               lchown(dst,s.st_uid,s.st_gid)<0)return complain(dst);
            if(copy_times(dst,&s)<0)return complain(dst);
        }
        return 0;
    }
    if(S_ISDIR(s.st_mode)){
        if(!opt->recursive){errno=EISDIR;return complain(src);
        }
        for(const struct copy_ancestor *p=parents;p;p=p->parent)
            if(p->dev==s.st_dev && p->ino==s.st_ino){errno=ELOOP;return complain(src);
        }
        if(exists && !S_ISDIR(d.st_mode)){errno=ENOTDIR;return complain(dst);
        }
        if(!exists && mkdir(dst,(s.st_mode&0777)|0700)<0)return complain(dst);
        struct copy_ancestor here={s.st_dev,s.st_ino,parents};
        char **names=NULL;size_t n=0;int failed=0;
        if(directory_names(src,&names,&n)<0)return complain(src);
        for(size_t i=0;i<n;i++){
            char a[PATH_MAX],b[PATH_MAX];
            if(child_path(a,src,names[i])<0 || child_path(b,dst,names[i])<0)failed|=complain(src);
            else failed|=copy_entry(a,b,opt,&here,depth+1);
        }
        free_names(names,n);
        if(!exists || opt->preserve){
            if(opt->preserve){
                struct stat created;
                if(stat(dst,&created)<0)failed|=complain(dst);
                else if((created.st_uid!=s.st_uid || created.st_gid!=s.st_gid) &&
                        chown(dst,s.st_uid,s.st_gid)<0)failed|=complain(dst);
            }
            if(chmod(dst,s.st_mode&07777)<0)failed|=complain(dst);
            if(opt->preserve && copy_times(dst,&s)<0)failed|=complain(dst);
        }
        return failed;
    }
    if(!S_ISREG(s.st_mode)){dprintf(2,"cp: %s: unsupported file type\n",src);return 1;
        }
    int in=open(src,O_RDONLY);if(in<0)return complain(src);
    /* Compare open files before truncation, including destination symlinks. */
    int out=open(dst,O_WRONLY|O_CREAT,s.st_mode&0777);
    if(out<0 && opt->force && (errno==EACCES || errno==ELOOP)){
        if(exists && S_ISLNK(d.st_mode)){close(in);return complain(dst);
        }
        if(!unlink(dst))out=open(dst,O_WRONLY|O_CREAT|O_EXCL,s.st_mode&0777);
    }
    if(out<0){int e=errno;close(in);errno=e;return complain(dst);
        }
    int failed=0;
    if(fstat(out,&d)<0)failed=complain(dst);
    else if(s.st_dev==d.st_dev && s.st_ino==d.st_ino){
        dprintf(2,"cp: %s and %s are the same file\n",src,dst);failed=1;
    } else if(!S_ISREG(d.st_mode) || ftruncate(out,0)<0)failed=complain(dst);
    char buf[8192];
    while(!failed){
        ssize_t n=read(in,buf,sizeof buf);
        if(n<0 && errno==EINTR)continue;
        if(n<=0){if(n<0)failed=complain(src);break;
        }
        if(send_bytes(out,buf,(size_t)n)<0)failed=complain(dst);
    }
    if(!failed && opt->preserve){
        if(fstat(out,&d)<0)failed=complain(dst);
        else if((d.st_uid!=s.st_uid || d.st_gid!=s.st_gid) && fchown(out,s.st_uid,s.st_gid)<0)
            failed=complain(dst);
        if(!failed && fchmod(out,s.st_mode&07777)<0)failed=complain(dst);
    }
    if(close(in)<0)failed=complain(src);
    if(close(out)<0)failed=complain(dst);
    if(!failed && opt->preserve && copy_times(dst,&s)<0)failed=complain(dst);
    return failed;
}
/* Resolve existing ancestors before traversal, including symlinked parents. */
static int copy_into_self(const char *src,const char *dst)
{
    char a[PATH_MAX],b[PATH_MAX],parent[PATH_MAX];
    if(!realpath(src,a))return 0;
    if(realpath(dst,b)){}
    else {
        size_t n=strlen(dst);if(n>=sizeof parent)return 1;
        strcpy(parent,dst);
        while(n>1 && parent[n-1]=='/')parent[--n]=0;
        char *slash=strrchr(parent,'/');
        if(!slash)strcpy(parent,".");
        else if(slash==parent)slash[1]=0;
        else *slash=0;
        if(!realpath(parent,b))return 0;
    }
    size_t n=strlen(a);
    return !strncmp(a,b,n) && (b[n]==0 || b[n]=='/' || (n==1 && a[0]=='/'));
}
#endif
