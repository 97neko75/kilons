#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "syscall_internal.h"

static int tty_call(int fd,int code,long arg)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_TTY,fd,code,arg));
}

int tcgetwinsize(int fd,struct winsize *size) {return ioctl(fd,TIOCGWINSZ,size);}
int tcsetwinsize(int fd,const struct winsize *size) {return ioctl(fd,TIOCSWINSZ,size);}
int tcgetattr(int fd,struct termios *attr) {return tty_call(fd,KILONS_TCGET,(long)attr);}
int tcsetattr(int fd,int action,const struct termios *attr)
{
    if(action<TCSANOW || action>TCSAFLUSH){errno=EINVAL;return -1;}
    return tty_call(fd,KILONS_TCSET+action,(long)attr);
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
speed_t cfgetispeed(const struct termios *attr) {return attr->c_ispeed;}
speed_t cfgetospeed(const struct termios *attr) {return attr->c_ospeed;}
int cfsetispeed(struct termios *attr,speed_t speed)
{
    if(speed && speed!=B38400){errno=EINVAL;return -1;}
    attr->c_ispeed=speed?speed:attr->c_ospeed;
    return 0;
}
int cfsetospeed(struct termios *attr,speed_t speed)
{
    if(speed!=B38400){errno=EINVAL;return -1;}
    attr->c_ospeed=speed;return 0;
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
