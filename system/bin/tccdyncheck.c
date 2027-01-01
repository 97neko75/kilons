#include <errno.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>

static int run(char *const argv[]) {
    pid_t p=fork();
    if(p<0)return -1;
    if(!p){execv(argv[0],argv);_exit(127);}
    int s;
    while(waitpid(p,&s,0)<0)if(errno!=EINTR)return -1;
    return WIFEXITED(s)?WEXITSTATUS(s):-1;
}
int main(void) {
    const char *src="/tmp/tcc-dynamic-check.c",*exe="/tmp/tcc-dynamic-check";
    const char source[]=
        "#include <stdio.h>\n#include <sys/auxv.h>\n"
        "int main(void){puts(\"tcc dynamic program\");return !getauxval(AT_BASE);}\n";
    unlink(src);unlink(exe);
    int fd=open(src,O_WRONLY|O_CREAT|O_TRUNC,0600);
    if(fd<0)goto fail;
    ssize_t n=write(fd,source,sizeof source-1);
    int closed=close(fd);
    if(n!=(ssize_t)sizeof source-1 || closed)goto fail;
    char *compile[]={"/bin/tcc","-dynamic",(char *)src,"-o",(char *)exe,NULL};
    char *execute[]={(char *)exe,NULL};
    if(run(compile) || run(execute))goto fail;
    /* Compile a position-independent DSO with writable global data and
     * a pointer initializer, then resolve and call it through dlopen. */
    const char *so="/tmp/tcc-dynamic-check.so";
    const char library[]=
        "int shared_counter=7; static int hidden_counter=3;\n"
        "int *shared_ptr=&shared_counter;\n"
        "int shared_add(int x){shared_counter+=x;hidden_counter+=x;"
        "return shared_counter+hidden_counter+*shared_ptr;}\n";
    unlink(src);
    fd=open(src,O_WRONLY|O_CREAT|O_TRUNC,0600);
    if(fd<0)goto fail;
    n=write(fd,library,sizeof library-1);closed=close(fd);
    if(n!=(ssize_t)sizeof library-1 || closed)goto fail;
    unlink(so);
    char *shared[]={"/bin/tcc","-shared","-fPIC","-nostdlib",(char *)src,"-o",(char *)so,NULL};
    if(run(shared))goto fail;
    void *handle=dlopen(so,RTLD_NOW);
    if(!handle)goto fail;
    int (*add)(int)=(int (*)(int))dlsym(handle,"shared_add");
    int valid=add && add(2)==23 && add(1)==26;
    if(dlclose(handle) || !valid)goto fail;
    unlink(src);unlink(exe);unlink(so);
    puts("tccdyncheck: PASS");
    return 0;
fail:
    unlink(src);unlink(exe);unlink("/tmp/tcc-dynamic-check.so");
    puts("tccdyncheck: FAIL");
    return 1;
}
