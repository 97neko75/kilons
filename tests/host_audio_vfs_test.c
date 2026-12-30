#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <kilons/ac97.h>
#include <kilons/identity.h>
#include <kilons/kerrno.h>
#include <kilons/ramfs.h>
#include <kilons/vfs.h>
#include "../include/sys/soundcard.h"

/* Exercise the real device namespace and descriptor lifetime with a
 * deterministic stand-in for the independently tested AC97 hardware. */
static int present=1, playing, recording, writes, reads, mixer_value=50;
bool ac97_available(void){return present!=0;}
bool ac97_claim(void){if(playing)return false;playing=1;return true;}
void ac97_release(void){assert(playing);playing=0;}
bool ac97_writable(void){return playing!=0;}
int ac97_write(const void *p,size_t n){assert(playing && p);writes++;return (int)n;}
bool ac97_capture_claim(void){if(recording)return false;recording=1;return true;}
void ac97_capture_release(void){assert(recording);recording=0;}
bool ac97_capture_ready(void){return recording!=0;}
int ac97_capture_read(void *p,size_t n){assert(recording);memset(p,0x42,n);reads++;return (int)n;}
int ac97_capture_control(unsigned long req,void *p){
    assert(recording);
    if(req==SNDCTL_DSP_GETISPACE && p){*(audio_buf_info *)p=(audio_buf_info){1,8,4096,4096};return 0;}
    return -K_ENOTTY;
}
int ac97_control(unsigned long req,void *p){
    if(req==SOUND_MIXER_READ_VOLUME && p){*(int *)p=mixer_value;return 0;}
    if(req==SOUND_MIXER_WRITE_VOLUME && p){mixer_value=*(int *)p;return 0;}
    if(req==SNDCTL_DSP_GETFMTS && p && playing){*(int *)p=AFMT_S16_LE;return 0;}
    return -K_ENOTTY;
}
int main(void){
    ramfs_init();vfs_init();
    struct vfs_info info;
    assert(vfs_stat("/dev/dsp",&info)==0 && info.uid==KILONS_SESSION_UID && (info.mode&0777)==0660);
    vfs_set_credentials(2000,2000);
    assert(vfs_open("/dev/dsp",VFS_READ,0)<0 && vfs_errno()==K_EACCES);
    assert(vfs_open("/dev/mixer",VFS_WRITE,0)<0 && vfs_errno()==K_EACCES);
    vfs_set_credentials(KILONS_SESSION_UID,KILONS_SESSION_GID);
    present=0;
    assert(vfs_open("/dev/dsp",VFS_READ,0)<0 && vfs_errno()==K_ENXIO);
    present=1;
    assert(vfs_open("/dev/dsp",VFS_READ|VFS_WRITE,0)<0 && vfs_errno()==K_EACCES);
    int in=vfs_open("/dev/dsp",VFS_READ,0),out=vfs_open("/dev/dsp",VFS_WRITE,0);
    assert(in>=0 && out>=0 && recording && playing);
    assert(vfs_open("/dev/dsp",VFS_READ,0)<0 && vfs_errno()==K_EBUSY);
    assert(vfs_open("/dev/dsp",VFS_WRITE,0)<0 && vfs_errno()==K_EBUSY);
    assert(vfs_audio_readable(in) && !vfs_audio_writable(in));
    assert(vfs_audio_writable(out) && !vfs_audio_readable(out));
    unsigned char data[16]={0};
    assert(vfs_read(in,data,sizeof data)==sizeof data && data[0]==0x42 && reads==1);
    assert(vfs_write(out,data,sizeof data)==sizeof data && writes==1);
    assert(vfs_write(in,data,1)<0 && vfs_errno()==K_EBADF);
    assert(vfs_read(out,data,1)<0 && vfs_errno()==K_EBADF);
    audio_buf_info space;int value=0;
    assert(vfs_audio_control(in,SNDCTL_DSP_GETISPACE,&space)==0 && space.bytes==4096);
    assert(vfs_audio_control(out,SNDCTL_DSP_GETFMTS,&value)==0 && value==AFMT_S16_LE);
    assert(vfs_audio_control(in,SOUND_MIXER_READ_VOLUME,&value)==-K_ENOTTY);
    int mix=vfs_open("/dev/mixer",VFS_READ,0);
    assert(mix>=0 && vfs_audio_control(mix,SOUND_MIXER_READ_VOLUME,&value)==0 && value==50);
    value=75;
    assert(vfs_audio_control(mix,SOUND_MIXER_WRITE_VOLUME,&value)==-K_EACCES);
    assert(vfs_close(mix)==0);
    mix=vfs_open("/dev/mixer",VFS_READ|VFS_WRITE,0);
    assert(mix>=0 && vfs_audio_control(mix,SOUND_MIXER_WRITE_VOLUME,&value)==0 && mixer_value==75);
    assert(vfs_close(mix)==0);
    assert(vfs_retain(in)==0 && vfs_close(in)==0 && recording);
    assert(vfs_close(in)==0 && !recording && playing);
    assert(vfs_close(out)==0 && !playing);
    puts("AC97 device permissions / capture-playback / ioctl / descriptor lifetime PASS");
    return 0;
}
