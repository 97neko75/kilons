#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/auxv.h>
#include <unistd.h>
extern int runtime_value(void);
extern int runtime_tls(int);
extern void runtime_on_finish(void (*)(int));
static int constructed, event_fd=-1;
static void event(int c) {
    char byte=(char)c;
    if(event_fd>=0)(void)write(event_fd,&byte,1);
}
__attribute__((constructor)) static void init(void) { constructed=7; }
__attribute__((destructor)) static void fini(void) { event('M'); }
static void at_exit(void) { event('A'); }
static void *worker(void *unused) {
    (void)unused;
    if(runtime_tls(32)!=19 || runtime_value()!=73)return (void *)1;
    return NULL;
}
int main(void) {
    if(!getauxval(AT_BASE) || !getauxval(AT_ENTRY) || constructed!=7 ||
       runtime_value()!=60 || runtime_tls(23)!=19)return 1;
    pthread_t t;void *result;
    if(pthread_create(&t,NULL,worker,NULL) || pthread_join(t,&result) || result ||
       runtime_value()!=64)return 2;
    void *self=dlopen(NULL,RTLD_NOW);
    if(!self || !dlsym(self,"runtime_value") || dlclose(self))return 3;
    if(dlopen("/lib/no-such-library.so",RTLD_NOW) || !dlerror())return 4;
    event_fd=open("/tmp/dynruntime-events",O_WRONLY|O_CREAT|O_TRUNC,0600);
    if(event_fd<0 || atexit(at_exit))return 5;
    runtime_on_finish(event);
    return 0;
}
