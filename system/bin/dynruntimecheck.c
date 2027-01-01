#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void) {
    unlink("/tmp/dynruntime-events");
    pid_t p=fork();
    if(p<0)goto fail;
    if(!p) {
        char *argv[]={"/usr/libexec/dynamic-runtime-test",NULL};
        execv(argv[0],argv);
        _exit(127);
    }
    int status;
    while(waitpid(p,&status,0)<0)if(errno!=EINTR)goto fail;
    if(!WIFEXITED(status) || WEXITSTATUS(status))goto fail;
    int fd=open("/tmp/dynruntime-events",O_RDONLY);
    char events[4]={0};
    if(fd<0 || read(fd,events,3)!=3 || close(fd) || strcmp(events,"AMD"))goto fail;
    unlink("/tmp/dynruntime-events");
    puts("dynruntimecheck: PASS");
    return 0;
fail:
    puts("dynruntimecheck: FAIL");
    return 1;
}
