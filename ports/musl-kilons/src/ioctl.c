#include <sys/ioctl.h>
#include <devctl.h>
#include <fcntl.h>
#include <sys/fb.h>
#include <sys/virtio_gpu.h>
#include "../../../include/sys/soundcard.h"
#include <errno.h>
#include <stdarg.h>
#include <time.h>
#include "syscall_internal.h"

/* The supported requests have fixed argument sizes. Return error numbers
 * directly, preserving errno as required by the POSIX interface. */
int posix_devctl(int fd,int command,void *restrict data,size_t length,
                 int *restrict info)
{
    int saved=errno,result=0;
    size_t required=0;
    unsigned long request=(unsigned int)command;
    if(fcntl(fd,F_GETFD)<0)result=errno;
    else if(request==TIOCGWINSZ || request==TIOCSWINSZ)required=sizeof(struct winsize);
    else if(request==TIOCGPTN || request==TIOCSPTLCK || request==TIOCGPTLCK)required=sizeof(int);
    else result=ENOTSUP;
    if(!result && length<required)result=EINVAL;
    if(!result && !data)result=EFAULT;
    if(!result && ioctl(fd,request,data)<0)result=errno;
    if(!result && info)*info=0;
    errno=saved;
    return result;
}
int ioctl(int fd,unsigned long request,...) {
    if(request!=KILONS_BLKGETSIZE64 && request!=KILONS_BLKGETIDENTITY && request!=KILONS_BLKINSTALLCLAIM && request!=KILONS_BLKINSTALLRECOVER && request!=KILONS_BLKINSTALLOVERWRITE &&
       request!=FBIOGET_VSCREENINFO && request!=FBIOGET_FSCREENINFO &&
       request!=TIOCGPTN && request!=TIOCSPTLCK && request!=TIOCGPTLCK &&
       !kilons_sound_ioctl_kind(request) && !kgpu_ioctl_size(request) &&
       request!=TIOCGWINSZ && request!=TIOCSWINSZ && request!=TIOCSCTTY && request!=FIONREAD && request!=TIOCNOTTY){errno=ENOTTY;return -1;}
    if(request==SNDCTL_DSP_SYNC) {
        for(;;) {
            int rc=(int)k_posix_result(k_syscall3(16,fd,(long)request,0));
            if(rc==0 || errno!=EAGAIN)return rc;
            struct timespec delay={0,5000000};
            if(nanosleep(&delay,NULL)<0)return -1;
        }
    }
    if(request==KILONS_BLKINSTALLCLAIM || request==KILONS_BLKINSTALLRECOVER || request==KILONS_BLKINSTALLOVERWRITE || request==TIOCSCTTY || request==TIOCNOTTY || kilons_sound_ioctl_kind(request)==1)
        return (int)k_posix_result(k_syscall3(16,fd,(long)request,0));
    va_list ap;va_start(ap,request);void *arg=va_arg(ap,void *);va_end(ap);
    return (int)k_posix_result(k_syscall3(16,fd,(long)request,(long)arg));
}
