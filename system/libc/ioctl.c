#include <sys/ioctl.h>
#include <sys/fb.h>
#include <errno.h>
#include <stdarg.h>
#include "syscall_internal.h"
int ioctl(int fd,unsigned long request,...) {
    if(request!=FBIOGET_VSCREENINFO && request!=FBIOGET_FSCREENINFO){errno=ENOTTY;return -1;}
    va_list ap;va_start(ap,request);void *arg=va_arg(ap,void *);va_end(ap);
    return (int)k_posix_result(k_syscall3(16,fd,(long)request,(long)arg));
}
