/* Launch Xwayland without exposing a TCP listener. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "xwayland_session.h"
#include "wayland_server.h"
#include <sys/socket.h>
#include <sys/random.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>

struct kxwl_session {
    struct kxwm *wm;
    struct kwl_server *server;
    pid_t pid;
    char socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    char authority[256];
};
static int write_all(int fd,const void *data,size_t n) {
    const unsigned char *p=data;
    while(n) {
        ssize_t k=write(fd,p,n);
        if(k<0 && errno==EINTR)continue;
        if(k<=0)return -1;
        p+=k;n-=(size_t)k;
    }
    return 0;
}
static int read_cookie(const char *path,unsigned char cookie[16]) {
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0)return -1;
    struct stat st;
    if(fstat(fd,&st)<0 || !S_ISREG(st.st_mode) || st.st_uid!=getuid() ||
       (st.st_mode&077) || st.st_size!=16) {
        close(fd);errno=EACCES;return -1;
    }
    size_t off=0;
    while(off<16) {
        ssize_t n=read(fd,cookie+off,16-off);
        if(n<0 && errno==EINTR)continue;
        if(n<=0){close(fd);errno=EIO;return -1;}
        off+=(size_t)n;
    }
    close(fd);return 0;
}
/* Xauthority uses big-endian 16-bit lengths. FamilyWild permits local
 * clients to match the entry independent of the host name. */
