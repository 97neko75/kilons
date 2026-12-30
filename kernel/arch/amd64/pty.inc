/* Pseudoterminals. Descriptor aliases retain the same endpoint. Queues and
 * line discipline are private to each pair, on the single-CPU dispatcher. */
#include "../../../include/pty_abi.h"
#define PTY_COUNT 64
#define PTY_BASE (-2000)
#define PTY_QUEUE 4096U
struct pty_queue { unsigned head,count;unsigned char data[PTY_QUEUE]; };
struct pty_pair {
    unsigned refs[2],flags[2],line_count,record_head,record_count;
    unsigned short records[256];
    unsigned char line[KILONS_MAX_CANON];
    bool used,locked,opened;
    uint32_t session,foreground;
    struct termios attr;
    struct kilons_winsize size;
    struct pty_queue input,output;
};
static struct pty_pair ptys[PTY_COUNT];
static struct pty_pair *pty_for(int backend,unsigned *side) {
    if(backend>PTY_BASE || backend<=PTY_BASE-2*PTY_COUNT)return NULL;
    unsigned n=(unsigned)(PTY_BASE-backend);
    if(side)*side=n&1U;
    return &ptys[n/2U];
}
static void pty_ref(int backend) {
    unsigned side;struct pty_pair *p=pty_for(backend,&side);
    if(p)p->refs[side]++;
}
static void pty_unref(int backend) {
    unsigned side;struct pty_pair *p=pty_for(backend,&side);
    if(!p)return;
    if(p->refs[side])p->refs[side]--;
    if(!p->refs[0] && !p->refs[1])p->used=false;
}
static void pq_put(struct pty_queue *q,unsigned char c) {
    q->data[(q->head+q->count)%PTY_QUEUE]=c;q->count++;
}
static unsigned char pq_get(struct pty_queue *q) {
    unsigned char c=q->data[q->head];q->head=(q->head+1)%PTY_QUEUE;q->count--;return c;
}
static int pty_open_path(const char *path,unsigned mode,unsigned flags) {
    unsigned id=0,side=0;
    if(path[0]=='/' && path[1]=='d' && path[2]=='e' && path[3]=='v' && path[4]=='/' &&
       path[5]=='p' && path[6]=='t' && path[7]=='m' && path[8]=='x' && !path[9]) {
        for(id=0;id<PTY_COUNT && ptys[id].used;id++){}
        if(id==PTY_COUNT)return -K_ENOSPC;
        struct pty_pair *p=&ptys[id];
        *p=(struct pty_pair){0};
        p->used=true;p->locked=true;
        p->attr=tty;
        p->size=(struct kilons_winsize){24,80,0,0};
    } else {
        const char prefix[]="/dev/pts/";
        unsigned i=0;
        while(prefix[i] && path[i]==prefix[i])i++;
        if(prefix[i] || !path[i])return -1; /* not a PTY path */
        for(;path[i];i++) {
            if(path[i]<'0' || path[i]>'9' || id>=PTY_COUNT)return -2;
            id=id*10U+(unsigned)(path[i]-'0');
        }
        if(id>=PTY_COUNT || !ptys[id].used || !ptys[id].refs[0])return -K_ENOENT;
        if(ptys[id].locked)return -K_EACCES;
        side=1;ptys[id].opened=true;
        uint32_t pid=process_thread_group(task_pid);
        int sid=process_group_id(pid,0,true),group=process_group_id(pid,0,false);
        if(!(flags&O_NOCTTY) && sid==(int)pid && !ptys[id].session && group>0) {
            ptys[id].session=(uint32_t)sid;ptys[id].foreground=(uint32_t)group;
        }
    }
    int fd=find_free_fd(0);
    if(fd<0){if(!side)ptys[id].used=false;return fd;}
    int backend=PTY_BASE-(int)(id*2U+side);
    pty_ref(backend);
    ptys[id].flags[side]=flags&O_NONBLOCK;
    task_fds[fd]=(struct task_fd){backend,mode,1};
    active_io->fd_flags[fd]=descriptor_flags(flags);
    return fd;
}
static bool pty_path(const char *path) {
    const char *a="/dev/ptmx",*b="/dev/pts/";
    unsigned i=0;while(a[i] && a[i]==path[i])i++;
    if(!a[i] && !path[i])return true;
    i=0;while(b[i] && b[i]==path[i])i++;
    return !b[i];
}
static bool pty_line_commit(struct pty_pair *p) {
    if(p->record_count==256 || p->line_count>PTY_QUEUE-p->input.count)return false;
    for(unsigned i=0;i<p->line_count;i++)pq_put(&p->input,p->line[i]);
    p->records[(p->record_head+p->record_count)%256]=(unsigned short)p->line_count;
    p->record_count++;p->line_count=0;return true;
}
static long pty_transfer(int backend,bool write,uint64_t address,uint64_t size) {
    unsigned side;struct pty_pair *p=pty_for(backend,&side);
    if(!p || !p->used)return -K_EBADF;
    if(!size)return 0;
    if(size>INT64_MAX)return -K_EINVAL;
    if(!user_range(address,size,!write))return -K_EFAULT;
    unsigned char *buf=(unsigned char *)(uintptr_t)address;
    if(!write) {
        struct pty_queue *q=side?&p->input:&p->output;
        if(side && !p->refs[0] && !q->count)return 0;
        if(!side && p->opened && !p->refs[1] && !q->count)return -5;
        unsigned n=(unsigned)(size<q->count?size:q->count);
        if(side && (p->attr.c_lflag&ICANON)) {
            if(!p->record_count)return -K_EAGAIN;
            unsigned *unused=NULL;(void)unused;
            unsigned short *r=&p->records[p->record_head];
            if(n>*r)n=*r;
            *r-=n;
            if(!*r){p->record_head=(p->record_head+1)%256;p->record_count--;}
        } else if(!n)return -K_EAGAIN;
        for(unsigned i=0;i<n;i++)buf[i]=pq_get(q);
        return n;
    }
    if(!p->refs[!side] && (side || p->opened))return -EPIPE;
    unsigned done=0;
    while(done<size) {
        unsigned char c=buf[done];
        if(side) {
            if(p->output.count==PTY_QUEUE)break;
            pq_put(&p->output,c);
        } else {
            if(p->attr.c_iflag&ISTRIP)c&=127;
            if(c=='\r') {
                if(p->attr.c_iflag&IGNCR){done++;continue;}
                if(p->attr.c_iflag&ICRNL)c='\n';
            } else if(c=='\n' && (p->attr.c_iflag&INLCR))c='\r';
            if((p->attr.c_lflag&ISIG) && c &&
               (c==p->attr.c_cc[VINTR] || c==p->attr.c_cc[VQUIT] || c==p->attr.c_cc[VSUSP])) {
                int sig=c==p->attr.c_cc[VINTR]?SIGINT:c==p->attr.c_cc[VQUIT]?SIGQUIT:SIGTSTP;
                if(p->foreground)(void)ring3_terminal_signal(p->foreground,sig);
                if(!(p->attr.c_lflag&NOFLSH)) {
                    p->input=(struct pty_queue){0};p->line_count=p->record_count=p->record_head=0;
                }
                done++;continue;
            }
            bool canon=p->attr.c_lflag&ICANON;
            if(canon && c && c==p->attr.c_cc[VERASE]) {
                if(p->line_count)p->line_count--;
                done++;continue;
            }
            if(canon && c && c==p->attr.c_cc[VKILL]){p->line_count=0;done++;continue;}
            if(canon && c && c==p->attr.c_cc[VEOF]) {
                if(!pty_line_commit(p))break;
                done++;continue;
            }
            bool echo=(p->attr.c_lflag&ECHO) || (canon && c=='\n' && (p->attr.c_lflag&ECHONL));
            if(echo && p->output.count==PTY_QUEUE)break;
            if(canon) {
                if(p->line_count>=sizeof p->line)break;
                bool end=c=='\n' || (c && c==p->attr.c_cc[VEOL]);
                p->line[p->line_count++]=c;
                if(end && !pty_line_commit(p)){p->line_count--;break;}
            } else {
                if(p->input.count==PTY_QUEUE)break;
                pq_put(&p->input,c);
            }
            if(echo)pq_put(&p->output,c);
        }
        done++;
    }
    return done?(long)done:-K_EAGAIN;
}
static short pty_poll(int backend,short wanted) {
    unsigned side;struct pty_pair *p=pty_for(backend,&side);
    if(!p || !p->used)return POLLNVAL;
    short out=0;
    bool readable=side?((p->attr.c_lflag&ICANON)?p->record_count!=0:p->input.count!=0):p->output.count!=0;
    if(readable || (side && !p->refs[0]))out|=wanted&(POLLIN|POLLRDNORM);
    if(side?(p->output.count<PTY_QUEUE && p->refs[0]):
       (p->input.count<PTY_QUEUE && p->output.count<PTY_QUEUE))
        out|=wanted&(POLLOUT|POLLWRNORM);
    if(side && !p->refs[0])out|=POLLHUP;
    if(!side && p->opened && !p->refs[1])out|=POLLHUP;
    return out;
}
static long pty_control(int backend,uint64_t op,uint64_t arg) {
    unsigned side;struct pty_pair *p=pty_for(backend,&side);
    if(!p || !p->used)return -K_ENOTTY;
    unsigned id=(unsigned)(p-ptys);
    if(op==KILONS_TTYNAME) {
        char name[KILONS_TTYNAME_MAX]={0};
        const char *prefix=side?"/dev/pts/":"/dev/ptmx";
        unsigned n=0;
        while(prefix[n]){name[n]=prefix[n];n++;}
        if(side) {
            if(id>=10)name[n++]=(char)('0'+id/10);
            name[n]=(char)('0'+id%10);
        }
        if(!user_range(arg,sizeof name,1))return -K_EFAULT;
        store_user(arg,name,sizeof name);
        return 0;
    }
    if(op==KILONS_TIOCGPTN || op==KILONS_TIOCGPTLCK || op==KILONS_TIOCSPTLCK) {
        if(side)return -K_ENOTTY;
        int v=op==KILONS_TIOCGPTN?(int)id:p->locked;
        if(op==KILONS_TIOCSPTLCK) {
            if(!user_range(arg,sizeof v,0))return -K_EFAULT;
            v=*(const int *)(uintptr_t)arg;p->locked=!!v;
        } else {
            if(!user_range(arg,sizeof v,1))return -K_EFAULT;
            store_user(arg,&v,sizeof v);
        }
        return 0;
    }
    if(op==KILONS_TIOCGWINSZ || op==KILONS_TIOCSWINSZ) {
        if(!user_range(arg,sizeof p->size,op==KILONS_TIOCGWINSZ))return -K_EFAULT;
        if(op==KILONS_TIOCGWINSZ)store_user(arg,&p->size,sizeof p->size);
        else {
            const unsigned char *src=(const unsigned char *)(uintptr_t)arg;
            for(unsigned i=0;i<sizeof p->size;i++)((unsigned char *)&p->size)[i]=src[i];
            if(p->foreground)(void)ring3_terminal_signal(p->foreground,SIGWINCH);
        }
        return 0;
    }
    uint32_t pid=process_thread_group(task_pid);
    int sid=process_group_id(pid,0,true),group=process_group_id(pid,0,false);
    if(op==KILONS_TIOCSCTTY) {
        if(!side || sid!=(int)pid || (p->session && p->session!=(uint32_t)sid))return -K_EPERM;
        p->session=(uint32_t)sid;p->foreground=(uint32_t)group;return 0;
    }
    if(op==KILONS_TCGETPGRP || op==KILONS_TCSETPGRP || op==KILONS_TCGETSID) {
        if(!p->session || p->session!=(uint32_t)sid)return -K_ENOTTY;
        if(op==KILONS_TCGETPGRP)return p->foreground;
        if(op==KILONS_TCGETSID)return p->session;
        if(!arg || process_group_session((uint32_t)arg)!=sid)return -K_EPERM;
        p->foreground=(uint32_t)arg;return 0;
    }
    if(op==KILONS_TCDRAIN)return 0;
    if(op>=KILONS_TCFLUSH && op<=KILONS_TCFLUSH+TCIOFLUSH) {
        if(op!=KILONS_TCFLUSH+TCOFLUSH){p->input=(struct pty_queue){0};p->line_count=p->record_count=p->record_head=0;}
        if(op!=KILONS_TCFLUSH+TCIFLUSH)p->output=(struct pty_queue){0};
        return 0;
    }
    if(op>KILONS_TCSET+TCSAFLUSH)return -K_EINVAL;
    if(!user_range(arg,sizeof p->attr,op==KILONS_TCGET))return -K_EFAULT;
    if(op==KILONS_TCGET)store_user(arg,&p->attr,sizeof p->attr);
    else {
        const unsigned char *src=(const unsigned char *)(uintptr_t)arg;
        for(unsigned i=0;i<sizeof p->attr;i++)((unsigned char *)&p->attr)[i]=src[i];
        if(op==KILONS_TCSET+TCSAFLUSH){p->input=(struct pty_queue){0};p->line_count=p->record_count=p->record_head=0;}
    }
    return 0;
}
