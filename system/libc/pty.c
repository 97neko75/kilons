#include <pty.h>
#include <utmp.h>
#include <stdlib.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <string.h>

int posix_openpt(int flags) {
    if((flags&O_ACCMODE)!=O_RDWR){errno=EINVAL;return -1;}
    return open("/dev/ptmx",flags|O_NOCTTY);
}
int grantpt(int fd) {
    int id;
    return ioctl(fd,TIOCGPTN,&id);
}
int unlockpt(int fd) {
    int unlocked=0;
    return ioctl(fd,TIOCSPTLCK,&unlocked);
}
int ptsname_r(int fd,char *buf,size_t len) {
    int id;
    if(!buf)return EINVAL;
    if(ioctl(fd,TIOCGPTN,&id)<0)return errno;
    char digits[16];unsigned n=0;
    do {digits[n++]=(char)('0'+id%10);id/=10;}while(id && n<sizeof digits);
    static const char prefix[]="/dev/pts/";
    if(len<sizeof prefix+n)return ERANGE;
    memcpy(buf,prefix,sizeof prefix-1);
    size_t pos=sizeof prefix-1;
    while(n)buf[pos++]=digits[--n];
    buf[pos]=0;return 0;
}
char *ptsname(int fd) {
    static _Thread_local char name[32];
    int rc=ptsname_r(fd,name,sizeof name);
    if(rc){errno=rc;return NULL;}
    return name;
}
int openpty(int *master,int *slave,char *name,const struct termios *attr,const struct winsize *size) {
    if(!master || !slave){errno=EINVAL;return -1;}
    int m=posix_openpt(O_RDWR);
    if(m<0)return -1;
    char path[32];int rc=ptsname_r(m,path,sizeof path);
    if(rc || grantpt(m)<0 || unlockpt(m)<0) {
        int saved=rc?rc:errno;close(m);errno=saved;return -1;
    }
    int s=open(path,O_RDWR|O_NOCTTY);
    if(s<0){int saved=errno;close(m);errno=saved;return -1;}
    if((attr && tcsetattr(s,TCSANOW,attr)<0) ||
       (size && ioctl(s,TIOCSWINSZ,(void *)size)<0)) {
        int saved=errno;close(s);close(m);errno=saved;return -1;
    }
    if(name)strcpy(name,path);
    *master=m;*slave=s;return 0;
}
int login_tty(int fd) {
    if(getsid(0)!=(pid_t)getpid() && setsid()<0)return -1;
    if(ioctl(fd,TIOCSCTTY,0)<0)return -1;
    for(int i=0;i<3;i++)if(fd!=i && dup2(fd,i)<0)return -1;
    if(fd>2)close(fd);
    return 0;
}
int forkpty(int *master,char *name,const struct termios *attr,const struct winsize *size) {
    int m,s;
    if(!master){errno=EINVAL;return -1;}
    if(openpty(&m,&s,name,attr,size)<0)return -1;
    int pid=fork();
    if(pid==0) {
        close(m);
        if(login_tty(s)<0)_exit(1);
        return 0;
    }
    int saved=errno;close(s);
    if(pid<0){close(m);errno=saved;return -1;}
    *master=m;return pid;
}
