/* Guest hardware smoke tests. Run with "mediacheck audio" or "mediacheck gpu". */
#include <sys/ioctl.h>
#include <sys/fb.h>
#include <sys/soundcard.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
static int audio(void) {
    int mixer=open("/dev/mixer",O_RDWR);
    int original=0,volume=0,mask=0;
    if(mixer<0){perror("mediacheck /dev/mixer");return 1;}
    if(ioctl(mixer,SOUND_MIXER_READ_DEVMASK,&mask)<0 || !(mask&SOUND_MASK_VOLUME) ||
       ioctl(mixer,SOUND_MIXER_READ_VOLUME,&original)<0) {close(mixer);return 1;}
    volume=50|(75<<8);
    if(ioctl(mixer,SOUND_MIXER_WRITE_VOLUME,&volume)<0 ||
       ioctl(mixer,SOUND_MIXER_READ_VOLUME,&volume)<0 || volume!=(50|(75<<8))) {
        (void)ioctl(mixer,SOUND_MIXER_WRITE_VOLUME,&original);close(mixer);return 1;
    }
    if(ioctl(mixer,SOUND_MIXER_WRITE_VOLUME,&original)<0){close(mixer);return 1;}
    close(mixer);
    int fd=open("/dev/dsp",O_WRONLY);
    if(fd<0){perror("mediacheck /dev/dsp");return 1;}
    int fmt=AFMT_S16_LE,channels=2,rate=48000,rc=1,formats=0,blocksize=0;
    audio_buf_info space;
    if(ioctl(fd,SNDCTL_DSP_GETFMTS,&formats)<0 || formats!=AFMT_S16_LE ||
       ioctl(fd,SNDCTL_DSP_GETBLKSIZE,&blocksize)<0 || blocksize!=4096 ||
       ioctl(fd,SNDCTL_DSP_GETOSPACE,&space)<0 || space.fragstotal!=8 ||
       space.bytes!=32768)goto done;
    if(ioctl(fd,SNDCTL_DSP_SETFMT,&fmt)<0 || fmt!=AFMT_S16_LE ||
       ioctl(fd,SNDCTL_DSP_CHANNELS,&channels)<0 || channels!=2 ||
       ioctl(fd,SNDCTL_DSP_SPEED,&rate)<0 || rate!=48000)goto done;
    int16_t samples[1024];unsigned phase=0;
    for(unsigned block=0;block<12;block++) {
        for(unsigned i=0;i<512;i++) {
            phase=(phase+440U)%48000U;
            int value=phase<24000U?(int)phase:(int)(48000U-phase);
            samples[2*i]=samples[2*i+1]=(int16_t)(value-12000);
        }
        size_t pos=0;
        while(pos<sizeof samples) {
            ssize_t n=write(fd,(const char *)samples+pos,sizeof samples-pos);
            if(n<0 && errno==EINTR)continue;
            if(n<=0)goto done;
            pos+=(size_t)n;
        }
    }
    if(ioctl(fd,SNDCTL_DSP_SYNC,&rate)<0)goto done;
    rc=0;
done:
    close(fd);puts(rc?"mediacheck audio: FAIL":"mediacheck audio: PASS");return rc;
}
static int gpu(void) {
    int fd=open("/dev/fb0",O_RDWR);
    if(fd<0){perror("mediacheck /dev/fb0");return 1;}
    struct fb_fix_screeninfo fixed;struct fb_var_screeninfo mode;
    int rc=1;
    if(ioctl(fd,FBIOGET_FSCREENINFO,&fixed)<0 || ioctl(fd,FBIOGET_VSCREENINFO,&mode)<0 ||
       strncmp(fixed.id,"virtio-gpu",10) || mode.xres!=800 || mode.yres!=600 || mode.bits_per_pixel!=32)goto done;
    uint32_t pixels[256];
    for(unsigned i=0;i<256;i++)pixels[i]=0x004080c0U;
    for(unsigned y=0;y<64;y++) {
        if(lseek(fd,(off_t)y*fixed.line_length,SEEK_SET)<0 ||
           write(fd,pixels,sizeof pixels)!=(ssize_t)sizeof pixels)goto done;
    }
    puts("mediacheck gpu: frame submitted");
    {struct timespec delay={2,0};nanosleep(&delay,NULL);}
    for(unsigned i=0;i<16;i++)pixels[i]=0x00e02060U;
    for(unsigned y=20;y<36;y++) {
        if(lseek(fd,(off_t)y*fixed.line_length+40*4,SEEK_SET)<0 ||
           write(fd,pixels,16*4)!=16*4)goto done;
    }
    /* A second, distant update must survive region coalescing. */
    for(unsigned i=0;i<16;i++)pixels[i]=0x0020d040U;
    for(unsigned y=420;y<428;y++) {
        if(lseek(fd,(off_t)y*fixed.line_length+600*4,SEEK_SET)<0 ||
           write(fd,pixels,16*4)!=16*4)goto done;
    }
    puts("mediacheck gpu: partial frame submitted");
    {struct timespec delay={2,0};nanosleep(&delay,NULL);}
    rc=0;
done:
    close(fd);puts(rc?"mediacheck gpu: FAIL":"mediacheck gpu: PASS");return rc;
}
static int capture(void) {
    int in=open("/dev/dsp",O_RDONLY|O_NONBLOCK);
    if(in<0){perror("mediacheck capture");return 1;}
    int out=-1,rc=1,fmt=0,rate=0,channels=0;
    audio_buf_info space;
    if(ioctl(in,SNDCTL_DSP_GETFMTS,&fmt)<0 || fmt!=AFMT_S16_LE ||
       ioctl(in,SNDCTL_DSP_SPEED,&rate)<0 || rate!=48000 ||
       ioctl(in,SNDCTL_DSP_CHANNELS,&channels)<0 || channels!=2 ||
       ioctl(in,SNDCTL_DSP_GETISPACE,&space)<0 || space.fragstotal!=8)goto done;
    /* Playback and capture have independent DMA channels. */
    out=open("/dev/dsp",O_WRONLY|O_NONBLOCK);
    if(out<0)goto done;
    struct pollfd p={in,POLLIN,0};
    if(poll(&p,1,10000)!=1 || !(p.revents&POLLIN))goto done;
    unsigned char buf[4096];
    if(read(in,buf,sizeof buf)!=(ssize_t)sizeof buf)goto done;
    if(ioctl(in,SNDCTL_DSP_RESET)<0)goto done;
    rc=0;
done:
    if(out>=0)close(out);
    close(in);
    puts(rc?"mediacheck capture: FAIL":"mediacheck capture: PASS");
    return rc;
}
int main(int argc,char **argv) {
    if(argc!=2){puts("usage: mediacheck audio|gpu|capture");return 2;}
    if(!strcmp(argv[1],"audio"))return audio();
    if(!strcmp(argv[1],"gpu"))return gpu();
    if(!strcmp(argv[1],"capture"))return capture();
    return 2;
}
