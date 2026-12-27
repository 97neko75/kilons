#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <termios.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static int control_byte(int fd,char *byte){
    int n;
    do { n=read(fd,byte,1); } while(n<0 && errno==EINTR);
    return n;
}

/* Give only the initial interactive shell the write end of the session pipe. */
static int session(void){
    /* Claim the initial controlling terminal for init's session. */
    if(tcgetpgrp(0)<0)return -1;
    int control[2];
    if(pipe(control)<0)return -1;
    int shell=fork();
    if(shell==0){
        close(control[0]);
        if(control[1]!=3){
            if(dup2(control[1],3)<0)_exit(127);
            close(control[1]);
        }
        char *args[]={"sh","--boot-console",0};
        execve("/bin/sh",args,environ);
        _exit(127);
    }
    close(control[1]);
    if(shell<0){close(control[0]);return -1;}
    /* Reap adopted children as they exit, but do not make the next
     * prompt depend on the lifetime of a background process. */
    int status, pid, ended=0;
    while(!ended){
        pid=waitpid(-1,&status,0);
        if(pid<0 && errno==EINTR)continue;
        if(pid<0)break;
        if(pid==shell)ended=WIFEXITED(status) || WIFSIGNALED(status);
    }
    char request;
    int ready=control_byte(control[0],&request)==1 && request=='R';
    int result=ready ? control_byte(control[0],&request) : -1;
    close(control[0]);
    if(!ended || result<0)return -1;
    return result==1 && request=='S';
}

/* The desktop owns the display and input until the compositor exits.
 * The normal console session remains available afterwards. */
static void desktop_session(void) {
    int child=fork();
    if(child==0) {
        char *args[]={"kdesktop",0};
        execve("/bin/kdesktop",args,environ);
        _exit(127);
    }
    if(child<0){static const char msg[]="init: cannot start desktop\n";write(2,msg,sizeof msg-1);return;}
    int status;
    for(;;) {
        int pid=waitpid(-1,&status,0);
        if(pid<0 && errno==EINTR)continue;
        if(pid<0 || pid==child)break;
    }
}
int main(int argc,char **argv){
    struct termios initial;
    int flags[3],result=-1;
    if(tcgetattr(0,&initial)<0)return 1;
    /* Init shares the initial foreground group with its first shell. */
    if(signal(SIGINT,SIG_IGN)==SIG_ERR || signal(SIGQUIT,SIG_IGN)==SIG_ERR)return 1;
    for(int i=0;i<3;i++)if((flags[i]=fcntl(i,F_GETFL))<0)return 1;
    if(argc>1 && !strcmp(argv[1],"--desktop"))desktop_session();
    while((result=session())==0){
        /* A killed editor or shell cannot restore its own console. */
        if(tcsetattr(0,TCSAFLUSH,&initial)<0){result=-1;break;}
        for(int i=0;i<3;i++)if(fcntl(i,F_SETFL,flags[i])<0){result=-1;break;}
        if(result<0)break;
    }
    if(result<0){
        static const char error[]="init: console session failed\n";
        write(2,error,sizeof error-1);
        return 1;
    }
    return 0;
}
