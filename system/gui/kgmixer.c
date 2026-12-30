/* Desktop control for OSS playback and recording settings. */
#include "app.h"
#include "mixer_model.h"
#include "font.h"
#include "../audio/tone.h"
#include <sys/soundcard.h>
#include <sys/ioctl.h>
#include <sys/input_event.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
#include <poll.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static const unsigned long reads[]={SOUND_MIXER_READ_VOLUME,SOUND_MIXER_READ_PCM,SOUND_MIXER_READ_RECLEV};
static const unsigned long writes[]={SOUND_MIXER_WRITE_VOLUME,SOUND_MIXER_WRITE_PCM,SOUND_MIXER_WRITE_RECLEV};
static const int masks[]={SOUND_MASK_VOLUME,SOUND_MASK_PCM,SOUND_MASK_RECLEV};
static const char *names[]={"Master","PCM","Record"};
static int levels[3],saved[3],available[3],selected,channel,fd=-1,source,source_mask;
static char status[80];
static pid_t playing=-1;
static int audio_write(void *context,const unsigned char *data,size_t size) {
    int out=*(int *)context;
    while(size) {
        ssize_t n=write(out,data,size);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)return -1;
        data+=n;size-=(size_t)n;
    }
    return 0;
}
static void test_tone(void) {
    if(playing>0)return;
    pid_t child=fork();
    if(child==0) {
        int out=open("/dev/dsp",O_WRONLY|O_CLOEXEC);
        if(out<0)_exit(1);
        int fmt=AFMT_S16_LE,channels=2,rate=48000;
        int rc=ioctl(out,SNDCTL_DSP_SETFMT,&fmt) || fmt!=AFMT_S16_LE ||
               ioctl(out,SNDCTL_DSP_CHANNELS,&channels) || channels!=2 ||
               ioctl(out,SNDCTL_DSP_SPEED,&rate) || rate!=48000 ||
               tone_play(audio_write,&out) || ioctl(out,SNDCTL_DSP_SYNC);
        close(out);_exit(rc?1:0);
    }
    if(child<0){snprintf(status,sizeof status,"Cannot start test tone");return;}
    playing=child;snprintf(status,sizeof status,"Playing test tone...");
}
static int reap_tone(void) {
    if(playing<=0)return 0;
    int result=0;pid_t p=waitpid(playing,&result,WNOHANG);
    if(p==0 || (p<0 && errno==EINTR))return 0;
    playing=-1;
    snprintf(status,sizeof status,"%s",p>0 && WIFEXITED(result) && !WEXITSTATUS(result)?
             "Test tone completed":"Test tone failed or audio device busy");
    fprintf(stderr,"kgmixer: %s\n",status);
    return 1;
}
static int refresh_levels(void) {
    if(fd<0)return 0;
    int changed=0;
    for(int i=0;i<3;i++)if(available[i]) {
        int value;
        if(ioctl(fd,reads[i],&value)==0 && value!=levels[i]) {
            levels[i]=value;changed=1;
        }
    }
    int current=0;
    if(source_mask && ioctl(fd,SOUND_MIXER_READ_RECSRC,&current)==0 && current!=source) {
        source=current;changed=1;
    }
    return changed;
}
static int connect_mixer(void) {
    if(fd>=0)close(fd);
    fd=open("/dev/mixer",O_RDWR|O_CLOEXEC);
    memset(available,0,sizeof available);
    if(fd<0){snprintf(status,sizeof status,"Audio mixer unavailable. R: retry");return -1;}
    int mask=0;
    if(ioctl(fd,SOUND_MIXER_READ_DEVMASK,&mask)<0)goto failed;
    for(int i=0;i<3;i++) {
        available[i]=!!(mask&masks[i]);
        if(available[i] && ioctl(fd,reads[i],&levels[i])<0)available[i]=0;
    }
    source_mask=0;source=0;
    if(ioctl(fd,SOUND_MIXER_READ_RECMASK,&source_mask)<0 ||
       ioctl(fd,SOUND_MIXER_READ_RECSRC,&source)<0)source_mask=0;
    if(!available[0] && !available[1] && !available[2])goto failed;
    if(!available[selected])for(int i=0;i<3;i++)if(available[i]){selected=i;break;}
    status[0]=0;return 0;
failed:
    close(fd);fd=-1;snprintf(status,sizeof status,"Cannot query mixer. R: retry");return -1;
}
static void change(int value) {
    if(fd<0 || !available[selected])return;
    int actual=value;
    if(ioctl(fd,writes[selected],&actual)<0) {
        snprintf(status,sizeof status,"Volume change failed. R: retry");return;
    }
    levels[selected]=actual;status[0]=0;
    if(selected==2)fprintf(stderr,"kgmixer: record gain %d,%d\n",actual&255,(actual>>8)&255);
}
static void mute(void) {
    if(!available[selected])return;
    if(!levels[selected])change(saved[selected]?saved[selected]:kg_mixer_pack(75,75));
    else {saved[selected]=levels[selected];change(0);}
}
static void select_source(void) {
    int next=source==SOUND_MASK_MIC?SOUND_MASK_LINE:SOUND_MASK_MIC;
    if(fd<0 || !(source_mask&next))return;
    if(ioctl(fd,SOUND_MIXER_WRITE_RECSRC,&next)<0) {
        snprintf(status,sizeof status,"Input selection failed. R: retry");return;
    }
    source=next;status[0]=0;
    fprintf(stderr,"kgmixer: input %s\n",source==SOUND_MASK_MIC?"mic":"line");
}
static void select_device(int direction) {
    for(int step=1;step<=3;step++) {
        int i=(selected+direction*step+3)%3;
        if(available[i]){selected=i;return;}
    }
}
static struct kg_rect track(struct kg_surface s,int ch) {
    return (struct kg_rect){92,94+ch*48,s.width>120?s.width-120:1,20};
}
static void draw(struct kg_surface s) {
    struct kg_rect all={0,0,s.width,s.height};
    kg_fill(s,all,0xffe6edf2);
    kg_fill(s,(struct kg_rect){0,0,s.width,38},0xff28668b);
    kg_text(s,14,10,"Sound settings",0xffffffff,all);
    for(int i=0;i<3;i++) {
        struct kg_rect tab={12+i*112,46,104,30};
        kg_fill(s,tab,i==selected?0xff28668b:0xffc8d7e1);
        kg_text(s,tab.x+10,tab.y+6,names[i],i==selected?0xffffffff:0xff182838,tab);
    }
    for(int c=0;c<2;c++) {
        struct kg_rect t=track(s,c);
        int value=kg_mixer_channel(levels[selected],c);
        kg_text(s,12,t.y+2,c?"Right":"Left",0xff182838,all);
        kg_fill(s,t,0xffc8d7e1);
        kg_fill(s,(struct kg_rect){t.x,t.y,t.w*value/100,t.h},
                c==channel?0xff28668b:0xff5286a3);
        char text[12];snprintf(text,sizeof text,"%d%%",value);
        kg_text(s,t.x+4,t.y+2,text,0xff182838,t);
    }
    struct kg_rect button={12,196,104,30};
    kg_fill(s,button,0xff28668b);
    kg_text(s,20,203,levels[selected]?"Mute":"Unmute",0xffffffff,button);
    struct kg_rect test={132,196,132,30};
    kg_fill(s,test,0xff28668b);
    kg_text(s,140,203,playing>0?"Playing":"Test sound",0xffffffff,test);
    if(source_mask) {
        struct kg_rect input={12,234,252,28};
        kg_fill(s,input,0xffc8d7e1);
        kg_text(s,20,239,source==SOUND_MASK_MIC?"Input: Mic  [S]":
                         source==SOUND_MASK_LINE?"Input: Line  [S]":"Input: Unknown  [S]",0xff182838,input);
    }
    kg_text(s,12,272,"Tab: channel  Up/Down: device",0xff354656,all);
    kg_text(s,12,292,"Left/Right: volume  M: mute  T: test  S: input  R: retry",0xff354656,all);
    if(status[0])kg_text(s,12,314,status,0xffa64c50,all);
}
int main(void) {
#ifndef KG_MIXER_HOST_TEST
    (void)kg_font_init("/usr/share/fonts/DejaVuSans.ttf",16);
#endif
    (void)connect_mixer();
    struct kg_surface s={0};struct kg_client client;
    if(kg_app_size(&s,460,344)<0)return 1;
    if(kg_client_open(&client,"Sound",s.width,s.height)<0){free(s.pixels);return 1;}
    fprintf(stderr,"kgmixer: ready\n");
    struct kg_keys keys={0};int dirty=1,drag=-1;
    for(;;) {
        if(dirty) {
            draw(s);
            if(kg_client_present(&client,s,(struct kg_rect){0,0,s.width,s.height})<0)break;
            dirty=0;
        }
        struct pollfd p={client.fd,POLLIN,0};
        int n=poll(&p,1,playing>0?100:500);
        if(reap_tone())dirty=1;
        if(n==0 && refresh_levels())dirty=1;
        if(n<0 && errno==EINTR)continue;
        if(n<0 || (p.revents&(POLLERR|POLLNVAL)))break;
        struct kg_message m;int rc;
        while((rc=kg_client_event(&client,&m))>0) {
            if(m.type==KG_EVENT_CLOSE)goto done;
            if(m.type==KG_EVENT_CONFIGURE && kg_app_size(&s,m.c,m.d)==0)dirty=1;
            if(m.type==KG_EVENT_FOCUS && !m.a){memset(&keys,0,sizeof keys);drag=-1;}
            if(m.type==KG_EVENT_KEY && m.b) {
                int ch=kg_key_char(&keys,m.a,m.b);
                if(m.a==KINPUT_KEY_UP || m.a==KINPUT_KEY_DOWN)
                    select_device(m.a==KINPUT_KEY_UP?-1:1);
                else if(m.a==15)channel^=1;
                else if(m.a==KINPUT_KEY_LEFT || m.a==KINPUT_KEY_RIGHT)
                    change(kg_mixer_adjust(levels[selected],channel,m.a==KINPUT_KEY_LEFT?-5:5));
                else if(ch=='m' || ch=='M')mute();
                else if(ch=='t' || ch=='T')test_tone();
                else if(ch=='s' || ch=='S')select_source();
                else if(ch=='r' || ch=='R')(void)connect_mixer();
                dirty=1;
            } else if(m.type==KG_EVENT_KEY) {
                (void)kg_key_char(&keys,m.a,m.b);
            }
            if(m.type==KG_EVENT_POINTER) {
                if(m.d==1) {
                    if(m.c&1) {
                        if(m.b>=46 && m.b<76) {
                            if(m.a>=12 && m.a<116 && available[0])selected=0;
                            else if(m.a>=124 && m.a<228 && available[1])selected=1;
                            else if(m.a>=236 && m.a<340 && available[2])selected=2;
                        } else if(m.b>=196 && m.b<226 && m.a>=12 && m.a<116)mute();
                        else if(m.b>=196 && m.b<226 && m.a>=132 && m.a<264)test_tone();
                        else if(m.b>=234 && m.b<262 && m.a>=12 && m.a<264)select_source();
                        else for(int c=0;c<2;c++) {
                            struct kg_rect t=track(s,c);
                            if(m.b>=t.y && m.b<t.y+t.h && m.a>=t.x && m.a<t.x+t.w)drag=c;
                        }
                    } else drag=-1;
                }
                if(drag>=0 && (m.c&1)) {
                    struct kg_rect t=track(s,drag);
                    int x=m.a-t.x;if(x<0)x=0;if(x>t.w)x=t.w;
                    channel=drag;change(kg_mixer_set(levels[selected],drag,x*100/t.w));
                }
                dirty=1;
            }
        }
        if(rc<0 || (p.revents&POLLHUP))break;
    }
done:
    if(playing>0) {
        (void)kill(playing,SIGTERM);
        while(waitpid(playing,NULL,0)<0 && errno==EINTR){}
    }
    if(fd>=0)close(fd);
    kg_client_close(&client);free(s.pixels);return 0;
}
