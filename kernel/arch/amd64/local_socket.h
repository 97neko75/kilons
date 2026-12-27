/* Private to the descriptor layer. Every endpoint has its own receive queue.
 * fork/dup share the endpoint and its flags. Only a last close shuts it down. */
#define SOCKET_PAIRS 128
#define SOCKET_BASE (-600)
#define SOCKET_CAPACITY 4096U
enum socket_state { SOCK_NEW,SOCK_BOUND,SOCK_LISTENING,SOCK_CONNECTED,SOCK_CLOSED };
struct endpoint {
    unsigned refs,head,count,flags;
    unsigned family,type;
    uint32_t local_addr,remote_addr;
    unsigned local_port,remote_port;
    unsigned packet_head,packet_count;
    struct { unsigned length,port;uint32_t address; } packets[16];
    bool shut_read,shut_write,accepted;
    enum socket_state state;
    uint64_t bound_inode,bound_device;
    unsigned backlog,queued,queue_head;
    unsigned pending[KILONS_LISTEN_MAX];
    int waiting_listener;
    char address[KILONS_UNIX_PATH_MAX];
    unsigned char bytes[SOCKET_CAPACITY];
};
static struct endpoint sockets[SOCKET_PAIRS*2];

static struct endpoint *endpoint(int backend)
{
    if(backend>SOCKET_BASE || backend<=SOCKET_BASE-2*SOCKET_PAIRS)return NULL;
    return &sockets[SOCKET_BASE-backend];
}

static struct endpoint *peer(struct endpoint *side)
{
    return &sockets[(side-sockets)^1];
}

static void socket_shutdown(struct endpoint *side,int how)
{
    if(how!=SHUT_RD)side->shut_write=true;
    if(how!=SHUT_WR){side->shut_read=true;side->count=0;}
}

static void socket_release(struct endpoint *side)
{
    if(!side->refs || --side->refs)return;
    if(side->state==SOCK_LISTENING) {
        while(side->queued) {
            unsigned index=side->pending[side->queue_head];
            side->queue_head=(side->queue_head+1U)%KILONS_LISTEN_MAX;
            side->queued--;
            if(index<SOCKET_PAIRS*2)socket_release(&sockets[index]);
        }
    }
    socket_shutdown(side,SHUT_RDWR);
    side->state=SOCK_CLOSED;side->bound_inode=side->bound_device=0;
}

/* A pair is reserved together. An unaccepted peer is owned by the
 * listener's queue until accept transfers that reference to a descriptor. */
static int socket_allocate(void)
{
    for(int i=0;i<SOCKET_PAIRS*2;i+=2) {
        if(sockets[i].refs || sockets[i+1].refs)continue;
        for(unsigned j=0;j<2;j++) {
            struct endpoint *s=&sockets[i+j];
            s->refs=s->head=s->count=s->flags=0;
            s->family=AF_UNIX;s->type=SOCK_STREAM;
            s->local_addr=s->remote_addr=0;s->local_port=s->remote_port=0;
            s->packet_head=s->packet_count=0;
            s->shut_read=s->shut_write=s->accepted=false;
            s->state=SOCK_NEW;s->bound_inode=0;
            s->backlog=s->queued=s->queue_head=0;s->waiting_listener=-1;
            s->address[0]=0;
        }
        return i;
    }
    return -1;
}

static bool socket_can_read(struct endpoint *s)
{
    if(s->type==SOCK_DGRAM)return s->packet_count!=0;
    if(s->state==SOCK_LISTENING)return s->queued!=0;
    return s->state==SOCK_CONNECTED && (s->count || s->shut_read || peer(s)->shut_write);
}

static bool socket_can_write(struct endpoint *s)
{
    if(s->type==SOCK_DGRAM)return true;
    if(s->waiting_listener>=0) {
        struct endpoint *listener=&sockets[s->waiting_listener];
        return listener->state!=SOCK_LISTENING || listener->queued<listener->backlog;
    }
    return s->state!=SOCK_CONNECTED || s->shut_write || peer(s)->shut_read ||
           peer(s)->count<SOCKET_CAPACITY;
}

static short socket_poll(struct endpoint *s,short wanted,bool selecting)
{
    short ready=0;
    if(socket_can_read(s))ready|=wanted&(POLLIN|POLLRDNORM);
    if(socket_can_write(s))ready|=wanted&(POLLOUT|POLLWRNORM);
    if(s->type==SOCK_STREAM && s->state==SOCK_CONNECTED && (s->shut_read || peer(s)->shut_write) &&
       (s->shut_write || peer(s)->shut_read)) {
        if(!selecting)ready=(ready&~(POLLOUT|POLLWRNORM))|POLLHUP;
    }
    return ready;
}

static long stream_io(struct endpoint *side,bool writing,uint64_t address,uint64_t length,
                      unsigned flags)
{
    if(side->state!=SOCK_CONNECTED)return -107;
    if(!length)return 0;
    struct endpoint *queue=writing?peer(side):side;
    if(writing && (side->shut_write || queue->shut_read))return -EPIPE;
    if(!writing && (side->shut_read || (!queue->count && peer(side)->shut_write)))return 0;
    unsigned available=writing?SOCKET_CAPACITY-queue->count:queue->count;
    if(!available)return -EAGAIN;
    unsigned n=length<available?(unsigned)length:available;
    if(!vm_user_check(address,n,!writing))return -EFAULT;
    unsigned char *buffer=(unsigned char *)(uintptr_t)address;
    if(writing) {
        for(unsigned i=0;i<n;i++)queue->bytes[(queue->head+queue->count+i)%SOCKET_CAPACITY]=buffer[i];
        queue->count+=n;
    } else {
        for(unsigned i=0;i<n;i++)buffer[i]=queue->bytes[(queue->head+i)%SOCKET_CAPACITY];
        if(!(flags&MSG_PEEK)) {
            queue->head=(queue->head+n)%SOCKET_CAPACITY;
            queue->count-=n;
        }
    }
    return (long)n;
}
