/* Record AC'97 PCM input to a new WAV file. Ctrl-C finalizes the file. */
#include "../audio/wav.h"
#include <sys/soundcard.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <poll.h>

static volatile sig_atomic_t stopped;
static void stop(int sig) {(void)sig;stopped=1;}
static int write_all(int fd,const void *data,size_t n) {
    const unsigned char *p=data;
    while(n) {
        ssize_t k=write(fd,p,n);
        if(k<0 && errno==EINTR)continue;
        if(k<=0)return -1;
        p+=k;n-=(size_t)k;
    }
    return 0;
}
int main(int argc,char **argv) {
    if(argc!=3) {fprintf(stderr,"usage: wavrecord NEW_FILE SECONDS\n");return 2;}
    char *end=NULL;long seconds=strtol(argv[2],&end,10);
    if(!*argv[2] || *end || seconds<1 || seconds>3600) {
        fprintf(stderr,"wavrecord: seconds must be 1..3600\n");return 2;
    }
    int in=open("/dev/dsp",O_RDONLY|O_NONBLOCK);
    if(in<0){perror("wavrecord /dev/dsp");return 1;}
    int format=AFMT_S16_LE,channels=2,rate=48000;
    if(ioctl(in,SNDCTL_DSP_SETFMT,&format)<0 || format!=AFMT_S16_LE ||
       ioctl(in,SNDCTL_DSP_CHANNELS,&channels)<0 || channels!=2 ||
       ioctl(in,SNDCTL_DSP_SPEED,&rate)<0 || rate!=48000) {
        fprintf(stderr,"wavrecord: unsupported audio format\n");close(in);return 1;
    }
    struct sigaction action={0};action.sa_handler=stop;sigemptyset(&action.sa_mask);
    if(sigaction(SIGINT,&action,NULL)<0){perror("sigaction");close(in);return 1;}
    int out=open(argv[1],O_WRONLY|O_CREAT|O_EXCL,0600);
    if(out<0){perror("wavrecord output");close(in);return 1;}
    unsigned char header[44],buf[4096];
    uint32_t total=0,limit=(uint32_t)seconds*192000U;
    int failed=wav_pcm16_header(header,0)<0 || write_all(out,header,sizeof header)<0;
    while(!failed && !stopped && total<limit) {
        struct pollfd p={in,POLLIN,0};
        int ready=poll(&p,1,3000);
        if(ready<0 && errno==EINTR)continue;
        if(ready<=0 || (p.revents&(POLLERR|POLLHUP|POLLNVAL))) {failed=1;break;}
        if(!(p.revents&POLLIN))continue;
        size_t n=limit-total;if(n>sizeof buf)n=sizeof buf;
        ssize_t got=read(in,buf,n);
        if(got<0 && (errno==EINTR || errno==EAGAIN))continue;
        if(got<=0 || (size_t)got>n) {failed=1;break;}
        if(write_all(out,buf,(size_t)got)<0){failed=1;break;}
        total+=(uint32_t)got;
    }
    if(!failed) {
        /* A signal or short device read can split a stereo frame. */
        total&=~3U;
        failed=ftruncate(out,(off_t)total+44)<0 ||
               wav_pcm16_header(header,total)<0 || lseek(out,0,SEEK_SET)<0 ||
               write_all(out,header,sizeof header)<0 || fsync(out)<0;
    }
    close(in);
    if(close(out)<0)failed=1;
    if(failed) {unlink(argv[1]);fprintf(stderr,"wavrecord: recording failed\n");return 1;}
    printf("wavrecord: saved %u PCM bytes\n",total);return 0;
}
