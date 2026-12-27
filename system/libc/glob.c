#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <glob.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct search {
    glob_t *out;
    int flags;
    int (*error)(const char *,int);
};

static int save_path(glob_t *out,const char *path,int slash)
{
    if(out->gl_offs>SIZE_MAX/sizeof(char *)-2 ||
       out->gl_pathc>SIZE_MAX/sizeof(char *)-out->gl_offs-2)return GLOB_NOSPACE;
    size_t n=out->gl_offs+out->gl_pathc;
    char **vector=realloc(out->gl_pathv,(n+2)*sizeof *vector);
    if(!vector)return GLOB_NOSPACE;
    out->gl_pathv=vector;
    if(!out->gl_pathc)memset(vector,0,out->gl_offs*sizeof *vector);
    size_t len=strlen(path);
    vector[n]=malloc(len+slash+1);
    if(!vector[n])return GLOB_NOSPACE;
    memcpy(vector[n],path,len);
    if(slash)vector[n][len++]='/';
    vector[n][len]=0;
    vector[n+1]=NULL;
    out->gl_pathc++;
    return 0;
}

static int failure(struct search *search,const char *path,int code)
{
    if((search->error && search->error(path,code)) || (search->flags&GLOB_ERR))
        return GLOB_ABORTED;
    return 0;
}

static int walk(struct search *search,const char *prefix,const char *pattern,unsigned depth);

static int candidate(struct search *search,const char *prefix,const char *name,
                     const char *suffix,unsigned depth)
{
    size_t left=strlen(prefix),right=strlen(name);
    char *path=malloc(left+right+2);
    if(!path)return GLOB_NOSPACE;
    memcpy(path,prefix,left);
    memcpy(path+left,name,right+1);
    int result=0;
    struct stat st;
    if(!suffix) {
        if(!lstat(path,&st)) {
            int mark=(search->flags&GLOB_MARK) && !stat(path,&st) && S_ISDIR(st.st_mode);
            result=save_path(search->out,path,mark);
        }
    } else if(!stat(path,&st) && S_ISDIR(st.st_mode)) {
        path[left+right]='/';
        path[left+right+1]=0;
        result=walk(search,path,suffix,depth+1);
    }
    free(path);
    return result;
}

static int walk(struct search *search,const char *prefix,const char *pattern,unsigned depth)
{
    if(depth>128)return GLOB_NOSPACE;
    while(*pattern=='/')pattern++;
    if(!*pattern)return *prefix?save_path(search->out,prefix,0):0;
    const char *suffix=strchr(pattern,'/');
    char *part=strndup(pattern,suffix?(size_t)(suffix-pattern):strlen(pattern));
    if(!part)return GLOB_NOSPACE;
    if(suffix)suffix++;
    int result=0,escape=!(search->flags&GLOB_NOESCAPE),magic=0;
    for(char *p=part;*p;p++) {
        if(escape && *p=='\\' && p[1])p++;
        else if(strchr("*?[",*p)){magic=1;break;}
    }
    if(!magic) {
        char *dest=part;
        for(const char *p=part;*p;p++) {
            if(escape && *p=='\\' && p[1])p++;
            *dest++=*p;
        }
        *dest=0;
        result=candidate(search,prefix,part,suffix,depth);
    } else {
        const char *directory=*prefix?prefix:".";
        DIR *dir=opendir(directory);
        if(!dir)result=failure(search,directory,errno);
        else {
            while(!result) {
                errno=0;
                struct dirent *entry=readdir(dir);
                if(!entry) {
                    if(errno)result=failure(search,directory,errno);
                    break;
                }
                if(!fnmatch(part,entry->d_name,FNM_PERIOD|(escape?0:FNM_NOESCAPE)))
                    result=candidate(search,prefix,entry->d_name,suffix,depth);
            }
            closedir(dir);
        }
    }
    free(part);
    return result;
}

static int order(const void *a,const void *b)
{
    return strcoll(*(char *const *)a,*(char *const *)b);
}

int glob(const char *restrict pattern,int flags,int (*error)(const char *,int),glob_t *restrict out)
{
    if(!(flags&GLOB_APPEND)) {
        out->gl_pathc=0;
        out->gl_pathv=NULL;
        if(!(flags&GLOB_DOOFFS))out->gl_offs=0;
    }
    size_t first=out->gl_pathc;
    struct search search={out,flags,error};
    int result=walk(&search,*pattern=='/'?"/":"",pattern,0);
    if(result)return result;
    if(first==out->gl_pathc)
        return (flags&GLOB_NOCHECK)?save_path(out,pattern,0):GLOB_NOMATCH;
    if(!(flags&GLOB_NOSORT))
        qsort(out->gl_pathv+out->gl_offs+first,out->gl_pathc-first,sizeof(char *),order);
    return 0;
}

void globfree(glob_t *out)
{
    for(size_t i=0;i<out->gl_pathc;i++)free(out->gl_pathv[out->gl_offs+i]);
    free(out->gl_pathv);
    out->gl_pathv=NULL;
    out->gl_pathc=0;
}
