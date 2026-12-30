#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

int alphasort(const struct dirent **a,const struct dirent **b)
{
    /* C and C.UTF-8 use bytewise collation in the current locale. */
    return strcmp((*a)->d_name,(*b)->d_name);
}
int scandir(const char *restrict path,struct dirent ***restrict result,
            int (*filter)(const struct dirent *),
            int (*compare)(const struct dirent **,const struct dirent **))
{
    if(!result){errno=EINVAL;return -1;}
    *result=NULL;
    DIR *dir=opendir(path);
    if(!dir)return -1;
    struct dirent **list=NULL;size_t n=0,capacity=0;
    int error=0;
    for(;;) {
        errno=0;
        struct dirent *entry=readdir(dir);
        if(!entry){error=errno;break;}
        if(filter && !filter(entry))continue;
        if(n==capacity) {
            if(capacity>=(size_t)0x7fffffff/2){error=EOVERFLOW;break;}
            size_t next=capacity?capacity*2:16;
            void *p=reallocarray(list,next,sizeof *list);
            if(!p){error=errno?errno:ENOMEM;break;}
            list=p;capacity=next;
        }
        list[n]=malloc(sizeof **list);
        if(!list[n]){error=errno?errno:ENOMEM;break;}
        *list[n++]=*entry;
    }
    if(closedir(dir)<0 && !error)error=errno;
    if(error) {
        for(size_t i=0;i<n;i++)free(list[i]);
        free(list);errno=error;return -1;
    }
    if(compare && n>1) {
        /* qsort's callback has a different C function type. */
        struct dirent *tmp;
        for(size_t i=1;i<n;i++) {
            tmp=list[i];size_t j=i;
            while(j) {
                const struct dirent *key=tmp,*previous=list[j-1];
                if(compare(&key,&previous)>=0)break;
                list[j]=list[j-1];j--;
            }
            list[j]=tmp;
        }
    }
    *result=list;return (int)n;
}
