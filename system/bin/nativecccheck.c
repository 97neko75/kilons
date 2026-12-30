/* Compile, link and execute a program using the in-guest C compiler. */
#include <unistd.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
static int run(char *const args[]) {
    pid_t pid=fork();
    if(pid<0)return -1;
    if(!pid){execv(args[0],args);_exit(127);}
    int status;
    while(waitpid(pid,&status,0)<0)if(errno!=EINTR)return -1;
    return WIFEXITED(status)?WEXITSTATUS(status):-1;
}
int main(void) {
    static const char src[]=
        "#include <stdio.h>\n#include <stdint.h>\n#include <limits.h>\n"
        "#include <stddef.h>\n#include <stdarg.h>\n"
        "static int sum(int n, ...) { va_list a; va_start(a,n); int s=0;"
        "while(n--) s+=va_arg(a,int); va_end(a); return s; }\n"
        "int main(void) { printf(\"native-c: %d\\n\",sum(3,10,20,12)); return sum(2,20,22)!=42 || sizeof(uint64_t)!=8; }\n";
    const char *c="/tmp/kilons-native-test.c",*obj="/tmp/kilons-native-test.o",*exe="/tmp/kilons-native-test";
    int fd=open(c,O_WRONLY|O_CREAT|O_TRUNC,0600);
    if(fd<0 || write(fd,src,sizeof src-1)!=(ssize_t)(sizeof src-1) || close(fd))return 1;
    char *compile[]={"/bin/tcc","-c",(char *)c,"-o",(char *)obj,NULL};
    if(run(compile)){puts("nativecccheck: compile FAIL");return 1;}
    char *link[]={"/bin/tcc",(char *)obj,"-o",(char *)exe,NULL};
    if(run(link)){puts("nativecccheck: link FAIL");return 1;}
    char *execute[]={(char *)exe,NULL};
    if(run(execute)){puts("nativecccheck: execute FAIL");return 1;}
    unlink(c);unlink(obj);unlink(exe);
    puts("nativecccheck: compile, link, execute PASS");
    return 0;
}
