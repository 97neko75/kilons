#include <assert.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
static int (*get_value)(void);
static void (*set_value)(int);
static void *worker(void *unused) {
    (void)unused;
    assert(get_value()==17);
    set_value(29);
    assert(get_value()==29);
    return NULL;
}
int main(int argc,char **argv) {
    assert(argc>=2);
    void *p=dlopen(argv[1],RTLD_NOW|RTLD_GLOBAL);
    if(!p)fprintf(stderr,"%s\n",dlerror());
    assert(p);
    int **relative=(int **)dlsym(p,"plugin_relr_pointer");
    assert(relative && *relative && **relative==1234);
    get_value=(int (*)(void))dlsym(p,"plugin_tls_get");
    set_value=(void (*)(int))dlsym(p,"plugin_tls_set");
    assert(get_value && set_value && get_value()==17);
    int *tls=(int *)dlsym(p,"plugin_tls_value");
    assert(tls && *tls==17);
    set_value(23);
    assert(*tls==23);
    pthread_t thread;
    assert(!pthread_create(&thread,NULL,worker,NULL) && !pthread_join(thread,NULL));
    assert(get_value()==23);
    void *q=dlopen(argv[1],RTLD_NOW|RTLD_NOLOAD);
    assert(q==p && !dlclose(p) && get_value()==23 && !dlclose(q));
    assert(!dlopen(argv[1],RTLD_NOW|RTLD_NOLOAD));
    /* Independent filenames must not hit the former 32-object ceiling. */
    void *many[64]={0};
    assert(argc-2<=64);
    for(int i=2;i<argc;i++) {
        many[i-2]=dlopen(argv[i],RTLD_NOW);
        assert(many[i-2]);
        int (*get)(void)=(int (*)(void))dlsym(many[i-2],"plugin_tls_get");
        assert(get && get()==17);
    }
    for(int i=2;i<argc;i++)assert(!dlclose(many[i-2]));
    puts("runtime plugin TLS / threads / NOLOAD / unload PASS");
}
