/* Guest checks for the musl runtime and kilons ABI adaptation. */
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/statvfs.h>
#include <unistd.h>

static _Thread_local int initialized=42;
static _Thread_local int zeroed;
static void *thread_test(void *arg)
{
    (void)arg;
    if(initialized!=42 || zeroed!=0)return (void *)(uintptr_t)1;
    initialized=7;zeroed=8;
    return NULL;
}
#define CHECK(x) do { if(!(x)) { printf("muslcheck: FAIL line %d errno %d\n",__LINE__,errno);return 1; } } while(0)
int main(void)
{
    CHECK(initialized==42 && zeroed==0);
    initialized=99;zeroed=77;
    pthread_t thread;
    void *result=(void *)1;
    CHECK(!pthread_create(&thread,NULL,thread_test,NULL));
    CHECK(!pthread_join(thread,&result) && !result);
    CHECK(initialized==99 && zeroed==77);
    char *text=NULL;size_t length=0;
    FILE *stream=open_memstream(&text,&length);
    CHECK(stream && fprintf(stream,"%s %d","musl",25)>0 && !fclose(stream));
    CHECK(length==7 && !strcmp(text,"musl 25"));free(text);
    struct statvfs fs;
    CHECK(!statvfs("/",&fs) && fs.f_bsize>0);
    void *p=aligned_alloc(64,128);
    CHECK(p && !((uintptr_t)p&63));memset(p,0x5a,128);free(p);
    puts("muslcheck: PASS");
    return 0;
}
