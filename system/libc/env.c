#include "unistd.h"
#include "env.h"
#include "include/stdlib.h"
#include "include/string.h"
#include <stdint.h>

/* Initial entries live on the exec stack, putenv strings belong to the
 * caller, and only setenv strings may be freed by this implementation. */
struct string_entry {struct string_entry *next; char text[];};
static struct string_entry *allocated;
static char *empty[1];
static char **table;
static size_t capacity;
char **environ=empty;

static size_t key_size(const char *key)
{
    if(!key || strchr(key,'='))return 0;
    return strlen(key);
}

static int matches(const char *entry,const char *key,size_t n)
{
    return !strncmp(entry,key,n) && entry[n]=='=';
}

char *getenv(const char *key)
{
    size_t n=key_size(key);
    if(n && environ)for(size_t i=0;environ[i];i++)
        if(matches(environ[i],key,n))return environ[i]+n+1;
    return NULL;
}

static void release_entry(char *old)
{
    if(!old)return;
    struct string_entry **link=&allocated;
    while(*link) {
        struct string_entry *entry=*link;
        if(entry->text==old) {
            for(size_t i=0;environ && environ[i];i++)if(environ[i]==old)return;
            *link=entry->next;
            free(entry);
            return;
        }
        link=&entry->next;
    }
}

static int reserve(size_t n)
{
    if(n>(SIZE_MAX/sizeof(char *)-2)/2){errno=ENOMEM;return -1;}
    if(environ==table && n+2<=capacity)return 0;
    size_t slots=n<7?16:(n+2)*2;
    char **next=malloc(slots*sizeof *next);
    if(!next)return -1;
    if(n)memcpy(next,environ,n*sizeof *next);
    next[n]=NULL;
    free(table);
    table=environ=next;
    capacity=slots;
    return 0;
}

static int install(const char *key,size_t n,const char *value,int overwrite,char *borrowed)
{
    size_t count=0,index=SIZE_MAX;
    while(environ && environ[count]) {
        if(index==SIZE_MAX && matches(environ[count],key,n))index=count;
        count++;
    }
    if(index!=SIZE_MAX && !overwrite)return 0;
    if(index==SIZE_MAX)index=count;
    struct string_entry *entry=NULL;
    if(!borrowed) {
        size_t len=strlen(value);
        if(len>SIZE_MAX-n-sizeof *entry-2){errno=ENOMEM;return -1;}
        entry=malloc(sizeof *entry+n+len+2);
        if(!entry)return -1;
        memcpy(entry->text,key,n);
        entry->text[n]='=';
        memcpy(entry->text+n+1,value,len+1);
    }
    if(reserve(count)<0){free(entry);return -1;}
    char *old=table[index];
    if(entry){entry->next=allocated;allocated=entry;}
    table[index]=entry?entry->text:borrowed;
    table[count+(index==count)]=NULL;
    release_entry(old);
    return 0;
}

int setenv(const char *key,const char *value,int overwrite)
{
    size_t n=key_size(key);
    if(!n || !value){errno=EINVAL;return -1;}
    return install(key,n,value,overwrite,NULL);
}

int putenv(char *text)
{
    char *equal=text?strchr(text,'='):NULL;
    if(!equal || equal==text){errno=EINVAL;return -1;}
    return install(text,(size_t)(equal-text),NULL,1,text);
}

int unsetenv(const char *key)
{
    size_t n=key_size(key),count=0;
    if(!n){errno=EINVAL;return -1;}
    while(environ && environ[count])count++;
    if(!count)return 0;
    if(reserve(count)<0)return -1;
    for(size_t i=0;i<count;) {
        if(!matches(table[i],key,n)){i++;continue;}
        char *old=table[i];
        memmove(table+i,table+i+1,(count-i)*sizeof *table);
        count--;
        release_entry(old);
    }
    return 0;
}
