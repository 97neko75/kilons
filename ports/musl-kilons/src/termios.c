#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <bits/terminal.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "syscall_internal.h"

/* The console ABI predates musl. Translate fields and flag values explicitly;
 * passing a musl struct termios to the kernel corrupts control characters. */
struct native_termios {
    unsigned iflag,oflag,cflag,lflag,ispeed,ospeed;
    unsigned char cc[16];
};
struct flag_pair {unsigned musl,native;};
static const struct flag_pair input_flags[]={{IGNCR,1},{ICRNL,2},{INLCR,4},{ISTRIP,8}};
static const struct flag_pair local_flags[]={
    {ISIG,1},{ICANON,2},{ECHO,4},{ECHOE,8},{ECHOK,16},{ECHONL,32},{NOFLSH,64},{TOSTOP,128}
};
static const unsigned char control_indices[][2]={
    {VEOF,0},{VEOL,1},{VERASE,2},{VKILL,3},{VMIN,4},{VTIME,5},
    {VINTR,6},{VQUIT,7},{VSTART,8},{VSTOP,9},{VSUSP,10}
};
static unsigned translate_flags(unsigned value,const struct flag_pair *pairs,
                                size_t count,int to_native)
{
    unsigned result=0;
    for(size_t i=0;i<count;i++)
        if(value&(to_native?pairs[i].musl:pairs[i].native))
            result|=to_native?pairs[i].native:pairs[i].musl;
    return result;
}
#define TRANSLATE(value,table,direction) \
    translate_flags(value,table,sizeof(table)/sizeof((table)[0]),direction)

static int tty_call(int fd,int code,long arg)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_TTY,fd,code,arg));
}

int tcgetwinsize(int fd,struct winsize *size) {return ioctl(fd,TIOCGWINSZ,size);}
int tcsetwinsize(int fd,const struct winsize *size) {return ioctl(fd,TIOCSWINSZ,size);}
int tcgetattr(int fd,struct termios *attr)
{
    if(!attr){errno=EFAULT;return -1;}
    struct native_termios n;
    if(tty_call(fd,KILONS_TCGET,(long)&n)<0)return -1;
    memset(attr,0,sizeof *attr);
    attr->c_iflag=TRANSLATE(n.iflag,input_flags,0);
    attr->c_lflag=TRANSLATE(n.lflag,local_flags,0);
    attr->c_cflag=CS8|CREAD;
    attr->__c_ispeed=n.ispeed==38400?B38400:B0;
    attr->__c_ospeed=n.ospeed==38400?B38400:B0;
    for(size_t i=0;i<sizeof control_indices/sizeof control_indices[0];i++)
        attr->c_cc[control_indices[i][0]]=n.cc[control_indices[i][1]];
    return 0;
}
int tcsetattr(int fd,int action,const struct termios *attr)
{
    if(action<TCSANOW || action>TCSAFLUSH){errno=EINVAL;return -1;}
    if(!attr){errno=EFAULT;return -1;}
    unsigned iflags=TRANSLATE(attr->c_iflag,input_flags,1);
    unsigned lflags=TRANSLATE(attr->c_lflag,local_flags,1);
    if((attr->c_iflag&~TRANSLATE(iflags,input_flags,0)) ||
       (attr->c_lflag&~TRANSLATE(lflags,local_flags,0)) ||
       attr->c_oflag || attr->c_cflag!=(CS8|CREAD) ||
       attr->__c_ispeed!=B38400 || attr->__c_ospeed!=B38400) {
        errno=ENOTSUP;return -1;
    }
    struct native_termios n={.iflag=iflags,.lflag=lflags,.cflag=5,
                             .ispeed=38400,.ospeed=38400};
    for(size_t i=0;i<sizeof control_indices/sizeof control_indices[0];i++)
        n.cc[control_indices[i][1]]=attr->c_cc[control_indices[i][0]];
    return tty_call(fd,KILONS_TCSET+action,(long)&n);
}
int tcdrain(int fd) {return tty_call(fd,KILONS_TCDRAIN,0);}
int tcflush(int fd,int queue)
{
    if(queue<TCIFLUSH || queue>TCIOFLUSH){errno=EINVAL;return -1;}
    return tty_call(fd,KILONS_TCFLUSH+queue,0);
}
pid_t tcgetpgrp(int fd) {return (pid_t)tty_call(fd,KILONS_TCGETPGRP,0);}
int tcsetpgrp(int fd,pid_t group) {
    if(group<=0){errno=EINVAL;return -1;}
    return tty_call(fd,KILONS_TCSETPGRP,(long)group);
}
pid_t tcgetsid(int fd) {return (pid_t)tty_call(fd,KILONS_TCGETSID,0);}
speed_t cfgetispeed(const struct termios *attr) {return attr->__c_ispeed;}
speed_t cfgetospeed(const struct termios *attr) {return attr->__c_ospeed;}
int cfsetispeed(struct termios *attr,speed_t speed)
{
    if(speed && speed!=B38400){errno=EINVAL;return -1;}
    attr->__c_ispeed=speed?speed:attr->__c_ospeed;
    return 0;
}
int cfsetospeed(struct termios *attr,speed_t speed)
{
    if(speed!=B38400){errno=EINVAL;return -1;}
    attr->__c_ospeed=speed;return 0;
}

int ttyname_r(int fd,char *buf,size_t len) {
    int saved=errno;
    char name[KILONS_TTYNAME_MAX];
    if(!buf)return EINVAL;
    if(tty_call(fd,KILONS_TTYNAME,(long)name)<0) {
        int error=errno;errno=saved;return error==EBADF?EBADF:ENOTTY;
    }
    size_t n=strlen(name)+1;
    if(n>len){errno=saved;return ERANGE;}
    memcpy(buf,name,n);errno=saved;return 0;
}
char *ttyname(int fd) {
    static _Thread_local char name[64];
    int rc=ttyname_r(fd,name,sizeof name);
    if(rc){errno=rc;return NULL;}return name;
}
