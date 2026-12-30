/* Exercise the target dynamic loader using independently linked ELF DSOs. */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    int rc=1;
    void *a=dlopen("/lib/libplugin.so",RTLD_NOW|RTLD_GLOBAL);
    if(!a)goto done;
    int (*value)(int)=(int (*)(int))dlsym(a,"plugin_value");
    if(!value || value(14)!=42)goto close_a;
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
