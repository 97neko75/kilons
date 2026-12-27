/* The VFS description pins the RAMFS inode. An open description, not a
 * pathname or a process-local fd, owns one reference to a pipe endpoint.
 * Duplicating or inheriting it only increments the VFS reference count. */
struct fifo_open {
    unsigned slot,mode;
    bool pending,writer_seen;
};
static struct fifo_open fifo_opens[VFS_DESCRIPTOR_COUNT];

static struct fifo_open *fifo_for(int fd) {
    if(fd<3 || fd>=3+VFS_DESCRIPTOR_COUNT)return NULL;
    struct fifo_open *f=&fifo_opens[fd-3];
    return f->mode?f:NULL;
}

static int fifo_attach(int fd,uint64_t inode,unsigned mode,bool nonblock) {
    int slot=-1;
    for(int i=0;i<PIPE_SLOTS;i++) {
        if(pipes[i].used && pipes[i].inode==inode){slot=i;break;}
        if(!pipes[i].used && slot<0)slot=i;
    }
    if(slot<0)return -K_ENFILE;
    struct kernel_pipe *p=&pipes[slot];
    if(nonblock && mode==VFS_WRITE && (!p->used || !p->readers))return -K_ENXIO;
    if(!p->used)*p=(struct kernel_pipe){.used=1,.inode=inode};
    if(mode&VFS_READ)p->readers++;
    if(mode&VFS_WRITE)p->writers++;
    fifo_opens[fd-3]=(struct fifo_open){
        .slot=(unsigned)slot,.mode=mode,.pending=!nonblock,.writer_seen=p->writers>0
    };
    /* Latch the rendezvous. A peer can open, transfer and close between
     * scheduler passes without leaving the older open asleep forever. */
    if(p->readers && p->writers) {
        for(unsigned i=0;i<VFS_DESCRIPTOR_COUNT;i++) {
            struct fifo_open *other=&fifo_opens[i];
            if(other->mode && other->slot==(unsigned)slot) {
                other->pending=false;
                other->writer_seen=true;
            }
        }
    }
    return 0;
}

static int close_description(int backend) {
    struct fifo_open *f=fifo_for(backend);
    bool detach=f && vfs_last_reference(backend);
    int rc=vfs_close(backend);
    if(rc==0 && detach) {
        struct kernel_pipe *p=&pipes[f->slot];
        if(f->mode&VFS_READ)p->readers--;
        if(f->mode&VFS_WRITE)p->writers--;
        *f=(struct fifo_open){0};
        if(!p->readers && !p->writers)p->used=0;
    }
    return rc;
}
