/* Counter descriptors share their open description across dup and fork.
 * Negative backends are reserved independently of pipes, sockets and PTYs. */
#define EVENTFD_BASE (-3000)
#define EVENTFD_SLOTS 256
#define EVENTFD_SEMAPHORE 1U
struct event_counter {
    uint64_t value;
    unsigned refs,flags;
};
static struct event_counter event_counters[EVENTFD_SLOTS];
static struct event_counter *event_for(int backend) {
    if(backend>EVENTFD_BASE || backend<=EVENTFD_BASE-EVENTFD_SLOTS)return NULL;
    struct event_counter *event=&event_counters[(unsigned)(EVENTFD_BASE-backend)];
    return event->refs?event:NULL;
}
static void event_ref(int backend) {
    struct event_counter *event=event_for(backend);
    if(event)event->refs++;
}
static void event_unref(int backend) {
    struct event_counter *event=event_for(backend);
    if(event && --event->refs==0)*event=(struct event_counter){0};
}
static short event_poll(struct event_counter *event,short wanted) {
    short ready=0;
    if(event->value)ready|=POLLIN|POLLRDNORM;
    if(event->value<UINT64_MAX-1)ready|=POLLOUT|POLLWRNORM;
    return ready&wanted;
}
static bool event_can_transfer(struct event_counter *event,bool writing,uint64_t value) {
    return writing?value<=UINT64_MAX-1-event->value:event->value!=0;
}
static long event_transfer(struct event_counter *event,bool writing,uint64_t address,uint64_t size) {
    if(size<sizeof(uint64_t))return -EINVAL;
    if(!user_range(address,sizeof(uint64_t),!writing))return -EFAULT;
    uint64_t value=0;
    if(writing) {
        const unsigned char *src=(const unsigned char *)(uintptr_t)address;
        for(unsigned i=0;i<sizeof value;i++)((unsigned char *)&value)[i]=src[i];
        if(value==UINT64_MAX)return -EINVAL;
        if(!event_can_transfer(event,true,value))return -EAGAIN;
        event->value+=value;
    } else {
        if(!event->value)return -EAGAIN;
        value=(event->flags&EVENTFD_SEMAPHORE)?1:event->value;
        store_user(address,&value,sizeof value);
        event->value-=value;
    }
    return sizeof value;
}
static long event_create(uint64_t initial,unsigned flags) {
    if(initial>UINT32_MAX || (flags&~(EVENTFD_SEMAPHORE|O_NONBLOCK|O_CLOEXEC|O_CLOFORK)))return -EINVAL;
    int fd=find_free_fd(0);
    if(fd<0)return fd;
    for(unsigned i=0;i<EVENTFD_SLOTS;i++)if(!event_counters[i].refs) {
        event_counters[i]=(struct event_counter){initial,1,flags&(EVENTFD_SEMAPHORE|O_NONBLOCK)};
        task_fds[fd]=(struct task_fd){EVENTFD_BASE-(int)i,VFS_READ|VFS_WRITE,1};
        active_io->fd_flags[fd]=descriptor_flags(flags);
        return fd;
    }
    return -K_ENFILE;
}
