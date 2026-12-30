/* Exercise the production Unix-socket D-Bus transport inside kilons. */
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int transfer(int fd,void *buf,size_t size,int writing) {
    unsigned char *p=buf;
    while(size) {
        struct pollfd event={fd,writing?POLLOUT:POLLIN,0};
        int ready=poll(&event,1,3000);
        if(ready<0 && errno==EINTR)continue;
        if(ready<=0 || !(event.revents&(writing?POLLOUT:POLLIN)))return -1;
        ssize_t n=writing?write(fd,p,size):read(fd,p,size);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)return -1;
        p+=n;size-=(size_t)n;
    }
    return 0;
}
static void put32(unsigned char *p,uint32_t n) {
    for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(i*8));
}
static uint32_t get32(const unsigned char *p) {
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static size_t field(unsigned char *b,size_t pos,unsigned code,char type,const char *value) {
    while(pos&7)b[pos++]=0;
    b[pos++]=(unsigned char)code;b[pos++]=1;b[pos++]=(unsigned char)type;b[pos++]=0;
    while(pos&3)b[pos++]=0;
    size_t n=strlen(value);put32(b+pos,(uint32_t)n);pos+=4;
    memcpy(b+pos,value,n+1);return pos+n+1;
}
static int call(int fd,const char *member,unsigned serial,char *value,size_t capacity) {
    unsigned char b[4096]={ 'l',1,0,1 };
    put32(b+8,serial);
    size_t pos=field(b,16,1,'o',"/org/freedesktop/DBus");
    pos=field(b,pos,2,'s',"org.freedesktop.DBus");
    pos=field(b,pos,3,'s',member);
    pos=field(b,pos,6,'s',"org.freedesktop.DBus");
    put32(b+12,(uint32_t)(pos-16));
    while(pos&7)b[pos++]=0;
    if(transfer(fd,b,pos,1)<0)return -1;
    for(unsigned attempt=0;attempt<32;attempt++) {
        if(transfer(fd,b,16,0)<0 || b[0]!='l')return -1;
        unsigned type=b[1];
        uint32_t body=get32(b+4),header=get32(b+12);
        if(header>sizeof b-24 || body>sizeof b-24-header)return -1;
        size_t padded=((size_t)header+7)&~(size_t)7;
        if(padded+body>sizeof b || transfer(fd,b,padded+body,0)<0)return -1;
        if(type==4)continue; /* NameAcquired and other signals may precede a reply. */
        if(type!=2 || body<5)return -1;
        uint32_t n=get32(b+padded);
        if(n>=capacity || n>body-5 || b[padded+4+n])return -1;
        memcpy(value,b+padded+4,n+1);return 0;
    }
    return -1;
}
int main(void) {
    int pair[2],fd=-1,rc=1;pid_t child=-1;
    char path[108],auth[100],reply[100],value[100];
    if(socketpair(AF_UNIX,SOCK_STREAM,0,pair)<0)return 1;
    struct ucred cred={0};socklen_t length=sizeof cred;
    if(getsockopt(pair[0],SOL_SOCKET,SO_PEERCRED,&cred,&length)<0 ||
       length!=sizeof cred || cred.pid!=getpid() || cred.uid!=getuid()) {
        close(pair[0]);close(pair[1]);return 1;
    }
    close(pair[0]);close(pair[1]);
    snprintf(path,sizeof path,"/tmp/buscheck-%d",getpid());
    child=fork();
    if(child==0) {char *args[]={"/bin/kbus",path,NULL};execv(args[0],args);_exit(127);}
    if(child<0)goto done;
    struct sockaddr_un addr={0};addr.sun_family=AF_UNIX;strcpy(addr.sun_path,path);
    for(unsigned i=0;i<200;i++) {
        fd=socket(AF_UNIX,SOCK_STREAM,0);
        if(fd<0)goto done;
        if(connect(fd,(struct sockaddr *)&addr,sizeof addr)==0)break;
        close(fd);fd=-1;
        struct timespec delay={0,10000000};nanosleep(&delay,NULL);
    }
    if(fd<0)goto done;
    length=sizeof cred;
    if(getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&cred,&length)<0 ||
       length!=sizeof cred || cred.pid!=child || cred.uid!=getuid())goto done;
    char uid[32];snprintf(uid,sizeof uid,"%u",getuid());
    const char digits[]="0123456789abcdef";
    size_t pos=0;auth[pos++]=0;memcpy(auth+pos,"AUTH EXTERNAL ",14);pos+=14;
    for(size_t i=0;uid[i];i++){unsigned char c=(unsigned char)uid[i];auth[pos++]=digits[c>>4];auth[pos++]=digits[c&15];}
    auth[pos++]='\r';auth[pos++]='\n';
    if(transfer(fd,auth,pos,1)<0)goto done;
    pos=0;
    while(pos+1<sizeof reply) {
        if(transfer(fd,reply+pos,1,0)<0)goto done;
        if(++pos>=2 && reply[pos-2]=='\r' && reply[pos-1]=='\n')break;
    }
    reply[pos]=0;
    if(strncmp(reply,"OK ",3) || transfer(fd,"BEGIN\r\n",7,1)<0 ||
       call(fd,"Hello",1,value,sizeof value)<0 || value[0]!=':' ||
       call(fd,"GetId",2,value,sizeof value)<0 || strlen(value)!=32)goto done;
    rc=0;
done:
    if(fd>=0)close(fd);
    if(child>0){kill(child,SIGTERM);while(waitpid(child,NULL,0)<0 && errno==EINTR){}}
    unlink(path);
    puts(rc?"buscheck: FAIL":"buscheck: Unix credentials, D-Bus authentication and calls PASS");
    return rc;
}
