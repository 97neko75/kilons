/* Exercise the native audio service against a real guest audio device. */
#include "../audio/service.h"
#include <signal.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>
#include <fcntl.h>

static const char socket_path[]="/tmp/kilons-audiocheck.sock";
static void delay(void) {
    struct timespec t={0,20000000};
    while(nanosleep(&t,&t)<0 && errno==EINTR){}
}
int main(void) {
    int rc=1,first=-1,second=-1,control=-1;
    uint32_t status=0;
    unlink(socket_path);
    pid_t child=fork();
    if(child<0)goto done;
    if(!child) {
        execl("/bin/audiosrv","audiosrv","-d","/dev/dsp","-s",socket_path,(char *)NULL);
        _exit(127);
    }
    for(unsigned i=0;i<250;i++) {
        control=ka_connect(socket_path,KA_STATUS,0,&status);
        if(control>=0)break;
        delay();
    }
    if(control<0 || status!=100)goto stop;
    close(control);control=-1;
    first=ka_connect(socket_path,KA_PLAY,100,NULL);
    second=ka_connect(socket_path,KA_PLAY,50,NULL);
    if(first<0 || second<0)goto stop;
    control=ka_connect(socket_path,KA_MASTER,60,&status);
    if(control<0 || (status&65535U)!=60 || (status>>16)!=2)goto stop;
    close(control);control=-1;
    unsigned char pcm[4096];
    for(size_t i=0;i<sizeof pcm;i+=4) {
        pcm[i]=0x00;pcm[i+1]=0x10;pcm[i+2]=0x00;pcm[i+3]=0x10;
    }
    if(ka_transfer(first,pcm,sizeof pcm,1) || ka_transfer(second,pcm,sizeof pcm,1))goto stop;
    close(first);first=-1;close(second);second=-1;
    for(unsigned i=0;i<250;i++) {
        control=ka_connect(socket_path,KA_STATUS,0,&status);
        if(control>=0) {
            close(control);control=-1;
            if(status==60){rc=0;break;}
        }
        delay();
    }
stop:
    if(first>=0)close(first);
    if(second>=0)close(second);
    if(control>=0)close(control);
    kill(child,SIGTERM);
    while(waitpid(child,NULL,0)<0 && errno==EINTR){}
done:
    unlink(socket_path);
    puts(rc?"audiocheck: FAIL":"audiocheck: device, concurrent streams and master volume PASS");
    return rc;
}