static int write_field(int fd,const void *data,unsigned n) {
    unsigned char len[2]={(unsigned char)(n>>8),(unsigned char)n};
    return write_all(fd,len,2)<0 || (n && write_all(fd,data,n)<0)?-1:0;
}
static int make_authority(const char *path,const char *number,const unsigned char cookie[16]) {
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
    if(fd<0)return -1;
    const unsigned char family[2]={255,255};
    static const char name[]="MIT-MAGIC-COOKIE-1";
    int rc=write_all(fd,family,2)<0 || write_field(fd,NULL,0)<0 ||
        write_field(fd,number,(unsigned)strlen(number))<0 ||
        write_field(fd,name,sizeof name-1)<0 || write_field(fd,cookie,16)<0;
    int saved=errno;
    if(close(fd)<0 && !rc){rc=1;saved=errno;}
    if(rc){unlink(path);errno=saved;return -1;}
    return 0;
}
static int private_directory(const char *path) {
    struct stat st;
    return lstat(path,&st)==0 && S_ISDIR(st.st_mode) && st.st_uid==getuid() && !(st.st_mode&077);
}
static int listen_socket(char *path,size_t size,const char *number) {
    const char *dir="/tmp/.X11-unix";
    struct stat st;
    if(mkdir(dir,01777)<0 && errno!=EEXIST)return -1;
    if(lstat(dir,&st)<0 || !S_ISDIR(st.st_mode) ||
       (!(st.st_mode&01000) && st.st_uid!=getuid())){errno=EACCES;return -1;}
    int len=snprintf(path,size,"%s/X%s",dir,number);
    if(len<0 || (size_t)len>=size){errno=ENAMETOOLONG;return -1;}
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    struct sockaddr_un addr={0};addr.sun_family=AF_UNIX;
    memcpy(addr.sun_path,path,(size_t)len+1);
    mode_t mask=umask(0077);
    int rc=bind(fd,(struct sockaddr *)&addr,sizeof addr),saved=errno;
    umask(mask);
    if(rc<0){close(fd);errno=saved;return -1;}
    if(listen(fd,16)<0){saved=errno;close(fd);unlink(path);errno=saved;return -1;}
    return fd;
}
static void close_pair(int fds[2]) {
    if(fds[0]>=0)close(fds[0]);
    if(fds[1]>=0)close(fds[1]);
}
struct kxwl_session *kxwl_start(struct kwl_server *server,const char *exe,
    const char *cookie_file,const char *runtime,unsigned display) {
    unsigned char cookie[16]={0};
    int way[2]={-1,-1},wm[2]={-1,-1},listener=-1,owns_socket=0,owns_auth=0;
    char number[4],display_name[6],way_fd[24],wm_fd[24],listen_fd[24];
    if(!server || !exe || !runtime || display>99 ||
       !private_directory(runtime)){errno=EINVAL;return NULL;}
    if(cookie_file) {
        if(read_cookie(cookie_file,cookie)<0)return NULL;
    } else {
        size_t off=0;
        while(off<sizeof cookie) {
            ssize_t n=getrandom(cookie+off,sizeof cookie-off,0);
            if(n<0 && errno==EINTR)continue;
            if(n<=0){memset(cookie,0,sizeof cookie);return NULL;}
            off+=(size_t)n;
        }
    }
    struct kxwl_session *s=calloc(1,sizeof *s);
    if(!s)return NULL;
    s->pid=-1;s->server=server;
    snprintf(number,sizeof number,"%u",display);
    snprintf(display_name,sizeof display_name,":%s",number);
    int n=snprintf(s->authority,sizeof s->authority,"%s/Xauthority-%s",runtime,number);
    if(n<0 || (size_t)n>=sizeof s->authority){errno=ENAMETOOLONG;goto fail;}
    if(make_authority(s->authority,number,cookie)<0)goto fail;
    owns_auth=1;
    listener=listen_socket(s->socket_path,sizeof s->socket_path,number);
    if(listener<0)goto fail;
    owns_socket=1;
    if(socketpair(AF_UNIX,SOCK_STREAM,0,way)<0 ||
       socketpair(AF_UNIX,SOCK_STREAM,0,wm)<0)goto fail;
    snprintf(way_fd,sizeof way_fd,"%d",way[1]);
    snprintf(wm_fd,sizeof wm_fd,"%d",wm[1]);
    snprintf(listen_fd,sizeof listen_fd,"%d",listener);
    s->pid=fork();
    if(s->pid<0)goto fail;
    if(!s->pid) {
        close(way[0]);close(wm[0]);
        /* The listening socket is close-on-exec in the parent. */
        if(fcntl(listener,F_SETFD,0)<0)_exit(127);
        if(setenv("WAYLAND_SOCKET",way_fd,1)<0 ||
           setenv("DISPLAY",display_name,1)<0 ||
           setenv("XAUTHORITY",s->authority,1)<0)_exit(127);
        char *args[]={(char *)exe,display_name,"-rootless","-shm","-noreset",
            "-nolisten","tcp","-auth",s->authority,"-wm",wm_fd,"-listenfd",listen_fd,NULL};
        execv(exe,args);
        fprintf(stderr,"kdesktop: cannot execute Xwayland (errno %d)\n",errno);
        _exit(127);
    }
    close(way[1]);way[1]=-1;close(wm[1]);wm[1]=-1;
    close(listener);listener=-1;
    s->wm=kxwm_create(server,wm[0],cookie,sizeof cookie);
    if(!s->wm)goto fail;
    wm[0]=-1;
    if(kwl_server_add_xwayland_client(server,way[0])<0)goto fail;
    way[0]=-1;
    if(setenv("DISPLAY",display_name,1)<0 || setenv("XAUTHORITY",s->authority,1)<0) {
        kwl_server_remove_xwayland_client(server);goto fail;
    }
    memset(cookie,0,sizeof cookie);
    return s;
fail: {
    int saved=errno;
    if(s->pid>0){kill(s->pid,SIGTERM);while(waitpid(s->pid,NULL,0)<0 && errno==EINTR){}}
    if(s->wm)kxwm_destroy(s->wm);
    close_pair(way);close_pair(wm);if(listener>=0)close(listener);
    if(owns_socket)unlink(s->socket_path);
    if(owns_auth)unlink(s->authority);
    memset(cookie,0,sizeof cookie);free(s);errno=saved;return NULL;
}}
struct kxwm *kxwl_wm(struct kxwl_session *s) {return s?s->wm:NULL;}
pid_t kxwl_pid(const struct kxwl_session *s) {return s?s->pid:-1;}
void kxwl_stop(struct kxwl_session *s) {
    if(!s)return;
    if(s->pid>0) {
        int status;
        pid_t r;
        do r=waitpid(s->pid,&status,WNOHANG); while(r<0 && errno==EINTR);
        if(!r) {kill(s->pid,SIGTERM);while(waitpid(s->pid,NULL,0)<0 && errno==EINTR){}}
    }
    kxwm_destroy(s->wm);
    kwl_server_remove_xwayland_client(s->server);
    const char *auth=getenv("XAUTHORITY");
    if(auth && !strcmp(auth,s->authority)) {unsetenv("XAUTHORITY");unsetenv("DISPLAY");}
    if(s->socket_path[0])unlink(s->socket_path);
    if(s->authority[0])unlink(s->authority);
    free(s);
}
