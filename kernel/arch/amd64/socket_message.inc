/* Scatter/gather messages on local stream sockets. Queued SCM_RIGHTS references
 * survive sender close and are released on read, shutdown, or peer close. */
#include "../../../include/socket_message.h"
#define MESSAGE_IOV_MAX 64
static bool message_load(uint64_t address,void *out,size_t n)
{
    if(!user_range(address,n,0))return false;
    unsigned char *d=out;
    const unsigned char *s=(const unsigned char *)(uintptr_t)address;
    for(size_t i=0;i<n;i++)d[i]=s[i];
    return true;
}
static int message_vectors(const struct kilons_msghdr *m,struct kilons_iovec *v,
                           bool receive,size_t *length)
{
    if(m->iovlen>MESSAGE_IOV_MAX)return -EINVAL;
    size_t total=0;
    for(size_t i=0;i<m->iovlen;i++) {
        if(m->iov>UINT64_MAX-i*sizeof(*v) ||
           !message_load(m->iov+i*sizeof(*v),&v[i],sizeof(*v)))return -EFAULT;
        if(v[i].length>INT64_MAX-total)return -EINVAL;
        if(v[i].length && !user_range(v[i].base,v[i].length,receive))return -EFAULT;
        total+=(size_t)v[i].length;
    }
    *length=total;return 0;
}
static void message_scatter(const struct kilons_iovec *v,size_t count,
                            const struct endpoint *s,size_t n)
{
    size_t offset=0;
    for(size_t i=0;i<count && n;i++) {
        size_t part=v[i].length<n?(size_t)v[i].length:n;
        unsigned char *out=(unsigned char *)(uintptr_t)v[i].base;
        for(size_t j=0;j<part;j++)out[j]=s->bytes[(s->head+offset+j)%SOCKET_CAPACITY];
        offset+=part;n-=part;
    }
}
static long posix_stream_message(bool receiving,int fd,uint64_t address,unsigned flags)
{
    unsigned allowed=MSG_DONTWAIT|(receiving?(MSG_PEEK|KILONS_MSG_CMSG_CLOEXEC):MSG_NOSIGNAL);
    if(flags&~allowed)return -K_ENOTSUP;
    if(!valid_fd((unsigned)fd))return -EBADF;
    struct endpoint *s=endpoint(task_fds[fd].backend);
    if(!s)return -K_ENOTSOCK;
    if(s->family!=AF_UNIX || s->type!=SOCK_STREAM)return -K_ENOTSUP;
    struct kilons_msghdr m;
    if(!message_load(address,&m,sizeof m) || (receiving && !user_range(address,sizeof m,1)))
        return -EFAULT;
    if(!receiving && (m.name || m.namelen))return -K_ENOTSUP;
    struct kilons_iovec v[MESSAGE_IOV_MAX];size_t length=0;
    int rc=message_vectors(&m,v,receiving,&length);
    if(rc)return rc;
    if(!length)return 0;
    size_t cap=length<SOCKET_CAPACITY?length:SOCKET_CAPACITY;
    if(!receiving) {
        int backends[KILONS_RIGHTS_MAX];unsigned modes[KILONS_RIGHTS_MAX],count=0;
        if(m.controllen) {
            struct kilons_cmsghdr c;
            if(m.controllen<sizeof c || !message_load(m.control,&c,sizeof c))return -EFAULT;
            if(c.level!=SOL_SOCKET || c.type!=KILONS_SCM_RIGHTS ||
               c.length<sizeof c || c.length>m.controllen ||
               (c.length-sizeof c)%sizeof(int))return -EINVAL;
            if((c.length-sizeof c)/sizeof(int)>KILONS_RIGHTS_MAX)return -EINVAL;
            count=(unsigned)((c.length-sizeof c)/sizeof(int));
            if(!count)return -EINVAL;
            for(unsigned i=0;i<count;i++) {
                int number;
                if(m.control>UINT64_MAX-sizeof c-i*sizeof(int) ||
                   !message_load(m.control+sizeof c+i*sizeof(int),&number,sizeof number))
                    return -EFAULT;
                if(!valid_fd((unsigned)number) || task_fds[number].backend<0)return -EBADF;
                backends[i]=task_fds[number].backend;
                modes[i]=task_fds[number].mode;
            }
            /* Reject additional ancillary records rather than silently dropping them. */
            if(m.controllen>(((c.length+7U)&~UINT64_C(7))))return -K_ENOTSUP;
        }
        if(s->state!=SOCK_CONNECTED)return -K_ENOTCONN;
        struct endpoint *dst=peer(s);
        if(s->shut_write || dst->shut_read)return -EPIPE;
        if(dst->count==SOCKET_CAPACITY)return -EAGAIN;
        if(count && dst->rights_count==SOCKET_RIGHTS_MESSAGES)return -K_ENOBUFS;
        unsigned retained=0;
        for(;retained<count;retained++)if(vfs_retain(backends[retained])<0)break;
        if(retained!=count) {
            while(retained)(void)close_description(backends[--retained]);
            return -K_ENFILE;
        }
        unsigned offset=dst->count;
        size_t done=0,limit=SOCKET_CAPACITY-dst->count;
        if(limit>cap)limit=cap;
        for(size_t i=0;i<m.iovlen && done<limit;i++) {
            size_t part=v[i].length<limit-done?(size_t)v[i].length:limit-done;
            const unsigned char *p=(const unsigned char *)(uintptr_t)v[i].base;
            for(size_t j=0;j<part;j++)dst->bytes[(dst->head+dst->count+done+j)%SOCKET_CAPACITY]=p[j];
            done+=part;
        }
        dst->count+=(unsigned)done;
        if(done && count) {
            unsigned slot=dst->rights_count++;
            dst->rights[slot].offset=offset;dst->rights[slot].count=count;
            for(unsigned i=0;i<count;i++) {
                dst->rights[slot].backend[i]=backends[i];
                dst->rights[slot].mode[i]=modes[i];
            }
        } else while(retained)(void)close_description(backends[--retained]);
        return (long)done;
    }
    if(s->state!=SOCK_CONNECTED)return -K_ENOTCONN;
    if(cap>s->count)cap=s->count;
    if(!cap)return s->shut_read || peer(s)->shut_write?0:-EAGAIN;
    if(m.controllen && (!m.control || !user_range(m.control,m.controllen,1)))return -EFAULT;
    size_t room=m.controllen>=sizeof(struct kilons_cmsghdr)?
        (m.controllen-sizeof(struct kilons_cmsghdr))/sizeof(int):0;
    if(room>KILONS_RIGHTS_MAX)room=KILONS_RIGHTS_MAX;
    int numbers[KILONS_RIGHTS_MAX],backends[KILONS_RIGHTS_MAX];
    unsigned modes[KILONS_RIGHTS_MAX],n=0,total=0;
    for(unsigned j=0;j<s->rights_count;j++)if(s->rights[j].offset<cap) {
        for(unsigned k=0;k<s->rights[j].count;k++) {
            if(n<room) {
                backends[n]=s->rights[j].backend[k];
                modes[n++]=s->rights[j].mode[k];
            }
            total++;
        }
    }
    unsigned installed=0;
    for(;installed<n;installed++) {
        int target=find_free_fd(0);
        if(target<0 || vfs_retain(backends[installed])<0)break;
        numbers[installed]=target;
        task_fds[target]=(struct task_fd){backends[installed],modes[installed],1};
        active_io->fd_flags[target]=(flags&KILONS_MSG_CMSG_CLOEXEC)?FD_CLOEXEC:0;
    }
    if(installed!=n) {
        while(installed)(void)fd_release((unsigned)numbers[--installed]);
        return -EMFILE;
    }
    message_scatter(v,(size_t)m.iovlen,s,cap);
    if(!(flags&MSG_PEEK)) {
        socket_rights_consume(s,(unsigned)cap);
        s->head=(s->head+(unsigned)cap)%SOCKET_CAPACITY;s->count-=(unsigned)cap;
    }
    uint64_t supplied=m.controllen;
    m.flags=total>n?KILONS_MSG_CTRUNC:0;m.namelen=0;m.controllen=0;
    if(n) {
        struct kilons_cmsghdr c={sizeof c+n*sizeof(int),SOL_SOCKET,KILONS_SCM_RIGHTS};
        store_user(m.control,&c,sizeof c);
        store_user(m.control+sizeof c,numbers,n*sizeof(int));
        uint64_t space=(c.length+7U)&~UINT64_C(7);
        m.controllen=space<=supplied?space:c.length;
    }
    store_user(address,&m,sizeof m);
    return (long)cap;
}
