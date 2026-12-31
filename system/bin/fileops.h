#ifndef KILONS_FILEOPS_H
#define KILONS_FILEOPS_H
#include "common.h"
#include <dirent.h>

static int child_path(char out[PATH_MAX],const char *dir,const char *name)
{
    int n=snprintf(out,PATH_MAX,"%s%s%s",dir,*dir && dir[strlen(dir)-1]=='/'?"":"/",name);
    if(n<0 || n>=PATH_MAX){errno=ENAMETOOLONG;return -1;
        }
    return 0;
}
/* Snapshot names before mutating a directory. */
static int directory_names(const char *path,char ***out,size_t *count)
{
    DIR *d=opendir(path);if(!d)return -1;
    char **names=NULL;size_t n=0,cap=0;int error=0;
    for(;;){
        errno=0;struct dirent *e=readdir(d);
        if(!e){error=errno;break;
        }
        if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
        if(n==cap){
            if(cap>SIZE_MAX/(2*sizeof *names)){error=ENOMEM;break;
        }
            size_t next=cap?cap*2:16;
            char **p=realloc(names,next*sizeof *names);
            if(!p){error=ENOMEM;break;
        }names=p;cap=next;
        }
        names[n]=malloc(strlen(e->d_name)+1);
        if(!names[n]){error=ENOMEM;break;
        }
        strcpy(names[n++],e->d_name);
    }
    if(closedir(d)<0 && !error)error=errno;
    if(error){for(size_t i=0;i<n;i++)free(names[i]);free(names);errno=error;return -1;
        }
    *out=names;*count=n;return 0;
}
static void free_names(char **names,size_t n)
{for(size_t i=0;i<n;i++)free(names[i]);free(names);}
#endif
