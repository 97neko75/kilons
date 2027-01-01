/* Test-only init for the native Qt Widgets guest smoke image. */
#include <errno.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
extern char **environ;
static int wait_child(pid_t pid) {
    int status;
    while (waitpid(pid,&status,0)<0) if(errno!=EINTR)return -1;
    return WIFEXITED(status)?WEXITSTATUS(status):-1;
}
int main(void) {
    fprintf(stderr,"QT_GUEST_LAUNCHER starting desktop\n"); fflush(stderr);
    pid_t desktop=fork();
    if(desktop==0) {
        char *args[]={"kdesktop",NULL};
        execve("/bin/kdesktop",args,environ);_exit(127);
    }
    if(desktop<0)return 1;
    struct timespec delay={0,100000000};
    int ready=0;
    for(int i=0;i<150;i++) {
        if(access("/tmp/kilons-display.sock",F_OK)==0){ready=1;break;}
        nanosleep(&delay,NULL);
    }
    fprintf(stderr,"QT_GUEST_LAUNCHER desktop=%d ready=%d errno=%d\n",desktop,ready,errno); fflush(stderr);
    int result=1;
    if(ready) {
        pid_t qt=fork();
        if(qt==0) {
#ifdef KILONS_QT_GL_GUEST
            char *args[]={"kilons-qt-3d-demo","-platform","kilons","--guest-smoke",NULL};
#else
            char *args[]={"kilons-qt-demo","-platform","kilons","--guest-smoke",NULL};
#endif
            fprintf(stderr,"QT_GUEST_LAUNCHER exec Qt\n"); fflush(stderr);
#ifdef KILONS_QT_GL_GUEST
            execve("/bin/kilons-qt-3d-demo",args,environ);
#else
            execve("/bin/kilons-qt-demo",args,environ);
#endif
            perror("exec Qt"); _exit(127);
        }
        if(qt>0)result=wait_child(qt);
    }
    printf("QT_GUEST_LAUNCHER %s\n",result==0?"PASS":"FAIL");fflush(stdout);
    kill(desktop,SIGTERM);wait_child(desktop);
    for(;;)pause();
}
