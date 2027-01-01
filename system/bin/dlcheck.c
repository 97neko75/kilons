/* Exercise the target dynamic loader using independently linked ELF DSOs. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
static int (*tls_get)(void);
static void (*tls_set)(int);
static int image_count(struct dl_phdr_info *info,size_t size,void *data) {
    if(size<sizeof *info || !info->dlpi_phdr || !info->dlpi_phnum)return 1;
    ++*(unsigned *)data;
    return 0;
}
static void *tls_worker(void *unused) {
    (void)unused;
    if(tls_get()!=17)return (void *)1;
    tls_set(31);
    return (void *)(long)(tls_get()!=31);
}
int main(void) {
    int rc=1;
    void *self=dlopen(NULL,RTLD_NOW);
    Dl_info info;
    unsigned count=0;
    if(!self || !dladdr((void *)main,&info) || !info.dli_fname ||
       dl_iterate_phdr(image_count,&count) || !count || dlclose(self))goto done;
    void *a=dlopen("/lib/libplugin.so",RTLD_NOW|RTLD_GLOBAL);
    if(!a)goto done;
    int (*value)(int)=(int (*)(int))dlsym(a,"plugin_value");
    count=0;
    if(!value || value(14)!=42 || !dladdr((void *)value,&info) ||
       !info.dli_sname || strcmp(info.dli_sname,"plugin_value") ||
       dl_iterate_phdr(image_count,&count) || count<2)goto close_a;
    tls_get=(int (*)(void))dlsym(a,"plugin_tls_get");
    tls_set=(void (*)(int))dlsym(a,"plugin_tls_set");
    if(!tls_get || !tls_set || tls_get()!=17)goto close_a;
    tls_set(23);
    pthread_t thread;void *result=NULL;
    if(pthread_create(&thread,NULL,tls_worker,NULL) || pthread_join(thread,&result) ||
       result || tls_get()!=23)goto close_a;
    int unloaded=0;
    void (*watch)(int *)=(void (*)(int *))dlsym(a,"plugin_watch");
    if(!watch)goto close_a;
    watch(&unloaded);
    void *b=dlopen("libplugin.so",RTLD_NOW);
    if(b!=a)goto close_a;
    if(dlclose(a)<0){a=NULL;goto close_b;}
    a=NULL;
    if(unloaded)goto close_b;
    value=(int (*)(int))dlsym(RTLD_DEFAULT,"plugin_value");
    if(!value || value(1)!=29)goto close_b;
    if(dlsym(b,"missing_symbol") || !dlerror() || dlerror())goto close_b;
    if(dlclose(b)<0 || !unloaded)goto done;
    if(dlopen("/lib/libbad.so",RTLD_NOW) || !dlerror())goto done;
    if(dlopen("/lib/no-such-plugin.so",RTLD_NOW) || !dlerror())goto done;
    if(dlclose((void *)1)!=-1 || !dlerror())goto done;
    rc=0;goto done;
close_b:
    dlclose(b);
close_a:
    if(a)dlclose(a);
done:
    puts(rc?"dlcheck: FAIL":"dlcheck: ELF dependencies, constructors, symbols and unload PASS");
    return rc;
}
