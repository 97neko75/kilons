/* Host-only OSS device stub for exercising the graphical mixer. */
#include <sys/soundcard.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int __real_open(const char *,int,...);
static int device=-1,volume=75|(75<<8),pcm=75|(75<<8),record=75|(75<<8),source=SOUND_MASK_MIC;
int __wrap_open(const char *path,int flags,...) {
    if(!strcmp(path,"/dev/mixer")) {
        const char *p=getenv("KILONS_TEST_MIXER");
        if(!p)return -1;
        return device=__real_open(p,O_RDWR|O_CREAT,0600);
    }
    if(flags&O_CREAT) {
        va_list ap;va_start(ap,flags);int mode=va_arg(ap,int);va_end(ap);
        return __real_open(path,flags,mode);
    }
    return __real_open(path,flags);
}
int __wrap_ioctl(int fd,unsigned long request,...) {
    if(fd!=device)return -1;
    va_list ap;va_start(ap,request);int *value=va_arg(ap,int *);va_end(ap);
    int updated;
    switch(request) {
    case SOUND_MIXER_READ_DEVMASK:*value=SOUND_MASK_VOLUME|SOUND_MASK_PCM|SOUND_MASK_RECLEV;return 0;
    case SOUND_MIXER_READ_VOLUME:*value=volume;return 0;
    case SOUND_MIXER_READ_PCM:*value=pcm;return 0;
    case SOUND_MIXER_READ_RECLEV:*value=record;return 0;
    case SOUND_MIXER_READ_RECMASK:*value=SOUND_MASK_MIC|SOUND_MASK_LINE;return 0;
    case SOUND_MIXER_READ_RECSRC:*value=source;return 0;
    case SOUND_MIXER_WRITE_VOLUME:updated=volume=*value;break;
    case SOUND_MIXER_WRITE_PCM:updated=pcm=*value;break;
    case SOUND_MIXER_WRITE_RECLEV:updated=record=*value;break;
    case SOUND_MIXER_WRITE_RECSRC:updated=source=*value;break;
    default:return -1;
    }
    (void)lseek(fd,0,SEEK_SET);
    return write(fd,&updated,sizeof updated)==sizeof updated?0:-1;
}
