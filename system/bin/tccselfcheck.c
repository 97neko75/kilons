/* Guest bootstrap regression. Sources exist only in the diagnostic image;
 * generated files are confined to the volatile /tmp filesystem. */
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>

static int run(char *const args[]) {
    pid_t child=fork();
    if(child<0)return -1;
    if(!child){execv(args[0],args);_exit(127);}
    int status;
    while(waitpid(child,&status,0)<0)if(errno!=EINTR)return -1;
    return WIFEXITED(status)?WEXITSTATUS(status):-1;
}
static int stage(const char *name,char *const args[]) {
    if(!run(args))return 0;
    printf("tccselfcheck: %s FAIL\n",name);return 1;
}
static int same_objects(const char *a,const char *b) {
    int x=open(a,O_RDONLY),y=open(b,O_RDONLY);
    if(x<0||y<0){if(x>=0)close(x);if(y>=0)close(y);return 0;}
    char u[4096],v[4096];int same=1;
    for(;;) {
        ssize_t m=read(x,u,sizeof u),n=read(y,v,sizeof v);
        if(m<0||n<0||m!=n||(m && memcmp(u,v,(size_t)m))){same=0;break;}
        if(!m)break;
    }
    close(x);close(y);return same;
}
int main(void) {
    const char *source="/usr/src/tinycc/tcc.c";
    const char *obj2="/tmp/tcc-stage2.o",*exe2="/tmp/tcc-stage2";
    const char *obj3="/tmp/tcc-stage3.o",*exe3="/tmp/tcc-stage3";
    const char *sample="/tmp/tcc-sample.c",*output="/tmp/tcc-sample";
    static const char program[]=
        "#include <stdint.h>\n"
        "struct aligned { _Alignas(16) char bytes[16]; };\n"
        "_Static_assert(_Alignof(struct aligned)==16,\"alignment\");\n"
        "volatile uint64_t largest=UINT64_MAX;\n"
        "int main(void){long double x=(long double)largest;"
        "return x!=18446744073709551615.0L;}\n";
    const char *files[]={obj2,exe2,obj3,exe3,sample,output};
    for(size_t i=0;i<sizeof files/sizeof files[0];i++)unlink(files[i]);
    char *compile2[]={"/bin/tcc","-nostdinc","-I/usr/src/tinycc","-I/usr/include","-c",(char *)source,"-o",(char *)obj2,NULL};
    char *link2[]={"/bin/tcc",(char *)obj2,"/usr/lib/libgcc.a","-o",(char *)exe2,NULL};
    char *compile3[]={(char *)exe2,"-nostdinc","-I/usr/src/tinycc","-I/usr/include","-c",(char *)source,"-o",(char *)obj3,NULL};
    char *link3[]={(char *)exe2,(char *)obj3,"/usr/lib/libgcc.a","-o",(char *)exe3,NULL};
    if(stage("compile compiler",compile2)||stage("link compiler",link2)||
       stage("recompile compiler",compile3)||stage("relink compiler",link3))return 1;
    if(!same_objects(obj2,obj3)){puts("tccselfcheck: object reproducibility FAIL");return 1;}
    int fd=open(sample,O_WRONLY|O_CREAT|O_TRUNC,0600);
    if(fd<0)return 1;
    ssize_t written=write(fd,program,sizeof program-1);
    int closed=close(fd);
    if(written!=(ssize_t)(sizeof program-1)||closed)return 1;
    char *build[]={(char *)exe3,(char *)sample,"-o",(char *)output,NULL};
    char *execute[]={(char *)output,NULL};
    if(stage("compile with rebuilt compiler",build)||stage("execute generated program",execute))return 1;
    for(size_t i=0;i<sizeof files/sizeof files[0];i++)unlink(files[i]);
    puts("tccselfcheck: native compiler bootstrap and execution PASS");
    return 0;
}
