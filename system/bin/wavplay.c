#include "../audio/wav.h"
#include <sys/soundcard.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
static long input(void *ctx,void *buf,size_t n) {
    long result;do {result=read(*(int *)ctx,buf,n);}while(result<0 && errno==EINTR);
    return result;
}
static int output(void *ctx,const unsigned char *buf,size_t n) {
    while(n) {
        long got=write(*(int *)ctx,buf,n);
        if(got<0 && errno==EINTR)continue;
        if(got<=0)return -1;
        buf+=got;n-=(size_t)got;
    }
    return 0;
}
int main(int argc,char **argv) {
    if(argc!=2){fprintf(stderr,"usage: wavplay FILE.wav | -\n");return 2;}
    int in=!strcmp(argv[1],"-")?0:open(argv[1],O_RDONLY);
    if(in<0){perror("wavplay input");return 1;}
    int out=open("/dev/dsp",O_WRONLY);
    if(out<0){perror("wavplay /dev/dsp");if(in)close(in);return 1;}
    int format=AFMT_S16_LE,channels=2,rate=48000;
    int rc=ioctl(out,SNDCTL_DSP_SETFMT,&format) || ioctl(out,SNDCTL_DSP_CHANNELS,&channels) ||
           ioctl(out,SNDCTL_DSP_SPEED,&rate) || format!=AFMT_S16_LE || channels!=2 || rate!=48000;
    if(!rc)rc=wav_play(input,&in,output,&out);
    if(!rc)rc=ioctl(out,SNDCTL_DSP_SYNC);
    if(rc){(void)ioctl(out,SNDCTL_DSP_RESET);fprintf(stderr,"wavplay: invalid WAV or audio error\n");}
    close(out);if(in)close(in);return rc?1:0;
}
