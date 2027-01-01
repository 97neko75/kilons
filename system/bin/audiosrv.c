/* PCM playback service. Each instance owns one OSS output device. */
#include "../audio/service.h"
#include <sys/ioctl.h>
#include <sys/soundcard.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

struct peer {
    int fd,stream,ready,closing;
    unsigned char in[KA_WIRE_SIZE],out[KA_WIRE_SIZE];
    size_t received,sent;
};
static struct ka_mixer mixer;
static struct peer peers[KA_STREAMS+4];
static volatile sig_atomic_t stopping;
static void stop(int sig){(void)sig;stopping=1;}
static unsigned active(void) {
    unsigned n=0;for(unsigned i=0;i<KA_STREAMS;i++)n+=!!mixer.streams[i].active;return n;
}
static void drop(struct peer *p,int end) {
    if(p->fd>=0)close(p->fd);
    if(p->stream>=0) {
        if(end)ka_stream_end(&mixer.streams[p->stream]);
        else ka_stream_close(&mixer,(unsigned)p->stream);
    }
    *p=(struct peer){.fd=-1,.stream=-1};
}
static void request(struct peer *p) {
    unsigned err=0,op=ka_get(p->in+4),arg=ka_get(p->in+8);
    if(memcmp(p->in,"KAS1",4) || ka_get(p->in+12))err=EINVAL;
    else if(op==KA_PLAY) {
        if(arg>KA_GAIN_MAX)err=EINVAL;
        else if((p->stream=ka_stream_open(&mixer,arg))<0)err=ENOSPC;
    } else if(op==KA_MASTER) {
        if(arg>KA_GAIN_MAX)err=EINVAL;else mixer.master=arg;
    } else if(op!=KA_STATUS || arg)err=EINVAL;
    p->closing=err || op!=KA_PLAY;
    ka_message(p->out,KA_REPLY,err,(active()<<16)|mixer.master);
    p->ready=1;
}
static void read_peer(struct peer *p) {
    if(!p->ready) {
        ssize_t n=read(p->fd,p->in+p->received,sizeof p->in-p->received);
        if(n>0){p->received+=(size_t)n;if(p->received==sizeof p->in)request(p);}
        else if(!n || (errno!=EAGAIN && errno!=EINTR))drop(p,0);
    } else if(!p->closing && p->sent==sizeof p->out && p->stream>=0) {
        unsigned char buf[4096];struct ka_stream *s=&mixer.streams[p->stream];
        size_t room=ka_stream_space(s);if(room>sizeof buf)room=sizeof buf;
        if(!room)return;
        ssize_t n=read(p->fd,buf,room);
        if(n>0)ka_stream_push(s,buf,(size_t)n);
        else if(!n)drop(p,1);
        else if(errno!=EAGAIN && errno!=EINTR)drop(p,1);
    }
}
static void write_peer(struct peer *p) {
    if(!p->ready || p->sent==sizeof p->out)return;
    ssize_t n=write(p->fd,p->out+p->sent,sizeof p->out-p->sent);
    if(n>0) {
        p->sent+=(size_t)n;
        if(p->sent==sizeof p->out && p->closing)drop(p,0);
    } else if(!n || (errno!=EAGAIN && errno!=EINTR))drop(p,0);
}
static int open_device(const char *path) {
    int fd=open(path,O_WRONLY|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return -1;
#ifdef KILONS_AUDIO_TEST
    return fd;
#else
    int fmt=AFMT_S16_LE,ch=2,rate=KA_RATE;
    if(ioctl(fd,SNDCTL_DSP_SETFMT,&fmt)<0 || ioctl(fd,SNDCTL_DSP_CHANNELS,&ch)<0 ||
       ioctl(fd,SNDCTL_DSP_SPEED,&rate)<0 || fmt!=AFMT_S16_LE || ch!=2 || rate!=KA_RATE) {
        int e=errno?errno:ENOTSUP;close(fd);errno=e;return -1;
    }
    return fd;
#endif
}
int main(int argc,char **argv) {
    const char *device="/dev/dsp",*path=KA_SOCKET;
    for(int i=1;i<argc;i++) {
        if(!strcmp(argv[i],"-d") && i+1<argc)device=argv[++i];
        else if(!strcmp(argv[i],"-s") && i+1<argc)path=argv[++i];
        else {fprintf(stderr,"usage: audiosrv [-d DEVICE] [-s SOCKET]\n");return 2;}
    }
    struct sockaddr_un a={0};a.sun_family=AF_UNIX;
    if(strlen(path)>=sizeof a.sun_path){fprintf(stderr,"audiosrv: socket path too long\n");return 2;}
    strcpy(a.sun_path,path);
    int out=open_device(device);
    if(out<0){perror(device);return 1;}
    int listener=socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(listener<0){perror("audiosrv socket");close(out);return 1;}
    mode_t old=umask(0077);
    int rc=bind(listener,(struct sockaddr *)&a,sizeof a);int err=errno;umask(old);errno=err;
    if(rc<0){perror("audiosrv bind");close(listener);close(out);return 1;}
    if(listen(listener,KA_STREAMS+4)<0){perror("audiosrv listen");unlink(path);close(listener);close(out);return 1;}
    struct sigaction sa={0};sa.sa_handler=stop;sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);signal(SIGPIPE,SIG_IGN);
    ka_mix_init(&mixer);
    for(unsigned i=0;i<sizeof peers/sizeof peers[0];i++)peers[i]=(struct peer){.fd=-1,.stream=-1};
    unsigned char block[KA_BLOCK_FRAMES*KA_FRAME];size_t used=0,pos=0;
    rc=0;
    while(!stopping) {
        if(pos==used){pos=0;used=ka_mix_render(&mixer,block,KA_BLOCK_FRAMES)*KA_FRAME;}
        enum { N=KA_STREAMS+4 };
        struct pollfd f[N+2];f[0]=(struct pollfd){listener,POLLIN,0};
        f[1]=(struct pollfd){used>pos?out:-1,POLLOUT,0};
        for(unsigned i=0;i<N;i++) {
            struct peer *p=&peers[i];short ev=0;
            if(p->fd>=0) {
                if(!p->ready)ev=POLLIN;
                else if(p->sent<sizeof p->out)ev=POLLOUT;
                else if(!p->closing && p->stream>=0 && ka_stream_space(&mixer.streams[p->stream]))ev=POLLIN;
            }
            f[i+2]=(struct pollfd){ev?p->fd:-1,ev,0};
        }
        int n=poll(f,N+2,-1);
        if(n<0){if(errno==EINTR)continue;perror("audiosrv poll");rc=1;break;}
        if(f[0].revents&POLLIN) {
            int fd=accept4(listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
            if(fd>=0) {
                unsigned i=0;while(i<N && peers[i].fd>=0)i++;
                if(i==N)close(fd);else peers[i]=(struct peer){.fd=fd,.stream=-1};
            }
        }
        if(f[1].revents&(POLLERR|POLLHUP|POLLNVAL)){rc=1;break;}
        if(f[1].revents&POLLOUT) {
            ssize_t w=write(out,block+pos,used-pos);
            if(w>0)pos+=(size_t)w;
            else if(w<0 && errno!=EINTR && errno!=EAGAIN){perror("audiosrv output");rc=1;break;}
        }
        for(unsigned i=0;i<N;i++) {
            struct peer *p=&peers[i];short ev=f[i+2].revents;
            if(p->fd<0 || p->fd!=f[i+2].fd)continue;
            if(ev&(POLLERR|POLLNVAL)){drop(p,1);continue;}
            if(ev&POLLIN)read_peer(p);
            if(p->fd>=0 && (ev&POLLOUT))write_peer(p);
            if(p->fd>=0 && (ev&POLLHUP) && !(ev&POLLIN))drop(p,1);
        }
    }
    for(unsigned i=0;i<sizeof peers/sizeof peers[0];i++)if(peers[i].fd>=0)drop(&peers[i],0);
    close(listener);unlink(path);close(out);return rc;
}
