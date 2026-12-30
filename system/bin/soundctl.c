/* Inspect or change the AC'97 OSS mixer from the shell. */
#include <sys/soundcard.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

static int level(const char *s,int *value) {
    char *end=NULL;
    if(!s || !*s || *s=='-' || *s=='+')return -1;
    errno=0;long l=strtol(s,&end,10);
    if(errno || l<0 || l>100)return -1;
    long r=l;
    if(*end==',') {
        const char *next=end+1;
        if(!*next || *next=='-' || *next=='+')return -1;
        r=strtol(next,&end,10);
        if(errno || r<0 || r>100)return -1;
    }
    if(*end)return -1;
    *value=(int)l|((int)r<<8);return 0;
}
static int show(int fd) {
    int mask=0,source=0;
    if(ioctl(fd,SOUND_MIXER_READ_DEVMASK,&mask)<0)return -1;
    const unsigned long requests[]={SOUND_MIXER_READ_VOLUME,SOUND_MIXER_READ_PCM,SOUND_MIXER_READ_RECLEV};
    const int bits[]={SOUND_MASK_VOLUME,SOUND_MASK_PCM,SOUND_MASK_RECLEV};
    const char *names[]={"master","pcm","record"};
    for(unsigned i=0;i<3;i++)if(mask&bits[i]) {
        int v=0;
        if(ioctl(fd,requests[i],&v)<0)return -1;
        printf("%s %d,%d\n",names[i],v&255,(v>>8)&255);
    }
    if(ioctl(fd,SOUND_MIXER_READ_RECSRC,&source)<0)return -1;
    printf("source %s\n",source==SOUND_MASK_MIC?"mic":source==SOUND_MASK_LINE?"line":"unknown");
    return 0;
}
int main(int argc,char **argv) {
    unsigned long request=0;int value=0;
    if(argc==1 || (argc==2 && !strcmp(argv[1],"status"))) {}
    else if(argc==3) {
        if(!strcmp(argv[1],"master"))request=SOUND_MIXER_WRITE_VOLUME;
        else if(!strcmp(argv[1],"pcm"))request=SOUND_MIXER_WRITE_PCM;
        else if(!strcmp(argv[1],"record"))request=SOUND_MIXER_WRITE_RECLEV;
        else if(!strcmp(argv[1],"source")) {
            request=SOUND_MIXER_WRITE_RECSRC;
            if(!strcmp(argv[2],"mic"))value=SOUND_MASK_MIC;
            else if(!strcmp(argv[2],"line"))value=SOUND_MASK_LINE;
            else goto usage;
        } else goto usage;
        if(request!=SOUND_MIXER_WRITE_RECSRC && level(argv[2],&value)<0)goto usage;
    } else goto usage;
    int fd=open("/dev/mixer",request?O_RDWR:O_RDONLY);
    if(fd<0){perror("soundctl /dev/mixer");return 1;}
    int rc=request?ioctl(fd,request,&value):show(fd);
    if(rc<0)perror("soundctl");
    if(close(fd)<0)rc=-1;
    return rc<0?1:0;
usage:
    fprintf(stderr,"usage: soundctl [status | master L[,R] | pcm L[,R] | record L[,R] | source mic|line]\n");
    return 2;
}
