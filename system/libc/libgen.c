#include <libgen.h>
#include <string.h>

/* POSIX libgen pathname components. The input may be modified in place. */
char *basename(char *path)
{
    static char dot[]=".";
    static char slash[]="/";
    if(!path || !*path)return dot;
    size_t n=strlen(path);
    while(n>1 && path[n-1]=='/')path[--n]=0;
    if(n==1 && path[0]=='/')return slash;
    char *last=strrchr(path,'/');
    return last?last+1:path;
}
char *dirname(char *path)
{
    static char dot[]=".";
    static char slash[]="/";
    if(!path || !*path)return dot;
    size_t n=strlen(path);
    while(n && path[n-1]=='/')n--;
    if(!n)return slash;
    while(n && path[n-1]!='/')n--;
    if(!n)return dot;
    while(n && path[n-1]=='/')n--;
    if(!n)return slash;
    path[n]=0;
    return path;
}
