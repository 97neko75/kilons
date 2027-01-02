#include <kilons/checked.h>
#ifdef __TINYC__
extern unsigned char kilons_rdrand64(uint64_t *);
#else
static unsigned char kilons_rdrand64(uint64_t *out) {
    uint64_t value; unsigned char ready;
    __asm__ volatile("rdrand %0; setc %1" : "=r"(value),"=qm"(ready) :: "cc");
    *out=value; return ready;
}
#endif
#include <stdint.h>
#include <stddef.h>
#include <kilons/vfs.h>
#include <kilons/identity.h>
#include <kilons/boot_module.h>
#pragma weak boot_module_installer_requested
#include "../../../include/fcntl_flags.h"
#include <kilons/record_lock.h>
#include "../../../include/sys/stat.h"
#include <kilons/console.h>
#ifdef KILONS_HOST_TEST
#define console_tty_putc console_putc
#endif
#include <kilons/posix.h>
#include "../../../include/sys/soundcard.h"
#include <kilons/vm.h>
#include <kilons/keyboard.h>
#include <kilons/input.h>
#include <sys/fb.h>
#include "../../../include/sys/virtio_gpu.h"
#include <kilons/ring3.h>
#include <kilons/power.h>
#include <kilons/process.h>
#include <kilons/memory.h>
#include <kilons/interrupt.h>
#include <kilons/net.h>
#include <kilons/kerrno.h>
#include <kilons/heap.h>
#include <kilons/version.h>
#include "../../../include/uname_abi.h"
#include "../../../include/boot_log.h"
#include "../../../include/core_admin.h"
#include "../../../include/identity_abi.h"
#include "../../../include/signal_numbers.h"
/* Prototype int 0x80 ABI. POSIX specifies semantics, not syscall numbers. */
#define ENOSYS 38
#define EFAULT 14
#define EBADF 9
#define EINVAL 22
#define EMFILE 24
#define ENOENT 2
#define EACCES 13
#define ENAMETOOLONG 36
#define EAGAIN 11
#define EINTR 4
#define FD_MAX KILONS_OPEN_MAX
#define PIPE_SLOTS 128
#define PIPE_CAPACITY ((unsigned)KILONS_PIPE_BUF)
#define EPIPE 32
#define ESPIPE 29
#define TASK_IO_INITIAL_SLOTS 16U
#include "../../../include/block_identity.h"
#include "../../../include/local_socket.h"
#include "../../../include/internet_socket.h"
#include "../../../include/resource_abi.h"
#include "../../../include/usage_abi.h"
struct task_fd { int backend; unsigned mode; int used; };
struct tty_deadline {uint64_t start,sequence;bool armed;};
struct task_io {
    struct tty_deadline input_timer;
    uint64_t event_wait_value;
    uint32_t pid,uid,gid,ruid,rgid,suid,sgid;
    int cwd_fd;
    unsigned mask,fd_capacity,fd_soft,fd_hard;
    uint64_t file_soft,file_hard;
    struct task_fd *fd;
    unsigned *fd_flags;
};
static struct task_io *io;
static unsigned io_capacity;
static struct task_fd *task_fds;
static int task_active;
static uint32_t task_pid;
struct kernel_pipe {
    uint64_t inode; /* zero identifies an unnamed pipe */
    unsigned used,readers,writers,head,count;
    unsigned status[2];
    char data[PIPE_CAPACITY];
};
static struct kernel_pipe pipes[PIPE_SLOTS];
#include "fifo.h"
#include "local_socket.h"
static int pipe_id(int backend) {
    if(backend>=0) {
        struct fifo_open *f=fifo_for(backend);
        return f?(int)f->slot:-1;
    }
    int off=-100-backend;
    return off>=0 && off<PIPE_SLOTS*2?off/2:-1;
}
static bool pipe_accepts(int backend,bool write) {
    struct fifo_open *f=fifo_for(backend);
    if(f)return (f->mode&(write?VFS_WRITE:VFS_READ))!=0;
    return (((-100-backend)&1)!=0)==write;
}
static bool pipe_nonblock(int backend) {
    if(backend>=0)return vfs_get_nonblock(backend)>0;
    return pipes[pipe_id(backend)].status[pipe_accepts(backend,true)]&O_NONBLOCK;
}
static void pipe_retain(int backend) {
    if(backend>=0)return;
    int i=pipe_id(backend);
    if(i<0)return;
    if(pipe_accepts(backend,true))pipes[i].writers++;
    else pipes[i].readers++;
}
static void pipe_release(int backend) {
    int i=pipe_id(backend);
    if(i<0)return;
    if(pipe_accepts(backend,true)) {if(pipes[i].writers)pipes[i].writers--;}
    else if(pipes[i].readers)pipes[i].readers--;
    if(!pipes[i].readers && !pipes[i].writers)pipes[i].used=0;
}
static int pipe_read_data(int backend,char *buffer,unsigned size) {
    int i=pipe_id(backend);
    if(i<0 || !pipe_accepts(backend,false) || !pipes[i].used || !pipes[i].readers)return -EBADF;
    struct kernel_pipe *p=&pipes[i];
    if(!p->count)return p->writers?-EAGAIN:0;
    unsigned n=size<p->count?size:p->count;
    for(unsigned j=0;j<n;j++)buffer[j]=p->data[(p->head+j)%PIPE_CAPACITY];
    p->head=(p->head+n)%PIPE_CAPACITY;p->count-=n;
    return (int)n;
}
static int pipe_write_data(int backend,const char *buffer,unsigned size,bool atomic) {
    int i=pipe_id(backend);
    if(i<0 || !pipe_accepts(backend,true) || !pipes[i].used || !pipes[i].writers)return -EBADF;
    struct kernel_pipe *p=&pipes[i];
    if(!p->readers)return -EPIPE;
    /* POSIX PIPE_BUF atomicity for the supported nonblocking pipe mode:
     * writes of at most PIPE_CAPACITY bytes must never partially commit.
     * Larger writes may make partial progress when capacity permits. */
    unsigned room=PIPE_CAPACITY-p->count;
    if(!room || (atomic && size>room))return -EAGAIN;
    unsigned n=size<room?size:room;
    for(unsigned j=0;j<n;j++)p->data[(p->head+p->count+j)%PIPE_CAPACITY]=buffer[j];
    p->count+=n;return (int)n;
}

static void store_user(uint64_t,const void *,size_t);
static unsigned terminal_flags[3];
static const char *terminal_sequence="";
/* The keyboard driver reports local key events. The terminal delivers CSI
 * byte sequences, including across separate one-byte reads. */
static char terminal_byte(void){
    if(*terminal_sequence)return *terminal_sequence++;
    unsigned ch=(unsigned char)keyboard_poll();
    static const char *const tail[]={"[A","[B","[D","[C","[H","[F","[3~","[5~","[6~"};
    if(ch<KEY_UP || ch>KEY_PAGEDOWN)return (char)ch;
    terminal_sequence=tail[ch-KEY_UP];return 27;
}
#include "terminal.h"
static struct task_io *active_io;
static uint32_t terminal_foreground,terminal_session;
/* Descriptor arrays grow independently of the process table. Allocate before
 * publishing changes so ENOMEM leaves the old table and its references intact. */
static bool reserve_fds(struct task_io *task,unsigned need) {
    if(need<=task->fd_capacity)return true;
    if(need>FD_MAX)return false;
    unsigned cap=task->fd_capacity?task->fd_capacity:16U;
    while(cap<need)cap=cap>FD_MAX/2U?FD_MAX:cap*2U;
    size_t bytes=(size_t)cap*(sizeof(struct task_fd)+sizeof(unsigned));
    struct task_fd *fd=kmalloc(bytes);
    if(!fd)return false;
    unsigned *flags=(unsigned *)(fd+cap);
    for(unsigned i=0;i<cap;i++) {
        fd[i]=i<task->fd_capacity?task->fd[i]:(struct task_fd){0};
        flags[i]=i<task->fd_capacity?task->fd_flags[i]:0;
    }
    struct task_fd *old=task->fd;
    task->fd=fd;task->fd_flags=flags;task->fd_capacity=cap;
    if(task==active_io)task_fds=fd;
    if(old)(void)kfree(old);
    return true;
}
/* Return a free number at or above minimum, growing only when necessary. */
static int find_free_fd(unsigned minimum) {
    if(!active_io || minimum>=active_io->fd_soft)return -EMFILE;
    for(unsigned i=minimum;i<active_io->fd_soft;i++) {
        if(i>=active_io->fd_capacity && !reserve_fds(active_io,i+1U))return -12;
        if(!task_fds[i].used)return (int)i;
    }
    return -EMFILE;
}
static unsigned descriptor_flags(uint64_t);
static void store_user(uint64_t,const void *,size_t);
static int user_range(uint64_t,uint64_t,int);
#include "eventfd.inc"
#include "pty.inc"
static struct task_io *lookup_io(uint32_t pid) {
    for(unsigned i=0;i<io_capacity;i++)if(io[i].pid==pid && pid)return &io[i];
    /* Threads share the leader's descriptor table, cwd and credentials. */
    uint32_t group=process_thread_group(pid);
    if(group && group!=pid)
        for(unsigned i=0;i<io_capacity;i++)if(io[i].pid==group)return &io[i];
    return NULL;
}
static bool grow_task_io(void) {
    unsigned next=io_capacity?io_capacity*2U:TASK_IO_INITIAL_SLOTS;
    size_t bytes;
    if(next<io_capacity || kilons_mul_size((size_t)next,sizeof(*io),&bytes))return false;
    struct task_io *grown=kmalloc(bytes);
    if(!grown)return false;
    for(unsigned i=0;i<io_capacity;i++)grown[i]=io[i];
    for(unsigned i=io_capacity;i<next;i++)grown[i]=(struct task_io){.cwd_fd=-1};
    struct task_io *previous=io;
    io=grown;
    io_capacity=next;
    if(previous)(void)kfree(previous);
    /* A growing descriptor table may move every record. Rebind active views
     * immediately so a fork syscall cannot keep pointers into freed storage. */
    if(task_pid) {
        active_io=lookup_io(task_pid);
        task_fds=active_io?active_io->fd:NULL;
        task_active=active_io!=NULL;
    }
    return true;
}
static struct task_io *free_task_io(void) {
    for(unsigned i=0;i<io_capacity;i++)if(!io[i].pid)return &io[i];
    if(!grow_task_io())return NULL;
    for(unsigned i=0;i<io_capacity;i++)if(!io[i].pid)return &io[i];
    return NULL;
}
static bool terminal_backend(int backend) {return backend>=-3 && backend<=-1;}
static int current_terminal_ids(uint32_t *pgid,uint32_t *sid) {
    int group=process_group_id(task_pid,0,false);
    int session=process_group_id(task_pid,0,true);
    if(group<=0 || session<=0)return -25;
    *pgid=(uint32_t)group;*sid=(uint32_t)session;
    return 0;
}
int posix_terminal_foreground(void) {
    if(!terminal_foreground)return -1;
    if(process_group_session(terminal_foreground)<0)
        terminal_foreground=terminal_session;
    return (int)terminal_foreground;
}
long posix_terminal_getpgrp(int backend) {
    if(!terminal_backend(backend))return -25;
    uint32_t pgid,sid;
    int rc=current_terminal_ids(&pgid,&sid);
    if(rc)return rc;
    if(!terminal_session) {
        terminal_session=sid;
        terminal_foreground=pgid;
    }
    if(terminal_session!=sid)return -25;
    (void)posix_terminal_foreground();
    return terminal_foreground?(long)terminal_foreground:-25;
}
long posix_terminal_setpgrp(int backend,uint32_t pgid) {
    if(!terminal_backend(backend))return -25;
    if(!pgid)return -22;
    uint32_t caller_group,sid;
    int rc=current_terminal_ids(&caller_group,&sid);
    if(rc)return rc;
    int group_session=process_group_session(pgid);
    if(group_session<0)return -3;
    if((uint32_t)group_session!=sid)return -1;
    if(!terminal_session) {
        terminal_session=sid;
        terminal_foreground=caller_group;
    }
    if(terminal_session!=sid)return -25;
    (void)posix_terminal_foreground();
    if(caller_group!=terminal_foreground &&
       !ring3_signal_ignored_or_blocked(task_pid,SIGTTOU)) {
        (void)ring3_terminal_signal(caller_group,SIGTTOU);
        return -4;
    }
    terminal_foreground=pgid;
    return 0;
}
long posix_terminal_getsid(int backend) {
    if(!terminal_backend(backend))return -25;
    uint32_t pgid,sid;
    int rc=current_terminal_ids(&pgid,&sid);
    if(rc)return rc;
    if(!terminal_session) {
        terminal_session=sid;
        terminal_foreground=pgid;
    }
    return terminal_session==sid?(long)terminal_session:-25;
}
int posix_terminal_read_check(uint32_t pid) {
    int foreground=posix_terminal_foreground();
    if(foreground<=0)return 0;
    int group=process_group_id(pid,0,false);
    if(group<=0 || group==foreground)return 0;
    if(ring3_signal_ignored_or_blocked(pid,SIGTTIN))return -5;
    (void)ring3_terminal_signal((uint32_t)group,SIGTTIN);
    return -4;
}
int posix_terminal_write_check(uint32_t pid) {
    if(!(tty.c_lflag&TOSTOP))return 0;
    int foreground=posix_terminal_foreground();
    if(foreground<=0)return 0;
    int group=process_group_id(pid,0,false);
    if(group<=0 || group==foreground)return 0;
    /* POSIX permits background writes when SIGTTOU is ignored or blocked. */
    if(ring3_signal_ignored_or_blocked(pid,SIGTTOU))return 0;
    (void)ring3_terminal_signal((uint32_t)group,SIGTTOU);
    return -EINTR;
}
bool posix_fifo_pending(uint32_t pid,int fd) {
    struct task_io *task=lookup_io(pid);
    if(!task || (unsigned)fd>=task->fd_capacity || !task->fd[fd].used)return false;
    struct fifo_open *f=fifo_for(task->fd[fd].backend);
    return f && f->pending;
}
void posix_fifo_cancel(uint32_t pid,int fd) {
    if(!posix_fifo_pending(pid,fd))return;
    struct task_io *task=lookup_io(pid);
    (void)close_description(task->fd[fd].backend);
    task->fd[fd]=(struct task_fd){0};
    task->fd_flags[fd]=0;
}
static void clear_task_io(struct task_io *entry) {
    if(entry) {
        if(entry->fd)(void)kfree(entry->fd);
        *entry=(struct task_io){.cwd_fd=-1};
    }
}
static long datagram_io(struct endpoint *,bool,uint64_t,uint64_t,unsigned,uint64_t,uint64_t);
/* Called with the process blocked or at the syscall boundary. Endpoint
 * flags belong to the open description, including all dup/fork aliases. */
bool posix_blocking_pipe_writer(uint32_t pid,uint64_t fd) {
    struct task_io *task=lookup_io(pid);
    if(!task || fd>=task->fd_capacity || !task->fd[fd].used)return false;
    int backend=task->fd[fd].backend,id=pipe_id(backend);
    return id>=0 && pipe_accepts(backend,true) && !pipe_nonblock(backend);
}
void posix_cancel_input(uint32_t pid){
    struct task_io *task=lookup_io(pid);
    if(task)task->input_timer.armed=false;
}
/* After EAGAIN, defer a blocking terminal read even if an IRQ made
 * input ready between the syscall and the scheduler's first probe. */
bool posix_tty_blocking(uint32_t pid,uint64_t fd){
    struct task_io *task=lookup_io(pid);
    return task && fd<task->fd_capacity && task->fd[fd].used && task->fd[fd].backend==-1 &&
           !(terminal_flags[0]&O_NONBLOCK);
}
bool posix_io_should_wait(uint32_t pid,uint64_t fd,bool write,uint64_t bytes){
    struct task_io *task=lookup_io(pid);
    if(!task || fd>=task->fd_capacity || !task->fd[fd].used || !bytes)return false;
    int backend=task->fd[fd].backend,id=pipe_id(backend);
    unsigned side;
    struct pty_pair *pty=pty_for(backend,&side);
    struct event_counter *event=event_for(backend);
    if(event)return !(event->flags&O_NONBLOCK) &&
        (write?task->event_wait_value>UINT64_MAX-1-event->value:!event->value);
    if(pty) {
        if(pty->flags[side]&O_NONBLOCK)return false;
        short ready=pty_poll(backend,write?POLLOUT:POLLIN);
        return !(ready&(write?POLLOUT:POLLIN)) && !(ready&(POLLHUP|POLLERR));
    }
    if(!write && backend==-1)return terminal_wait(&task->input_timer,bytes);
    struct endpoint *s=endpoint(backend);
    if(s)return !(s->flags&O_NONBLOCK) && !(write?socket_can_write(s):socket_can_read(s));
    if(!write && vfs_device_kind(backend)==3)
        return !vfs_get_nonblock(backend) && !input_ready();
    if(!write && vfs_device_kind(backend)==4)
        return !vfs_get_nonblock(backend) && !vfs_audio_readable(backend);
    if(write && vfs_device_kind(backend)==4)
        return !vfs_get_nonblock(backend) && !vfs_audio_writable(backend);
    if(id<0 || !pipe_accepts(backend,write))return false;
    struct kernel_pipe *p=&pipes[id];
    if(pipe_nonblock(backend))return false;
    if(!write)return !p->count && p->writers;
    unsigned required=bytes<=PIPE_CAPACITY?(unsigned)bytes:1;
    return p->readers && PIPE_CAPACITY-p->count<required;
}
int posix_poll(uint32_t pid,struct pollfd *fds,unsigned count,bool selecting) {
    struct task_io *task=lookup_io(pid);
    int ready=0;
    for(unsigned i=0;i<count;i++) {
        int fd=fds[i].fd;
        short events=0;
        if(fd>=0 && (!task || (unsigned)fd>=task->fd_capacity || !task->fd[fd].used)) {
            events=POLLNVAL;
        } else if(fd>=0) {
            int backend=task->fd[fd].backend,id=pipe_id(backend);
            const short readable=POLLIN|POLLRDNORM;
            const short writable=POLLOUT|POLLWRNORM;
            short available=0;
            struct event_counter *event=event_for(backend);
            if(event)events=event_poll(event,fds[i].events);
            else if(pty_for(backend,NULL))events=pty_poll(backend,fds[i].events);
            else if(endpoint(backend))events=socket_poll(endpoint(backend),fds[i].events,selecting);
            else if(id>=0) {
                struct kernel_pipe *p=&pipes[id];
                if(pipe_accepts(backend,true)) {
                    if(!p->readers)events|=POLLERR;
                    else if(p->count<PIPE_CAPACITY)available|=writable;
                }
                if(pipe_accepts(backend,false)) {
                    const struct fifo_open *f=fifo_for(backend);
                    if(!p->writers && (!f || f->writer_seen || selecting))events|=POLLHUP;
                    if(p->count)available|=readable;
                }
            } else if(backend==-1) {
                if(terminal_ready())available=readable;
                available|=writable;
            } else if(vfs_device_kind(backend)==4) {
                if(vfs_audio_readable(backend))available|=readable;
                if(vfs_audio_writable(backend))available=writable;
            } else if(vfs_device_kind(backend)==3) {
                if(input_ready())available=readable;
            } else if(backend>=0)available=readable|writable;
            else available=writable;
            if(selecting && !(fds[i].events&readable))events&=~POLLHUP;
            if(selecting && !(fds[i].events&(readable|writable)))events&=~POLLERR;
            events|=available & fds[i].events;
        }
        fds[i].revents=events;
        if(events)ready++;
    }
    return ready;
}
static const char *cwd_path(void) {
    return active_io->cwd_fd<0?"/":vfs_directory_path(active_io->cwd_fd);
}
int posix_open_exec(const char *path) {
    if(!active_io || !*path)return -ENOENT;
    struct vfs_base base={0};
    if(*path!='/') {
        base.dir=cwd_path();
        if(!base.dir)return -ENOENT;
    }
    int fd=vfs_open_mode_from(base,path,VFS_READ|VFS_EXEC,0,0);
    return fd<0?-vfs_errno():fd;
}

/* A duplicated descriptor shares its backend and current file offset. */
static int fd_release(unsigned fd) {
    if(!active_io || fd>=active_io->fd_capacity || !task_fds[fd].used) return -EBADF;
    int backend=task_fds[fd].backend;
    struct lock_file file;
    int locked=backend>=0 && vfs_lock_file(backend,&file);
    int last=locked && vfs_last_reference(backend);
    if(backend>=0) {
        int rc=close_description(backend);
        if(rc<0){int err=vfs_errno();return -(err?err:EBADF);}
        if(locked){record_close(task_pid,file);if(last)record_close(-backend,file);}
    } else if(event_for(backend))event_unref(backend);
    else if(pty_for(backend,NULL))pty_unref(backend);
    else if(pipe_id(backend)>=0)pipe_release(backend);
    else if(endpoint(backend))socket_release(endpoint(backend));
    task_fds[fd].used=0;
    if(active_io)active_io->fd_flags[fd]=0;
    return 0;
}
/* Call after validating the complete destination. User buffers may be unaligned. */
static void store_user(uint64_t address,const void *value,size_t size) {
    unsigned char *dst=(unsigned char *)(uintptr_t)address;
    const unsigned char *src=value;
    for(size_t i=0;i<size;i++)dst[i]=src[i];
}
static int user_range(uint64_t p,uint64_t n,int write) {
    return vm_user_check(p,n,write);
}
/* Returns 0 on success, negative errno on invalid or unterminated paths. */
static int user_string(uint64_t p,char *dst,size_t cap) {
    /* Validate one page at a time. Checking the entire page up front would
     * reject a valid terminator immediately before an unmapped page. */
    size_t i=0;
    while(i<cap) {
        if(p>UINT64_MAX-i)return -EFAULT;
        uint64_t address=p+i;
        size_t count=4096U-(size_t)(address&4095U);
        if(count>cap-i)count=cap-i;
        bool validated=user_range(address,count,0);
        const char *src=(const char *)(uintptr_t)address;
        for(size_t j=0;j<count;j++,i++) {
            /* A hosted validator can describe sub-page ranges. The fallback
             * also preserves the terminator-before-fault contract. */
            if(!validated && !user_range(address+j,1,0))return -EFAULT;
            dst[i]=src[j];
            if(!dst[i])return 0;
        }
    }
    return -ENAMETOOLONG;
}
void posix_task_end(void) {
    if(!task_active)return;
    posix_task_discard(task_pid);
}
void posix_task_activate(uint32_t pid) {
    task_active=0;task_fds=NULL;task_pid=0;active_io=NULL;
    vfs_set_credentials(0,0);
    struct task_io *entry=lookup_io(pid);
    if(entry && pid) {
        task_fds=entry->fd;task_pid=pid;task_active=1;active_io=entry;
        vfs_set_credentials(entry->uid,entry->gid);return;
    }
}
bool posix_task_begin(uint32_t pid) {
    if(!pid || lookup_io(pid))return false;
    struct task_io *slot=free_task_io();
    /* A silent failure would run a user task without credentials or a valid
     * descriptor table. The launcher must treat this as a spawn failure. */
    if(!slot){posix_task_activate(0);return false;}
    struct task_io *parent=lookup_io(process_parent_of(pid));
    slot->fd_soft=parent?parent->fd_soft:KILONS_OPEN_DEFAULT;
    slot->fd_hard=parent?parent->fd_hard:FD_MAX;
    slot->file_soft=parent?parent->file_soft:UINT64_MAX;
    slot->file_hard=parent?parent->file_hard:UINT64_MAX;
    if(!reserve_fds(slot,3)) {clear_task_io(slot);return false;}
    slot->pid=pid;
    posix_task_activate(pid);
    if(!task_active){clear_task_io(slot);return false;}
    slot->cwd_fd=parent?parent->cwd_fd:-1;
    if(slot->cwd_fd>=0 && vfs_cwd_retain(slot->cwd_fd)<0) {
        posix_task_activate(0);clear_task_io(slot);return false;
    }
    bool installer=!parent && boot_module_installer_requested && boot_module_installer_requested();
    slot->uid=parent?parent->uid:installer?0:KILONS_SESSION_UID;
    slot->gid=parent?parent->gid:installer?0:KILONS_SESSION_GID;
    slot->ruid=parent?parent->ruid:slot->uid;
    slot->rgid=parent?parent->rgid:slot->gid;
    slot->suid=parent?parent->suid:slot->uid;
    slot->sgid=parent?parent->sgid:slot->gid;
    slot->mask=parent?parent->mask:0022;
    for(unsigned i=0;i<active_io->fd_capacity;i++) {task_fds[i].used=0;task_fds[i].mode=0;task_fds[i].backend=-1;active_io->fd_flags[i]=0;}
    /* Standard terminal descriptors are task-local. */
    task_fds[0].used=1;task_fds[0].mode=VFS_READ;task_fds[0].backend=-1;
    task_fds[1].used=1;task_fds[1].mode=VFS_WRITE;task_fds[1].backend=-2;
    task_fds[2].used=1;task_fds[2].mode=VFS_WRITE;task_fds[2].backend=-3;
    task_pid=pid;
    task_active=1;vfs_set_credentials(active_io->uid,active_io->gid);
    return true;
}

/* POSIX close-on-exec affects only the calling process' descriptor table.
 * Call only after exec image validation and successful replacement. */
unsigned posix_saved_uid(void){return active_io->suid;}
unsigned posix_effective_uid(void){return active_io->uid;}
unsigned posix_real_uid(void) {return active_io->ruid;}
void posix_exec_ids(unsigned mode,unsigned uid,unsigned gid) {
    if(mode&04000)active_io->uid=uid;
    if(mode&02000)active_io->gid=gid;
    active_io->suid=active_io->uid;
    active_io->sgid=active_io->gid;
    vfs_set_credentials(active_io->uid,active_io->gid);
}
static int set_identity(int group,int effective,unsigned value) {
    uint32_t *real=group?&active_io->rgid:&active_io->ruid;
    uint32_t *current=group?&active_io->gid:&active_io->uid;
    uint32_t *saved=group?&active_io->sgid:&active_io->suid;
    if(value==UINT32_MAX)return -EINVAL;
    if(active_io->uid==0) {
        if(!effective)*real=*saved=value;
    } else if(value!=*real && value!=*saved && !(effective && value==*current))return -K_EPERM;
    *current=value;
    vfs_set_credentials(active_io->uid,active_io->gid);
    return 0;
}
void posix_task_exec_close(uint32_t pid){
    struct task_io *entry=lookup_io(pid);
    if(!entry)return;
    entry->input_timer.armed=false;
    for(unsigned i=0;i<entry->fd_capacity;i++)if((entry->fd_flags[i]&FD_CLOEXEC) && entry->fd[i].used){
        /* Successful exec always operates on the currently active task. */
        if(entry==active_io)(void)fd_release(i);
    }
}
/* Clone all open descriptions with independent process-local descriptor numbers.
 * Partial failure rolls back every extra VFS reference. */
bool posix_task_clone(uint32_t parent,uint32_t child) {
    struct task_io *src=lookup_io(parent);
    if(!src || lookup_io(child) || !child)return false;
    struct task_io *dst=free_task_io();
    if(!dst)return false;
    /* free_task_io may have grown and moved the table. */
    src=lookup_io(parent);
    if(!src)return false;
    struct task_io copy=*src;
    copy.fd=NULL;copy.fd_flags=NULL;copy.fd_capacity=0;
    if(!reserve_fds(&copy,src->fd_capacity))return false;
    for(unsigned i=0;i<src->fd_capacity;i++) {
        copy.fd[i]=src->fd[i];copy.fd_flags[i]=src->fd_flags[i];
    }
    if(src->cwd_fd>=0 && vfs_cwd_retain(src->cwd_fd)<0) {
        (void)kfree(copy.fd);return false;
    }
    *dst=copy;dst->pid=child;
    dst->input_timer=(struct tty_deadline){0};
    for(unsigned i=0;i<dst->fd_capacity;i++)if(dst->fd[i].used) {
        if(dst->fd_flags[i]&FD_CLOFORK) {
            dst->fd[i].used=0;
            dst->fd_flags[i]=0;
            continue;
        }
        int backend=dst->fd[i].backend;
        if(backend>=0 && vfs_retain(backend)<0) {
            for(unsigned j=0;j<i;j++)if(dst->fd[j].used) {
                int prior=dst->fd[j].backend;
                if(prior>=0)(void)close_description(prior);
                else if(event_for(prior))event_unref(prior);
                else if(pty_for(prior,NULL))pty_unref(prior);
                else if(pipe_id(prior)>=0)pipe_release(prior);
                else if(endpoint(prior))socket_release(endpoint(prior));
            }
            if(dst->cwd_fd>=0)(void)vfs_cwd_release(dst->cwd_fd);
            clear_task_io(dst);return false;
        }
        if(event_for(backend))event_ref(backend);
        else if(pty_for(backend,NULL))pty_ref(backend);
        else if(pipe_id(backend)>=0)pipe_retain(backend);
        else if(endpoint(backend))endpoint(backend)->refs++;
    }
    return true;
}
void posix_task_discard(uint32_t pid) {
    if(process_thread_group(pid) && process_thread_group(pid)!=pid)return;
    record_exit(pid);
    struct task_io *entry=lookup_io(pid);
    if(!entry)return;
    for(unsigned i=0;i<entry->fd_capacity;i++)if(entry->fd[i].used) {
        int backend=entry->fd[i].backend;
        struct lock_file file;
        int locked=backend>=0 && vfs_lock_file(backend,&file);
        int last=locked && vfs_last_reference(backend);
        if(backend>=0)(void)close_description(backend);
        else if(event_for(backend))event_unref(backend);
        else if(pty_for(backend,NULL))pty_unref(backend);
        else if(pipe_id(backend)>=0)pipe_release(backend);
        else if(endpoint(backend))socket_release(endpoint(backend));
        if(locked){record_close(pid,file);if(last)record_close(-backend,file);}
        entry->fd[i].used=0;
    }
    if(entry->cwd_fd>=0)(void)vfs_cwd_release(entry->cwd_fd);
    clear_task_io(entry);
    if(task_pid==pid) {
        task_active=0;task_fds=NULL;task_pid=0;active_io=NULL;
        vfs_set_credentials(0,0);
    }
}
static int valid_fd(uint64_t fd) {return active_io && fd<active_io->fd_capacity && task_fds[fd].used;}
int posix_map_backend(int fd,bool *writable) {
    if(!task_active || !valid_fd(fd))return -EBADF;
    if(!(task_fds[fd].mode&VFS_READ))return -EACCES;
    if(writable)*writable=!!(task_fds[fd].mode&VFS_WRITE);
    return task_fds[fd].backend<0 || fifo_for(task_fds[fd].backend)?-K_ENOTSUP:task_fds[fd].backend;
}
int posix_exec_backend(int fd) {
    if(!valid_fd(fd))return -EBADF;
    return task_fds[fd].backend<0?-EACCES:task_fds[fd].backend;
}
/* Descriptor aliases allow shells to use process substitution without a
 * persistent filesystem entry. The underlying description is retained by dup. */
static int descriptor_alias(const char *path) {
    const char prefix[]="/dev/fd/";
    unsigned i=0;
    if(!path)return -1;
    while(prefix[i] && path[i]==prefix[i])i++;
    if(!prefix[i]){
        if(!path[i])return -1;
        unsigned fd=0;
        for(;path[i];i++){
            if(path[i]<'0' || path[i]>'9' || fd>=FD_MAX)return -1;
            fd=fd*10U+(unsigned)(path[i]-'0');
        }
        return fd<FD_MAX?(int)fd:-1;
    }
    const char *aliases[]={"/dev/stdin","/dev/stdout","/dev/stderr"};
    for(int n=0;n<3;n++){
        unsigned j=0;while(aliases[n][j] && aliases[n][j]==path[j])j++;
        if(!aliases[n][j] && !path[j])return n;
    }
    return -1;
}

/* Previous executables passed zero and allocated only the original prefix. */
static size_t stat_size(uint64_t requested) {
    if(!requested)return offsetof(struct stat,st_dev);
    if(requested==offsetof(struct stat,st_rdev))return requested;
    return requested==sizeof(struct stat)?sizeof(struct stat):0;
}
static int copy_stat(uint64_t out,const struct vfs_info *info,unsigned type,size_t bytes) {
    if(!type)type=info->mode&0170000U;
    if(!type)type=info->is_dir?0040000U:0100000U;
    struct stat result={type|info->mode,(long)info->size,info->ino,info->uid,info->gid,info->dev,info->links,
                        type==0020000U?(info->dev==5?info->ino:info->dev):0,4096,info->blocks,
                        {info->times.access,0},{info->times.modify,0},{info->times.change,0}};
    store_user(out,&result,bytes);
    return 0;
}

static int user_path_at(int dirfd,uint64_t name,char path[256],struct vfs_base *base) {
    int rc=user_string(name,path,256);
    if(rc<0)return rc;
    if(!path[0] || !active_io)return -ENOENT;
    if(path[0]=='/')return 0;
    if(dirfd==AT_FDCWD) {
        base->dir=cwd_path();
        return base->dir?0:-ENOENT;
    }
    if(!valid_fd(dirfd))return -EBADF;
    if(task_fds[dirfd].backend<0)return -K_ENOTDIR;
    base->dir=vfs_directory_path(task_fds[dirfd].backend);
    base->search=task_fds[dirfd].mode==O_SEARCH;
    return base->dir?0:-vfs_errno();
}
long posix_fstatat(int dirfd,uint64_t name,uint64_t out,int flags,uint64_t requested) {
    if(flags & ~0x100)return -EINVAL;
    size_t bytes=stat_size(requested);
    if(!bytes)return -EINVAL;
    if(!user_range(out,bytes,1))return -EFAULT;
    struct vfs_base base={0};
    char full[256];
    int rc=user_path_at(dirfd,name,full,&base);
    if(rc)return rc;
    int alias=descriptor_alias(full);
    if(alias>=0 && !(flags&AT_SYMLINK_NOFOLLOW))
        return posix_dispatch(5,(unsigned)alias,out,requested);
    struct vfs_info info;
    if(vfs_stat_from(base,full,&info,flags)<0)return -vfs_errno();
    return copy_stat(out,&info,0,bytes);
}
static long posix_symlinkat(uint64_t source,int dirfd,uint64_t name) {
    struct vfs_base base={0};
    char full[256],target[256];
    int rc=user_path_at(dirfd,name,full,&base);
    if(rc)return rc;
    rc=user_string(source,target,sizeof target);
    if(rc)return rc;
    return vfs_symlink_from(base,target,full)<0?-vfs_errno():0;
}
long posix_readlinkat(int dirfd,uint64_t name,uint64_t buf,uint64_t size) {
    struct vfs_base base={0};
    char full[256],target[256];
    if(!size)return -EINVAL;
    int rc=user_path_at(dirfd,name,full,&base);
    if(rc)return rc;
    rc=vfs_readlink_from(base,full,target,size<sizeof target?(size_t)size:sizeof target);
    if(rc<0)return -vfs_errno();
    if(!user_range(buf,(unsigned)rc,1))return -EFAULT;
    store_user(buf,target,(unsigned)rc);
    return rc;
}
static unsigned descriptor_flags(uint64_t flags) {
    unsigned result=0;
    if(flags&O_CLOEXEC)result|=FD_CLOEXEC;
    if(flags&O_CLOFORK)result|=FD_CLOFORK;
    return result;
}
long posix_openat(int dirfd,uint64_t name,uint64_t flags,unsigned mode) {
    struct vfs_base base={0};
    char full[256];
    int rc=user_path_at(dirfd,name,full,&base);
    if(rc)return rc;
    if(flags & ~(uint64_t)(O_ACCMODE|O_SYNC|O_NOCTTY|O_CREAT|O_EXCL|O_TRUNC|O_APPEND|O_NONBLOCK|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC|O_CLOFORK)) return -EINVAL;
    unsigned access=(unsigned)flags&O_ACCMODE;
    if(access>2 && access!=O_EXEC && access!=O_SEARCH)return -EINVAL;
    if(access==3 || ((flags&01000) && access==0))return -EINVAL;
    unsigned vf=access==0?VFS_READ:access==1?VFS_WRITE:VFS_READ|VFS_WRITE;
    if(access==O_EXEC || access==O_SEARCH) {
        if(flags&O_TRUNC)return -EINVAL;
        vf=VFS_READ|VFS_EXEC;
        if(access==O_SEARCH)vf|=VFS_DIRECTORY;
    }
    int alias=descriptor_alias(full);
    if(alias>=0){
        if(!valid_fd((unsigned)alias))return -EBADF;
        if(flags&(O_CREAT|O_TRUNC|O_DIRECTORY|O_NOFOLLOW))return -EINVAL;
        unsigned mode=task_fds[alias].mode;
        if((vf&VFS_READ && !(mode&VFS_READ)) || (vf&VFS_WRITE && !(mode&VFS_WRITE)))return -EACCES;
        long fd=posix_dispatch(32,(unsigned)alias,0,0);
        if(fd>=0)active_io->fd_flags[fd]=descriptor_flags(flags);
        return fd;
    }
    if(pty_path(full)) {
        if(access!=2 || (flags&(O_CREAT|O_TRUNC|O_DIRECTORY)))return -EINVAL;
        return pty_open_path(full,vf,(unsigned)flags);
    }
    {
        const char console[]="/dev/console";
        unsigned i=0;
        while(console[i] && full[i]==console[i])i++;
        if(!console[i] && !full[i]) {
            if(access>2 || (flags&(O_CREAT|O_TRUNC|O_DIRECTORY)))return -EINVAL;
            int fd=find_free_fd(0);
            if(fd<0)return fd;
            task_fds[fd]=(struct task_fd){-1,vf,1};
            active_io->fd_flags[fd]=descriptor_flags(flags);
            return fd;
        }
    }
    int free_fd=find_free_fd(0);
    if(free_fd<0)return free_fd;
    if((flags&0300)==0300)vf|=VFS_EXCLUSIVE;
    if((flags&0200000) && (flags&0100))return -EINVAL;
    if(flags&0200000)vf|=VFS_DIRECTORY;
    if(flags&0400000)vf|=VFS_NOFOLLOW;
    int backend=vfs_open_mode_from(base,full,vf,!!(flags&0100),mode&~active_io->mask);
    vf&=~(VFS_EXCLUSIVE|VFS_NOFOLLOW|VFS_DIRECTORY);
    if(backend<0) return -(long)vfs_errno();
    uint64_t fifo=vfs_fifo_inode(backend);
    if(fifo) {
        int error=fifo_attach(backend,fifo,vf,!!(flags&O_NONBLOCK));
        if(error){(void)vfs_close(backend);return error;}
    } else if((flags&O_TRUNC) && !vfs_device_kind(backend) && vfs_ftruncate(backend,0)<0) {
        int err=vfs_errno();
        (void)vfs_close(backend);return -(long)err;
    }
    if(flags&O_TRUNC) {
        struct vfs_info info;
        if(vfs_fstat(backend,&info)==0)ring3_shared_file_truncate(info.dev,info.ino,0);
    }
    task_fds[free_fd].backend=backend;
    task_fds[free_fd].mode=(access==O_SEARCH || access==O_EXEC)?access:vf;
    if(flags&O_SYNC)vfs_set_sync(backend,(unsigned)flags&O_SYNC);
    task_fds[free_fd].used=1;
    active_io->fd_flags[free_fd]=descriptor_flags(flags);
    if(flags&O_NONBLOCK)(void)vfs_set_nonblock(backend,1);
    if((flags&02000) && vfs_set_append(backend,1)<0){
        int err=vfs_errno();
        (void)fd_release((unsigned)free_fd);
        return err?-(long)err:-EBADF;
    }
    return free_fd;
}
static long posix_mkdirat(int dirfd,uint64_t name,unsigned mode) {
    struct vfs_base base={0};
    char full[256];
    int rc=user_path_at(dirfd,name,full,&base);
    if(rc)return rc;
    return vfs_mkdir_mode_from(base,full,mode&~active_io->mask)<0?-vfs_errno():0;
}
static long posix_unlinkat(int dirfd,uint64_t name,int flags) {
    if(flags!=0 && flags!=AT_REMOVEDIR)return -EINVAL;
    struct vfs_base base={0};
    char full[256];
    int rc=user_path_at(dirfd,name,full,&base);
    if(rc)return rc;
    rc=flags?vfs_rmdir_from(base,full):vfs_unlink_from(base,full);
    return rc<0?-vfs_errno():0;
}
long posix_chownat(int fd,uint64_t name,unsigned uid,unsigned gid,int flags,int by_fd) {
    if(flags&~AT_SYMLINK_NOFOLLOW)return -EINVAL;
    struct inode_update change={.ownership=1,.uid=uid,.gid=gid};
    struct vfs_base base={0};
    char path[256];
    if(by_fd) {
        if(!valid_fd(fd))return -EBADF;
        if(task_fds[fd].backend<0)return -EINVAL;
        fd=task_fds[fd].backend;
    } else {
        int rc=user_path_at(fd,name,path,&base);
        if(rc<0)return rc;
    }
    return vfs_update_metadata_from(base,by_fd?NULL:path,fd,flags,&change)<0?-vfs_errno():0;
}
long posix_utimens(int fd,uint64_t name,uint64_t times,int flags,int by_fd) {
    if(flags&~AT_SYMLINK_NOFOLLOW)return -EINVAL;
    struct inode_update update={0};
    int64_t now=file_now();
    for(unsigned i=0;i<2;i++) {
        struct timespec value={0,UTIME_NOW};
        if(times) {
            if(!user_range(times,2*sizeof(value),0))return -EFAULT;
            const unsigned char *src=(const unsigned char *)(uintptr_t)times+i*sizeof(value);
            for(unsigned j=0;j<sizeof(value);j++)((unsigned char *)&value)[j]=src[j];
        }
        if(value.tv_nsec==UTIME_OMIT)continue;
        if(value.tv_nsec!=UTIME_NOW && (value.tv_nsec<0 || value.tv_nsec>=1000000000))return -EINVAL;
        update.seconds[i]=value.tv_nsec==UTIME_NOW?now:value.tv_sec;
        update.mask|=1U<<i;
        if(value.tv_nsec!=UTIME_NOW)update.explicit_time=1;
    }
    if(update.mask!=3)update.explicit_time=1;
    struct vfs_base base={0};
    char path[256];
    if(by_fd) {
        if(!valid_fd(fd))return -EBADF;
        if(task_fds[fd].backend<0)return -EINVAL;
        fd=task_fds[fd].backend;
    } else {
        int rc=user_path_at(fd,name,path,&base);
        if(rc<0)return rc;
    }
    return vfs_update_metadata_from(base,by_fd?NULL:path,fd,flags,&update)<0?-vfs_errno():0;
}
long posix_linkat(int srcfd,uint64_t src,int dstfd,uint64_t dst,int flags) {
    if(flags & ~AT_SYMLINK_FOLLOW)return -EINVAL;
    struct vfs_base base={0};
    struct vfs_base destination={0};
    char from[256],to[256];
    int rc=user_path_at(srcfd,src,from,&base);
    if(rc<0)return rc;
    rc=user_path_at(dstfd,dst,to,&destination);
    if(rc<0)return rc;
    return vfs_link_from(base,destination,from,to,flags&AT_SYMLINK_FOLLOW)<0?-vfs_errno():0;
}
long posix_renameat(int srcfd,uint64_t src,int dstfd,uint64_t dst) {
    struct vfs_base base={0};
    struct vfs_base destination={0};
    char from[256],to[256];
    int rc=user_path_at(srcfd,src,from,&base);
    if(rc)return rc;
    rc=user_path_at(dstfd,dst,to,&destination);
    if(rc)return rc;
    return vfs_rename_from(base,destination,from,to)<0?-vfs_errno():0;
}
long posix_faccessat(int dirfd,uint64_t name,int mode,int flags) {
    if(flags&~(AT_EACCESS|AT_SYMLINK_NOFOLLOW) || (mode&~7))return -EINVAL;
    struct vfs_base base={0};
    char full[256];
    int rc=user_path_at(dirfd,name,full,&base);
    if(rc)return rc;
    if(!(flags&AT_EACCESS))vfs_set_credentials(active_io->ruid,active_io->rgid);
    rc=vfs_accessat_from(base,full,(unsigned)mode,flags&AT_SYMLINK_NOFOLLOW)<0?-vfs_errno():0;
    vfs_set_credentials(active_io->uid,active_io->gid);
    return rc;
}
long posix_fchmodat(int dirfd,uint64_t name,unsigned mode,int flags) {
    if(flags&~AT_SYMLINK_NOFOLLOW || mode>07777)return -EINVAL;
    struct vfs_base base={0};
    char full[256];
    int rc=user_path_at(dirfd,name,full,&base);
    if(rc)return rc;
    return vfs_chmodat_from(base,full,mode,flags&AT_SYMLINK_NOFOLLOW)<0?-vfs_errno():0;
}
static long transfer(bool writing,uint64_t a,uint64_t b,uint64_t c,bool pipe_atomic) {
    if(!valid_fd(a) || !(task_fds[a].mode&(writing?VFS_WRITE:VFS_READ)))
        return -EBADF;
    if(!c)return 0;
    if(c>INT64_MAX)return -EINVAL;
    /* A user buffer can span multiple pages. Operate one page or less
     * at a time, respecting partial completion on EAGAIN, EOF, or a
     * later invalid page. Never touch bytes outside validated pages. */
    uint64_t done=0;
    int backend=task_fds[a].backend;
    struct event_counter *event=event_for(backend);
    if(event) {
        long result=event_transfer(event,writing,b,c);
        if(result==-EAGAIN && writing) {
            uint64_t value=0;
            const unsigned char *src=(const unsigned char *)(uintptr_t)b;
            for(unsigned i=0;i<sizeof value;i++)((unsigned char *)&value)[i]=src[i];
            active_io->event_wait_value=value;
        }
        return result;
    }
    if(pty_for(backend,NULL)) {
        uint64_t part=4096U-(b&4095U);
        if(part>c)part=c;
        return pty_transfer(backend,writing,b,part);
    }
    if(writing && terminal_backend(backend)) {
        int job_control=posix_terminal_write_check(task_pid);
        if(job_control)return job_control;
    }
    if(!writing && backend==-1){
        int job_control=posix_terminal_read_check(task_pid);
        if(job_control)return job_control;
        if(!user_range(b,1,1))return -EFAULT;
        int n=terminal_begin(&active_io->input_timer,c);
        if(n<=0)return n;
        if(!user_range(b,(unsigned)n,1))return -EFAULT;
        terminal_copy((char *)(uintptr_t)b,(unsigned)n);
        return n;
    }
    if(endpoint(backend)) {
        struct endpoint *s=endpoint(backend);
        if((s->family==AF_INET || s->family==AF_INET6) && s->type==SOCK_DGRAM)
            return datagram_io(s,writing,b,c,0,0,0);
        return stream_io(s,writing,b,c,0);
    }
    if(!writing && vfs_device_kind(backend)==3) {
        if(c<sizeof(struct kilons_input_event))return -EINVAL;
        uint64_t size=c-c%sizeof(struct kilons_input_event);
        if(size>8192)size=8192-sizeof(struct kilons_input_event)+1; /* round below */
        size-=size%sizeof(struct kilons_input_event);
        if(!user_range(b,size,1))return -EFAULT;
        int n=vfs_read(backend,(void *)(uintptr_t)b,(size_t)size);
        return n<0?-vfs_errno():n;
    }
    size_t record=vfs_directory_record_size(backend);
    if(!writing && record){
        if(c<record)return -EINVAL;
        if(!user_range(b,record,1))return -EFAULT;
        int n=vfs_read(backend,(void *)(uintptr_t)b,record);
        return n<0?-vfs_errno():n;
    }
    /* Do not split a <= PIPE_BUF write at a user page boundary.
     * Validate its entire source first, then commit all bytes or none;
     * otherwise the per-page loop would violate pipe atomicity. */
    if(writing && pipe_atomic && pipe_id(backend)>=0 && c<=PIPE_CAPACITY) {
        if(!user_range(b,c,0))return -EFAULT;
        return pipe_write_data(backend,(const char *)(uintptr_t)b,(unsigned)c,true);
    }
    while(done<c) {
        if(b>UINT64_MAX-done)return done?(long)done:-EFAULT;
        uint64_t address=b+done;
        uint64_t count=c-done;
        uint64_t page_remaining=4096U-(address&4095U);
        if(count>page_remaining)count=page_remaining;
        if(!user_range(address,count,!writing))return done?(long)done:-EFAULT;
        char *buffer=(char *)(uintptr_t)address;
        int result=0;
        if(writing) {
            if(terminal_backend(backend)) {
                for(uint64_t j=0;j<count;j++)console_tty_putc(buffer[j]);
                result=(int)count;
            } else if(pipe_id(backend)>=0) {
                result=pipe_write_data(backend,buffer,(unsigned)count,false);
            } else {
                struct vfs_info before={0};
                bool regular=vfs_fstat(backend,&before)==0 && !before.is_dir &&
                             !vfs_fifo_inode(backend) && !vfs_device_kind(backend);
                if(regular && active_io->file_soft!=UINT64_MAX) {
                    int64_t offset=vfs_get_append(backend)>0?(int64_t)before.size:
                                   vfs_offset(backend);
                    if(offset<0)return done?(long)done:-EBADF;
                    if((uint64_t)offset>=active_io->file_soft)
                        return done?(long)done:-27; /* EFBIG */
                    uint64_t room=active_io->file_soft-(uint64_t)offset;
                    if(count>room)count=room;
                }
                result=vfs_write(backend,buffer,(size_t)count);
                if(result<0)result=-vfs_errno();
                if(result>0 && regular) {
                    int64_t end=vfs_offset(backend);
                    if(end>=result)
                        ring3_shared_file_write(before.dev,before.ino,
                                                (uint64_t)(end-result),buffer,(uint64_t)result);
                }
            }
        } else {
            if(pipe_id(backend)>=0) {
                result=pipe_read_data(backend,buffer,(unsigned)count);
            } else {
                struct vfs_info before={0};
                int regular=vfs_fstat(backend,&before)==0 && !before.is_dir &&
                            !vfs_fifo_inode(backend) && !vfs_device_kind(backend);
                result=vfs_read(backend,buffer,(size_t)count);
                if(result<0)result=-vfs_errno();
                else if(result>0 && regular) {
                    int64_t end=vfs_offset(backend);
                    if(end>=result)
                        ring3_shared_file_read(before.dev,before.ino,
                                               (uint64_t)(end-result),buffer,(uint64_t)result);
                }
            }
        }
        if(result<=0)return done?(long)done:result;
        done+=(uint64_t)result;
        if((uint64_t)result<count)break;
    }
    return (long)done;
}
struct io_position { int64_t offset; int append; };
static int seek_for_io(int backend,bool writing,int64_t offset,struct io_position *saved) {
    if(backend<0 || fifo_for(backend))return -ESPIPE;
    if(offset<0)return -EINVAL;
    if(vfs_directory_record_size(backend))return -K_EISDIR;
    saved->offset=vfs_offset(backend);
    saved->append=writing && vfs_get_append(backend)>0;
    if(vfs_seek(backend,(size_t)offset)<0)return -vfs_errno();
    if(saved->append)(void)vfs_set_append(backend,0);
    return 0;
}
static long restore_io_position(int backend,struct io_position saved,long result) {
    if(saved.append)(void)vfs_set_append(backend,1);
    if(vfs_seek(backend,(size_t)saved.offset)<0)return -vfs_errno();
    return result;
}
long posix_positioned_io(bool writing,int fd,uint64_t address,uint64_t count,int64_t offset) {
    if(!valid_fd(fd) || !(task_fds[fd].mode&(writing?VFS_WRITE:VFS_READ)))return -EBADF;
    if(count>INT64_MAX)return -EINVAL;
    int backend=task_fds[fd].backend;
    struct io_position saved;
    int error=seek_for_io(backend,writing,offset,&saved);
    if(error)return error;
    long rc=transfer(writing,(unsigned)fd,address,count,true);
    return restore_io_position(backend,saved,rc);
}

struct user_iovec { uint64_t base,length; };
/* The single CPU dispatches one syscall at a time. Never keep a pointer
 * to this snapshot over a sleep. Resumed calls rebuild it. A full IOV_MAX
 * array would otherwise consume the entire 16 KiB privilege stack. */
static struct user_iovec io_vector[KILONS_IOV_MAX];

/* The user array can be unaligned. Only published user mappings may be read. */
static struct user_iovec iovec_at(uint64_t vector,unsigned index) {
    struct user_iovec entry;
    const unsigned char *src=(const unsigned char *)(uintptr_t)(vector+index*sizeof entry);
    unsigned char *dst=(unsigned char *)&entry;
    for(size_t i=0;i<sizeof entry;i++)dst[i]=src[i];
    return entry;
}
static long pipe_write_vector(int backend,int count,unsigned length) {
    /* Syscalls run serially on the active kernel CPU, as with io_vector.
     * Keep the atomic-write staging area off the privilege stack. */
    static char buffer[PIPE_CAPACITY];
    unsigned at=0;
    for(int i=0;i<count;i++) {
        struct user_iovec entry=io_vector[i];
        if(!entry.length)continue;
        if(!user_range(entry.base,entry.length,0))return -EFAULT;
        const char *src=(const char *)(uintptr_t)entry.base;
        for(uint64_t j=0;j<entry.length;j++)buffer[at++]=src[j];
    }
    return pipe_write_data(backend,buffer,length,true);
}
long posix_vector_io(bool writing,int fd,uint64_t vector,int count,int64_t offset,
                     bool positioned,uint64_t skip,uint64_t *total) {
    *total=0;
    if(!task_active || !valid_fd(fd) || !(task_fds[fd].mode&(writing?VFS_WRITE:VFS_READ)))return -EBADF;
    if(count<=0 || count>KILONS_IOV_MAX)return -EINVAL;
    if(!user_range(vector,(unsigned)count*sizeof(struct user_iovec),0))return -EFAULT;
    uint64_t sum=0;
    for(int i=0;i<count;i++) {
        struct user_iovec entry=iovec_at(vector,(unsigned)i);
        io_vector[i]=entry;
        if(entry.length>(uint64_t)INT64_MAX-sum)return -EINVAL;
        sum+=entry.length;
    }
    *total=sum;
    int backend=task_fds[fd].backend;
    if(vfs_directory_record_size(backend))return -K_EISDIR;
    struct io_position saved={0};
    if(positioned) {
        int error=seek_for_io(backend,writing,offset,&saved);
        if(error)return error;
    }
    if(!writing && !positioned && backend==-1 && sum){
        /* One readv consumes at most one line. Snapshot descriptors before
         * copying in case a destination overlaps the vector itself. */
        int job_control=posix_terminal_read_check(task_pid);
        if(job_control)return job_control;
        for(int i=0;i<count;i++){
            if(io_vector[i].length && !user_range(io_vector[i].base,io_vector[i].length,1))
                return -EFAULT;
        }
        int n=terminal_begin(&active_io->input_timer,sum);
        if(n<=0)return n;
        unsigned left=(unsigned)n;
        for(int i=0;i<count && left;i++){
            unsigned take=io_vector[i].length>left?left:(unsigned)io_vector[i].length;
            if(take)terminal_copy((char *)(uintptr_t)io_vector[i].base,take);
            left-=take;
        }
        return n;
    }
    if(writing && !skip && sum && sum<=PIPE_CAPACITY && pipe_id(backend)>=0)
        return pipe_write_vector(backend,count,(unsigned)sum);
    uint64_t done=0;
    long error=0;
    for(int i=0;i<count;i++) {
        struct user_iovec entry=io_vector[i];
        if(skip>=entry.length){skip-=entry.length;continue;}
        if(entry.base>UINT64_MAX-skip){error=-EFAULT;break;}
        uint64_t length=entry.length-skip;
        long result=transfer(writing,(unsigned)fd,entry.base+skip,length,false);
        skip=0;
        if(result<=0){error=result;break;}
        done+=(uint64_t)result;
        if((uint64_t)result<length) {
            /* For a blocking pipe the dispatcher continues a large write
             * after a reader drains the buffer. */
            break;
        }
    }
    long result=done?(long)done:error;
    return positioned?restore_io_position(backend,saved,result):result;
}
/* IPv4 loopback uses the standard sockaddr_in byte layout. Addresses are
 * kept as four network-order bytes in a uint32_t on AMD64. */
#define IPV4_LOOPBACK 0x0100007fU
#define UDP_PACKET_LIMIT NET_UDP_MAX
static unsigned next_ephemeral=49152;
static int ipv4_address(uint64_t address,uint64_t size,uint32_t *ip,unsigned *port) {
    if(size<16)return -EINVAL;
    if(!user_range(address,16,0))return -EFAULT;
    const unsigned char *p=(const unsigned char *)(uintptr_t)address;
    if(p[0]!=AF_INET || p[1])return -97;
    *port=((unsigned)p[2]<<8)|p[3];
    *ip=(uint32_t)p[4]|((uint32_t)p[5]<<8)|((uint32_t)p[6]<<16)|((uint32_t)p[7]<<24);
    return 0;
}
static int ipv4_name(uint64_t address,uint64_t lenptr,uint32_t ip,unsigned port) {
    if(!address)return lenptr?-EFAULT:0;
    if(!lenptr || !user_range(lenptr,sizeof(unsigned),1))return -EFAULT;
    unsigned cap=0;
    const unsigned char *p=(const unsigned char *)(uintptr_t)lenptr;
    for(unsigned i=0;i<sizeof cap;i++)((unsigned char *)&cap)[i]=p[i];
    unsigned char data[16]={AF_INET,0,(unsigned char)(port>>8),(unsigned char)port,
        (unsigned char)ip,(unsigned char)(ip>>8),(unsigned char)(ip>>16),(unsigned char)(ip>>24)};
    unsigned n=cap<sizeof data?cap:sizeof data,actual=sizeof data;
    if(n && !user_range(address,n,1))return -EFAULT;
    if(n)store_user(address,data,n);
    store_user(lenptr,&actual,sizeof actual);return 0;
}
/* sockaddr_in6 uses the standard 28-byte layout. Scope 2 identifies eth0. */
static int ipv6_address(uint64_t address,uint64_t size,struct net6_addr *ip,unsigned *port,unsigned *scope) {
    if(size<28)return -EINVAL;
    if(!user_range(address,28,0))return -EFAULT;
    const unsigned char *p=(const unsigned char *)(uintptr_t)address;
    if(p[0]!=AF_INET6 || p[1])return -97;
    *port=((unsigned)p[2]<<8)|p[3];
    for(unsigned i=0;i<16;i++)ip->bytes[i]=p[8+i];
    *scope=0;for(unsigned i=0;i<4;i++)((unsigned char *)scope)[i]=p[24+i];
    if(*scope && *scope!=2)return -19;
    return 0;
}
static int ipv6_name(uint64_t address,uint64_t lenptr,const struct net6_addr *ip,unsigned port,unsigned scope) {
    if(!address)return lenptr?-EFAULT:0;
    if(!lenptr || !user_range(lenptr,sizeof(unsigned),1))return -EFAULT;
    unsigned cap=0;const unsigned char *p=(const unsigned char *)(uintptr_t)lenptr;
    for(unsigned i=0;i<sizeof cap;i++)((unsigned char *)&cap)[i]=p[i];
    unsigned char data[28]={AF_INET6,0,(unsigned char)(port>>8),(unsigned char)port};
    for(unsigned i=0;i<16;i++)data[8+i]=ip->bytes[i];
    for(unsigned i=0;i<4;i++)data[24+i]=((unsigned char *)&scope)[i];
    unsigned n=cap<sizeof data?cap:sizeof data,actual=sizeof data;
    if(n && !user_range(address,n,1))return -EFAULT;
    if(n)store_user(address,data,n);
    store_user(lenptr,&actual,sizeof actual);return 0;
}
static unsigned ipv6_scope(const struct net6_addr *ip) {
    return ip->bytes[0]==0xfe && (ip->bytes[1]&0xc0)==0x80?2U:0U;
}
static int ipv6_bind(struct endpoint *s,const struct net6_addr *ip,unsigned port,unsigned scope) {
    if(s->local_port)return -EINVAL;
    if(!scope)scope=ipv6_scope(ip);
    int h;
    if(s->type==SOCK_DGRAM)h=net_udp6_bind(ip,(uint16_t)port);
    else {
        h=net_tcp6_open();
        if(h>=0) {
            int rc=net_tcp6_bind(h,ip,(uint16_t)port);
            if(rc<0){net_tcp_close(h);return rc;}
        }
    }
    if(h<0)return h;
    struct net_peer local={0};
    if(s->type==SOCK_DGRAM)(void)net_udp_name(h,&local);
    else (void)net_tcp_name(h,&local,NULL);
    s->net_handle=h;s->net_attached=true;s->local6=local.v6;
    s->local_port=local.port;s->local_scope=scope;s->state=SOCK_BOUND;return 0;
}
static bool ipv4_port_used(struct endpoint *self,unsigned type,uint32_t ip,unsigned port) {
    for(unsigned i=0;i<SOCKET_PAIRS*2;i++) {
        struct endpoint *s=&sockets[i];
        if(s==self || !s->refs || s->family!=AF_INET || s->type!=type || s->local_port!=port)continue;
        /* Accepted TCP streams share the listener's port. */
        if(type==SOCK_STREAM && s->accepted)continue;
        if(!ip || !s->local_addr || ip==s->local_addr)return true;
    }
    return false;
}
/* sockaddr addresses are stored as network-order bytes on AMD64. */
static uint32_t ipv4_host(uint32_t address) { return ((address>>24)|((address>>8)&0xff00U)|((address<<8)&0xff0000U)|(address<<24)); }
static bool ipv4_loopback(uint32_t address) { return net_is_loopback(ipv4_host(address)); }
static int ipv4_net_bind(struct endpoint *s,uint32_t ip,unsigned port) {
    if(s->net_attached)return 0;
    if(!net_ready() || ipv4_loopback(ip))return -101;
    int handle;
    if(s->type==SOCK_DGRAM)handle=net_udp_bind(ipv4_host(ip),(uint16_t)port);
    else {
        handle=net_tcp_open();
        if(handle>=0) {
            int rc=net_tcp_bind(handle,ipv4_host(ip),(uint16_t)port);
            if(rc<0){net_tcp_close(handle);return rc;}
        }
    }
    if(handle<0)return handle;
    s->net_handle=handle;s->net_attached=true;
    return 0;
}
static int ipv4_bind(struct endpoint *s,uint32_t ip,unsigned port) {
    if(ip && ip!=IPV4_LOOPBACK && !net_is_loopback(ipv4_host(ip)) &&
       (!net_ready() || ipv4_host(ip)!=net_config_get().address))return -99;
    if(s->local_port)return -22;
    bool automatic=!port;
    if(automatic) {
        unsigned attempts=16384;
        do {
            port=next_ephemeral++;
            if(next_ephemeral>65535)next_ephemeral=49152;
            if(!ipv4_port_used(s,s->type,ip,port)) {
                int rc=net_ready() && !ipv4_loopback(ip)?ipv4_net_bind(s,ip,port):0;
                if(rc==0)break;
                if(rc!=-98)return rc;
            }
            port=0;
        }while(--attempts);
        if(!port)return -98;
    } else if(ipv4_port_used(s,s->type,ip,port))return -98;
    if(!automatic && net_ready() && !ipv4_loopback(ip)) {
        int rc=ipv4_net_bind(s,ip,port);
        if(rc<0)return rc;
    }
    s->local_addr=ip;s->local_port=port;s->state=SOCK_BOUND;return 0;
}
static struct endpoint *udp_destination(uint32_t ip,unsigned port,uint32_t source,unsigned source_port) {
    if(!ipv4_loopback(ip))return NULL;
    for(unsigned i=0;i<SOCKET_PAIRS*2;i++) {
        struct endpoint *s=&sockets[i];
        if(!s->refs || s->family!=AF_INET || s->type!=SOCK_DGRAM ||
           s->local_port!=port || (s->local_addr && s->local_addr!=ip))continue;
        if(s->state==SOCK_CONNECTED && (s->remote_addr!=source || s->remote_port!=source_port))continue;
        return s;
    }
    return NULL;
}
static long datagram6_io(struct endpoint *s,bool writing,uint64_t buf,uint64_t size,unsigned flags,
                         uint64_t address,uint64_t length) {
    if(flags&~(MSG_DONTWAIT|(writing?MSG_NOSIGNAL:MSG_PEEK)))return -K_ENOTSUP;
    if(writing) {
        struct net6_addr dst=s->remote6;unsigned port=s->remote_port,scope=0;
        if(address){int rc=ipv6_address(address,length,&dst,&port,&scope);if(rc<0)return rc;}
        else if(s->state!=SOCK_CONNECTED)return -89;
        if(size>NET_MTU-48U)return -90;
        if(size && !user_range(buf,size,0))return -EFAULT;
        if(!s->net_attached) {
            struct net6_addr any={{0}};int rc=ipv6_bind(s,&any,0,0);if(rc<0)return rc;
        }
        return net_udp6_sendto(s->net_handle,(const void *)(uintptr_t)buf,(size_t)size,&dst,(uint16_t)port);
    }
    if(!s->net_attached)return -EAGAIN;
    size_t cap=size>NET_UDP_MAX?NET_UDP_MAX:(size_t)size;
    if(cap && !user_range(buf,cap,1))return -EFAULT;
    struct net_peer src={0};
    int rc=net_udp_recvfrom(s->net_handle,(void *)(uintptr_t)buf,cap,&src,(flags&MSG_PEEK)!=0);
    if(rc>=0 && address){int n=ipv6_name(address,length,&src.v6,src.port,ipv6_scope(&src.v6));if(n<0)return n;}
    return rc;
}
static long datagram_io(struct endpoint *s,bool writing,uint64_t buf,uint64_t size,unsigned flags,
                        uint64_t address,uint64_t length) {
    if(s->family==AF_INET6)return datagram6_io(s,writing,buf,size,flags,address,length);
    if(flags&~(MSG_DONTWAIT|(writing?MSG_NOSIGNAL:MSG_PEEK)))return -K_ENOTSUP;
    if(writing) {
        uint32_t ip=s->remote_addr;unsigned port=s->remote_port;
        if(address){int rc=ipv4_address(address,length,&ip,&port);if(rc<0)return rc;}
        else if(s->state!=SOCK_CONNECTED)return -89;
        if(!ip)ip=IPV4_LOOPBACK;
        if(!port)return -22;
        if(size>UDP_PACKET_LIMIT)return -90;
        if(size && !user_range(buf,size,0))return -EFAULT;
        if(!s->local_port){int rc=ipv4_bind(s,0,0);if(rc<0)return rc;}
        if(!ipv4_loopback(ip)) {
            int rc=ipv4_net_bind(s,s->local_addr,s->local_port);
            if(rc<0)return rc;
            return net_udp_sendto(s->net_handle,(const void *)(uintptr_t)buf,(size_t)size,
                                  ipv4_host(ip),(uint16_t)port);
        }
        uint32_t source=s->local_addr?s->local_addr:IPV4_LOOPBACK;
        struct endpoint *dst=udp_destination(ip,port,source,s->local_port);
        /* UDP drops packets for absent or full receivers. */
        if(!dst || dst->packet_count==16 || size>NET_UDP_MAX-dst->count)return (long)size;
        unsigned tail=(dst->packet_head+dst->packet_count)%16;
        dst->packets[tail].length=(unsigned)size;dst->packets[tail].address=source;
        dst->packets[tail].port=s->local_port;
        const unsigned char *src=(const unsigned char *)(uintptr_t)buf;
        for(unsigned i=0;i<size;i++)dst->bytes[(dst->head+dst->count+i)%NET_UDP_MAX]=src[i];
        dst->count+=(unsigned)size;dst->packet_count++;return (long)size;
    }
    if(!s->packet_count) {
        if(!s->net_attached)return -EAGAIN;
        size_t cap=size>NET_UDP_MAX?NET_UDP_MAX:(size_t)size;
        if(cap && !user_range(buf,cap,1))return -EFAULT;
        struct net_peer source={0};
        int rc=net_udp_recvfrom(s->net_handle,(void *)(uintptr_t)buf,cap,&source,
                                (flags&MSG_PEEK)!=0);
        if(rc>=0 && address) {
            int name_rc=ipv4_name(address,length,ipv4_host(source.address),source.port);
            if(name_rc<0)return name_rc;
        }
        return rc;
    }
    unsigned index=s->packet_head,full=s->packets[index].length;
    unsigned copied=size<full?(unsigned)size:full;
    if(copied && !user_range(buf,copied,1))return -EFAULT;
    if(address){int rc=ipv4_name(address,length,s->packets[index].address,s->packets[index].port);
        if(rc<0)return rc;}
    unsigned char *dst=(unsigned char *)(uintptr_t)buf;
    for(unsigned i=0;i<copied;i++)dst[i]=s->bytes[(s->head+i)%NET_UDP_MAX];
    if(!(flags&MSG_PEEK)) {
        s->head=(s->head+full)%NET_UDP_MAX;s->count-=full;
        s->packet_head=(index+1)%16;s->packet_count--;
    }
    return (long)copied;
}
static long internet_socket_call(uint64_t nr,struct endpoint *s,uint64_t b,uint64_t c,uint64_t d) {
    int status=socket_net_update(s);
    if(nr==KILONS_SYS_CONNECT && s->connect_pending) {
        if(status<0) {
            s->connect_pending=false;socket_net_close(s);s->state=SOCK_BOUND;
            return status;
        }
        if(s->state==SOCK_CONNECTED){s->connect_pending=false;return 0;}
        return -EAGAIN;
    }
    if(nr==KILONS_SYS_GETSOCKNAME || nr==KILONS_SYS_GETPEERNAME) {
        if(status<0 && nr==KILONS_SYS_GETPEERNAME)return status;
        if(s->net_attached && s->type==SOCK_STREAM && s->state==SOCK_CONNECTED) {
            struct net_peer local={0},remote={0};
            if(!net_tcp_name(s->net_handle,&local,&remote)) {
                s->local_addr=ipv4_host(local.address);s->local_port=local.port;
                s->remote_addr=ipv4_host(remote.address);s->remote_port=remote.port;
            }
        }
        if(nr==KILONS_SYS_GETPEERNAME && s->state!=SOCK_CONNECTED)return -107;
        return ipv4_name(b,c,nr==KILONS_SYS_GETPEERNAME?s->remote_addr:s->local_addr,
                         nr==KILONS_SYS_GETPEERNAME?s->remote_port:s->local_port);
    }
    if(nr==KILONS_SYS_LISTEN) {
        if(s->type!=SOCK_STREAM)return -95;
        if(!s->local_port){int rc=ipv4_bind(s,0,0);if(rc<0)return rc;}
        if(s->state!=SOCK_BOUND && s->state!=SOCK_LISTENING)return -22;
        int backlog=(int)b;
        s->backlog=backlog<=0?1U:(unsigned)backlog>KILONS_LISTEN_MAX?KILONS_LISTEN_MAX:(unsigned)backlog;
        if(s->net_attached) {
            int rc=net_tcp_listen(s->net_handle,s->backlog);
            if(rc<0)return rc;
        }
        s->state=SOCK_LISTENING;return 0;
    }
    if(nr==KILONS_SYS_ACCEPT || nr==KILONS_SYS_ACCEPT4) {
        if(s->type!=SOCK_STREAM || s->state!=SOCK_LISTENING)return -22;
        unsigned flags=nr==KILONS_SYS_ACCEPT4?(unsigned)d:0;
        if(flags&~(SOCK_CLOEXEC|SOCK_CLOFORK|SOCK_NONBLOCK))return -EINVAL;
        if(!s->queued) {
            if(!s->net_attached)return -EAGAIN;
            int fd=find_free_fd(0);if(fd<0)return fd;
            int index=socket_allocate();if(index<0)return -K_ENFILE;
            struct net_peer remote={0},local={0};
            int handle=net_tcp_accept(s->net_handle,&remote);
            if(handle<0)return handle;
            struct endpoint *accepted=&sockets[index];
            accepted->refs=1;accepted->family=AF_INET;accepted->type=SOCK_STREAM;
            accepted->state=SOCK_CONNECTED;accepted->accepted=true;
            accepted->net_attached=true;accepted->net_handle=handle;
            (void)net_tcp_name(handle,&local,NULL);
            accepted->local_addr=ipv4_host(local.address);accepted->local_port=local.port;
            accepted->remote_addr=ipv4_host(remote.address);accepted->remote_port=remote.port;
            if(b) {
                int rc=ipv4_name(b,c,accepted->remote_addr,accepted->remote_port);
                if(rc<0){socket_release(accepted);return rc;}
            }
            accepted->flags=flags&SOCK_NONBLOCK;
            task_fds[fd]=(struct task_fd){SOCKET_BASE-index,VFS_READ|VFS_WRITE,1};
            active_io->fd_flags[fd]=descriptor_flags(flags);return fd;
        }
        int fd=find_free_fd(0);if(fd<0)return fd;
        unsigned index=s->pending[s->queue_head];
        if(index>=SOCKET_PAIRS*2)return -K_EIO;
        struct endpoint *accepted=&sockets[index];
        if(b){int rc=ipv4_name(b,c,accepted->remote_addr,accepted->remote_port);if(rc<0)return rc;}
        s->queue_head=(s->queue_head+1U)%KILONS_LISTEN_MAX;s->queued--;
        accepted->flags=flags&SOCK_NONBLOCK;
        task_fds[fd]=(struct task_fd){SOCKET_BASE-(int)index,VFS_READ|VFS_WRITE,1};
        active_io->fd_flags[fd]=descriptor_flags(flags);return fd;
    }
    if(nr!=KILONS_SYS_BIND && nr!=KILONS_SYS_CONNECT)return -ENOSYS;
    uint32_t ip;unsigned port;
    int rc=ipv4_address(b,c,&ip,&port);if(rc<0)return rc;
    if(nr==KILONS_SYS_BIND) {
        if(s->state!=SOCK_NEW)return -22;
        return ipv4_bind(s,ip,port);
    }
    if(s->type==SOCK_STREAM && s->state==SOCK_CONNECTED)return -106;
    if(s->state==SOCK_CONNECTING)return -115;
    if(s->state!=SOCK_NEW && s->state!=SOCK_BOUND &&
       !(s->type==SOCK_DGRAM && s->state==SOCK_CONNECTED))return -22;
    if(!ip)ip=IPV4_LOOPBACK;
    if(!port)return -22;
    if(!s->local_port){rc=ipv4_bind(s,ipv4_loopback(ip)?ip:0,0);if(rc<0)return rc;}
    if(!ipv4_loopback(ip)) {
        rc=ipv4_net_bind(s,s->local_addr,s->local_port);
        if(rc<0)return rc;
        if(s->type==SOCK_DGRAM) {
            rc=net_udp_connect(s->net_handle,ipv4_host(ip),(uint16_t)port);
            if(rc<0)return rc;
            s->remote_addr=ip;s->remote_port=port;s->state=SOCK_CONNECTED;return 0;
        }
        rc=net_tcp_connect(s->net_handle,ipv4_host(ip),(uint16_t)port);
        if(rc!=-115){socket_net_close(s);return rc;}
        s->remote_addr=ip;s->remote_port=port;s->state=SOCK_CONNECTING;
        if(s->flags&O_NONBLOCK)return -115;
        s->connect_pending=true;return -EAGAIN;
    }
    socket_net_close(s);
    if(s->type==SOCK_DGRAM) {
        if(!s->local_addr)s->local_addr=IPV4_LOOPBACK;
        s->remote_addr=ip;s->remote_port=port;s->state=SOCK_CONNECTED;return 0;
    }
    int listener=-1;
    for(unsigned i=0;i<SOCKET_PAIRS*2;i++) {
        struct endpoint *l=&sockets[i];
        if(l->refs && l->family==AF_INET && l->type==SOCK_STREAM && l->state==SOCK_LISTENING &&
           l->local_port==port && (!l->local_addr || l->local_addr==ip)){listener=(int)i;break;}
    }
    if(listener<0)return -111;
    struct endpoint *l=&sockets[listener];
    if(l->queued>=l->backlog){s->waiting_listener=listener;return -EAGAIN;}
    struct endpoint *other=peer(s);
    if(other->refs)return -K_ENFILE;
    if(!s->local_addr)s->local_addr=IPV4_LOOPBACK;
    s->remote_addr=ip;s->remote_port=port;s->state=SOCK_CONNECTED;s->waiting_listener=-1;
    other->refs=1;other->family=AF_INET;other->type=SOCK_STREAM;other->state=SOCK_CONNECTED;other->accepted=true;
    other->local_addr=ip;other->local_port=port;
    other->remote_addr=s->local_addr?s->local_addr:IPV4_LOOPBACK;other->remote_port=s->local_port;
    unsigned tail=(l->queue_head+l->queued)%KILONS_LISTEN_MAX;
    l->pending[tail]=(unsigned)(other-sockets);l->queued++;return 0;
}

static long internet6_socket_call(uint64_t nr,struct endpoint *s,uint64_t b,uint64_t c,uint64_t d) {
    int status=socket_net_update(s);
    if(nr==KILONS_SYS_CONNECT && s->connect_pending) {
        if(status<0){s->connect_pending=false;socket_net_close(s);s->local_port=0;s->state=SOCK_NEW;return status;}
        if(s->state==SOCK_CONNECTED){s->connect_pending=false;return 0;}
        return -EAGAIN;
    }
    if(nr==KILONS_SYS_GETSOCKNAME || nr==KILONS_SYS_GETPEERNAME) {
        if(nr==KILONS_SYS_GETPEERNAME && s->state!=SOCK_CONNECTED)return status<0?status:-107;
        if(s->net_attached && s->type==SOCK_STREAM) {
            struct net_peer local={0},remote={0};
            if(!net_tcp_name(s->net_handle,&local,&remote)) {
                s->local6=local.v6;s->local_port=local.port;
                if(s->state==SOCK_CONNECTED){s->remote6=remote.v6;s->remote_port=remote.port;}
            }
        }
        return nr==KILONS_SYS_GETPEERNAME?ipv6_name(b,c,&s->remote6,s->remote_port,s->remote_scope):
                                           ipv6_name(b,c,&s->local6,s->local_port,s->local_scope);
    }
    if(nr==KILONS_SYS_LISTEN) {
        if(s->type!=SOCK_STREAM)return -95;
        if(!s->local_port){struct net6_addr any={{0}};int rc=ipv6_bind(s,&any,0,0);if(rc<0)return rc;}
        if(s->state!=SOCK_BOUND && s->state!=SOCK_LISTENING)return -22;
        int backlog=(int)b;s->backlog=backlog<=0?1U:(unsigned)backlog>KILONS_LISTEN_MAX?KILONS_LISTEN_MAX:(unsigned)backlog;
        int rc=net_tcp_listen(s->net_handle,s->backlog);if(rc<0)return rc;
        s->state=SOCK_LISTENING;return 0;
    }
    if(nr==KILONS_SYS_ACCEPT || nr==KILONS_SYS_ACCEPT4) {
        if(s->type!=SOCK_STREAM || s->state!=SOCK_LISTENING)return -22;
        unsigned flags=nr==KILONS_SYS_ACCEPT4?(unsigned)d:0;
        if(flags&~(SOCK_CLOEXEC|SOCK_CLOFORK|SOCK_NONBLOCK))return -EINVAL;
        int fd=find_free_fd(0);if(fd<0)return fd;
        int index=socket_allocate();if(index<0)return -K_ENFILE;
        struct net_peer local={0},remote={0};int h=net_tcp_accept(s->net_handle,&remote);if(h<0)return h;
        struct endpoint *a=&sockets[index];a->refs=1;a->family=AF_INET6;a->type=SOCK_STREAM;
        a->state=SOCK_CONNECTED;a->accepted=true;a->net_attached=true;a->net_handle=h;
        (void)net_tcp_name(h,&local,NULL);a->local6=local.v6;a->local_port=local.port;
        a->remote6=remote.v6;a->remote_port=remote.port;
        a->local_scope=ipv6_scope(&a->local6);a->remote_scope=ipv6_scope(&a->remote6);
        if(b){int rc=ipv6_name(b,c,&a->remote6,a->remote_port,a->remote_scope);if(rc<0){socket_release(a);return rc;}}
        a->flags=flags&SOCK_NONBLOCK;
        task_fds[fd]=(struct task_fd){SOCKET_BASE-index,VFS_READ|VFS_WRITE,1};
        active_io->fd_flags[fd]=descriptor_flags(flags);return fd;
    }
    if(nr!=KILONS_SYS_BIND && nr!=KILONS_SYS_CONNECT)return -ENOSYS;
    struct net6_addr ip;unsigned port,scope;
    int rc=ipv6_address(b,c,&ip,&port,&scope);if(rc<0)return rc;
    if(nr==KILONS_SYS_BIND) {
        if(s->state!=SOCK_NEW)return -22;
        return ipv6_bind(s,&ip,port,scope);
    }
    if(s->type==SOCK_STREAM && s->state==SOCK_CONNECTED)return -106;
    if(s->state==SOCK_CONNECTING)return -115;
    if(s->state!=SOCK_NEW && s->state!=SOCK_BOUND && !(s->type==SOCK_DGRAM && s->state==SOCK_CONNECTED))return -22;
    if(!port)return -22;
    if(!s->net_attached) {
        struct net6_addr any={{0}};rc=ipv6_bind(s,&any,0,0);if(rc<0)return rc;
    }
    s->remote6=ip;s->remote_port=port;s->remote_scope=scope?scope:ipv6_scope(&ip);
    if(s->type==SOCK_DGRAM) {
        rc=net_udp6_connect(s->net_handle,&ip,(uint16_t)port);if(rc<0)return rc;
        s->state=SOCK_CONNECTED;return 0;
    }
    rc=net_tcp6_connect(s->net_handle,&ip,(uint16_t)port);
    if(rc!=-115)return rc;
    s->state=SOCK_CONNECTING;
    if(s->flags&O_NONBLOCK)return -115;
    s->connect_pending=true;return -EAGAIN;
}

/* Copy a pathname sockaddr into a bounded kernel buffer. Abstract names
 * have no filesystem representation and are deliberately unsupported. */
static int unix_address(uint64_t addr,uint64_t size,char path[KILONS_UNIX_PATH_MAX])
{
    if(size<3 || size>2+KILONS_UNIX_PATH_MAX)return -EINVAL;
    if(!user_range(addr,size,0))return -EFAULT;
    const unsigned char *p=(const unsigned char *)(uintptr_t)addr;
    if((unsigned)p[0]+((unsigned)p[1]<<8)!=AF_UNIX)return -97;
    unsigned i=0;
    while(i<size-2 && p[i+2]){path[i]=(char)p[i+2];i++;}
    if(!i)return -EINVAL;
    if(i>=KILONS_UNIX_PATH_MAX)return -K_ENAMETOOLONG;
    path[i]=0;return 0;
}

static int unix_name(uint64_t addr,uint64_t lenptr,const char *path)
{
    if(!addr)return lenptr?-EFAULT:0;
    if(!lenptr || !user_range(lenptr,sizeof(unsigned),1))return -EFAULT;
    unsigned cap=0;
    const unsigned char *in=(const unsigned char *)(uintptr_t)lenptr;
    for(unsigned i=0;i<sizeof cap;i++)((unsigned char *)&cap)[i]=in[i];
    unsigned char data[2+KILONS_UNIX_PATH_MAX]={AF_UNIX,0};
    unsigned n=2;
    if(path[0]) {
        while(n<sizeof data && path[n-2]){data[n]=(unsigned char)path[n-2];n++;}
        if(n<sizeof data)n++;
    }
    unsigned copied=cap<n?cap:n;
    if(copied && !user_range(addr,copied,1))return -EFAULT;
    if(copied)store_user(addr,data,copied);
    store_user(lenptr,&n,sizeof n);
    return 0;
}

static struct kilons_ucred socket_credentials(void)
{
    return (struct kilons_ucred){(int)process_thread_group(task_pid),active_io->uid,active_io->gid};
}
static long unix_socket_call(uint64_t nr,uint64_t a,uint64_t b,uint64_t c,uint64_t d)
{
    if(nr==KILONS_SYS_SOCKET) {
        if(a!=AF_UNIX && a!=AF_INET && a!=AF_INET6)return -97;
        unsigned type=(unsigned)(b&~(uint64_t)(SOCK_CLOEXEC|SOCK_CLOFORK|SOCK_NONBLOCK));
        if(type!=SOCK_STREAM && !((a==AF_INET || a==AF_INET6) && type==SOCK_DGRAM))return -94;
        if(c && !((a==AF_INET || a==AF_INET6) && ((type==SOCK_STREAM && c==IPPROTO_TCP) ||
                                   (type==SOCK_DGRAM && c==IPPROTO_UDP))))return -93;
        int fd=find_free_fd(0);if(fd<0)return fd;
        int index=socket_allocate();if(index<0)return -K_ENFILE;
        struct endpoint *s=&sockets[index];s->refs=1;s->flags=b&SOCK_NONBLOCK;
        s->family=(unsigned)a;s->type=type;s->owner=socket_credentials();
        task_fds[fd]=(struct task_fd){SOCKET_BASE-index,VFS_READ|VFS_WRITE,1};
        active_io->fd_flags[fd]=descriptor_flags(b);return fd;
    }
    if(!valid_fd(a))return -EBADF;
    struct endpoint *s=endpoint(task_fds[a].backend);
    if(!s)return -88;
    if(s->family==AF_INET)return internet_socket_call(nr,s,b,c,d);
    if(s->family==AF_INET6)return internet6_socket_call(nr,s,b,c,d);
    if(nr==KILONS_SYS_GETSOCKNAME || nr==KILONS_SYS_GETPEERNAME) {
        if(nr==KILONS_SYS_GETPEERNAME && s->state!=SOCK_CONNECTED)return -107;
        return unix_name(b,c,nr==KILONS_SYS_GETPEERNAME?peer(s)->address:s->address);
    }
    if(nr==KILONS_SYS_LISTEN) {
        if(s->state!=SOCK_BOUND && s->state!=SOCK_LISTENING)return -22;
        int backlog=(int)b;
        s->backlog=backlog<=0?1U:(unsigned)backlog>KILONS_LISTEN_MAX?KILONS_LISTEN_MAX:(unsigned)backlog;
        s->owner=socket_credentials();s->state=SOCK_LISTENING;return 0;
    }
    if(nr==KILONS_SYS_BIND || nr==KILONS_SYS_CONNECT) {
        if(nr==KILONS_SYS_BIND && s->state!=SOCK_NEW)return -22;
        if(nr==KILONS_SYS_CONNECT && s->state==SOCK_CONNECTED)return -106;
        if(nr==KILONS_SYS_CONNECT && s->state!=SOCK_NEW && s->state!=SOCK_BOUND)return -22;
        char path[KILONS_UNIX_PATH_MAX];struct vfs_base base={0};
        int rc=unix_address(b,c,path);if(rc<0)return rc;
        if(path[0]!='/') {base.dir=cwd_path();if(!base.dir)return -ENOENT;}
        if(nr==KILONS_SYS_BIND) {
            rc=vfs_mksocket_from(base,path,0777U&~active_io->mask);
            if(rc<0)return vfs_errno()==17?-98:-vfs_errno();
            struct vfs_info info;
            if(vfs_stat_from(base,path,&info,0)<0)return -vfs_errno();
            s->bound_inode=info.ino;s->bound_device=info.dev;s->state=SOCK_BOUND;
            for(unsigned i=0;i<sizeof s->address;i++){s->address[i]=path[i];if(!path[i])break;}
            return 0;
        }
        struct vfs_info info;
        if(vfs_stat_from(base,path,&info,0)<0)return -vfs_errno();
        if((info.mode&0170000U)!=0140000U)return -111;
        if(vfs_accessat_from(base,path,2,0)<0)return -vfs_errno();
        int listener=-1;
        for(int i=0;i<SOCKET_PAIRS*2;i++)
            if(sockets[i].refs && sockets[i].state==SOCK_LISTENING && sockets[i].bound_inode==info.ino &&
               sockets[i].bound_device==info.dev)
                {listener=i;break;}
        if(listener<0)return -111;
        struct endpoint *l=&sockets[listener];
        if(l->queued>=l->backlog){s->waiting_listener=listener;return -EAGAIN;}
        struct endpoint *other=peer(s);
        if(other->refs)return -K_ENFILE;
        other->refs=1;other->state=SOCK_CONNECTED;
        s->owner=socket_credentials();s->peer_cred=l->owner;
        other->owner=l->owner;other->peer_cred=s->owner;
        s->state=SOCK_CONNECTED;s->waiting_listener=-1;
        for(unsigned i=0;i<sizeof other->address;i++){other->address[i]=l->address[i];if(!other->address[i])break;}
        unsigned tail=(l->queue_head+l->queued)%KILONS_LISTEN_MAX;
        l->pending[tail]=(unsigned)(other-sockets);l->queued++;
        return 0;
    }
    if(nr==KILONS_SYS_ACCEPT || nr==KILONS_SYS_ACCEPT4) {
        unsigned flags=nr==KILONS_SYS_ACCEPT4?(unsigned)d:0;
        if(flags&~(SOCK_CLOEXEC|SOCK_CLOFORK|SOCK_NONBLOCK))return -EINVAL;
        if(s->state!=SOCK_LISTENING)return -22;
        if(!s->queued)return -EAGAIN;
        int fd=find_free_fd(0);if(fd<0)return fd;
        unsigned index=s->pending[s->queue_head];
        if(index>=SOCKET_PAIRS*2)return -K_EIO;
        struct endpoint *accepted=&sockets[index];
        if(b) {int rc=unix_name(b,c,peer(accepted)->address);if(rc<0)return rc;}
        s->queue_head=(s->queue_head+1U)%KILONS_LISTEN_MAX;s->queued--;
        accepted->flags=flags&SOCK_NONBLOCK;
        task_fds[fd]=(struct task_fd){SOCKET_BASE-(int)index,VFS_READ|VFS_WRITE,1};
        active_io->fd_flags[fd]=descriptor_flags(flags);return fd;
    }
    return -ENOSYS;
}

#include "socket_message.inc"

long posix_socket_message(uint64_t nr,uint64_t a,uint64_t b,uint64_t c,uint64_t d,uint64_t e,uint64_t f) {
    if(!task_active)return -ENOSYS;
    if(nr==KILONS_SYS_SENDMSG || nr==KILONS_SYS_RECVMSG)
        return posix_stream_message(nr==KILONS_SYS_RECVMSG,(int)a,b,(unsigned)c);
    if(nr==KILONS_SYS_SOCKET || nr==KILONS_SYS_BIND || nr==KILONS_SYS_LISTEN ||
       nr==KILONS_SYS_CONNECT || nr==KILONS_SYS_ACCEPT || nr==KILONS_SYS_ACCEPT4 ||
       nr==KILONS_SYS_GETSOCKNAME || nr==KILONS_SYS_GETPEERNAME)
        return unix_socket_call(nr,a,b,c,d);
    if(nr==KILONS_SYS_SOCKETPAIR) {
        if(a!=AF_UNIX)return -97;
        if((b&~(uint64_t)(SOCK_CLOEXEC|SOCK_CLOFORK|SOCK_NONBLOCK))!=SOCK_STREAM)return -94;
        if(c)return -93;
        if(!user_range(d,2*sizeof(int),1))return -EFAULT;
        int fds[2];
        fds[0]=find_free_fd(0);if(fds[0]<0)return fds[0];
        fds[1]=find_free_fd((unsigned)fds[0]+1U);if(fds[1]<0)return fds[1];
        int index=socket_allocate();
        if(index<0)return -K_ENFILE;
        for(int i=0;i<2;i++) {
            struct endpoint *side=&sockets[index+i];
            side->refs=1;side->count=side->head=0;
            side->flags=b&SOCK_NONBLOCK;
            side->shut_read=side->shut_write=false;
            side->state=SOCK_CONNECTED;side->owner=side->peer_cred=socket_credentials();
            task_fds[fds[i]]=(struct task_fd){SOCKET_BASE-index-i,VFS_READ|VFS_WRITE,1};
            active_io->fd_flags[fds[i]]=descriptor_flags(b);
        }
        store_user(d,fds,sizeof fds);
        return 0;
    }
    if(!valid_fd(a))return -EBADF;
    struct endpoint *side=endpoint(task_fds[a].backend);
    if(!side)return -88;
    if(nr==KILONS_SYS_SHUTDOWN) {
        if(b>SHUT_RDWR)return -EINVAL;
        if(side->state!=SOCK_CONNECTED)return -107;
        socket_shutdown(side,(int)b);
        return 0;
    }
    if(nr==KILONS_SYS_GETSOCKOPT) {
        if(b!=SOL_SOCKET)return -92;
        if(!user_range(e,sizeof(unsigned),1))return -EFAULT;
        unsigned size=0;
        for(unsigned i=0;i<sizeof size;i++)((unsigned char *)&size)[i]=((const unsigned char *)(uintptr_t)e)[i];
        if(c==SO_PEERCRED) {
            if(side->family!=AF_UNIX || side->state!=SOCK_CONNECTED)return -107;
            if(size>sizeof(side->peer_cred))size=sizeof(side->peer_cred);
            if(size && !user_range(d,size,1))return -EFAULT;
            store_user(d,&side->peer_cred,size);store_user(e,&size,sizeof size);return 0;
        }
        if(size>sizeof(int))size=sizeof(int);
        if(size && !user_range(d,size,1))return -EFAULT;
        int value;
        switch(c) {
        case SO_TYPE:value=(int)side->type;break;
        case SO_ERROR: {
            int rc=side->net_attached && side->type==SOCK_DGRAM ?
                net_udp_take_error(side->net_handle) : socket_net_update(side);
            value=rc<0?-rc:0;
            if(rc<0 && side->net_attached && side->type==SOCK_STREAM) {
                socket_net_close(side);side->connect_pending=false;side->state=SOCK_BOUND;
            }
            break;
        }
        case SO_RCVBUF:case SO_SNDBUF:value=SOCKET_CAPACITY;break;
        default:return -92;
        }
        store_user(d,&value,size);
        store_user(e,&size,sizeof size);
        return 0;
    }
    bool writing=nr==KILONS_SYS_SEND;
    if(!writing && nr!=KILONS_SYS_RECV)return -ENOSYS;
    if(d&~(uint64_t)(MSG_DONTWAIT|(writing?MSG_NOSIGNAL:MSG_PEEK)))return -K_ENOTSUP;
    if(c>INT64_MAX)return -EINVAL;
    if((side->family==AF_INET || side->family==AF_INET6) && side->type==SOCK_DGRAM)
        return datagram_io(side,writing,b,c,(unsigned)d,e,f);
    if(e && !writing) {
        int rc=side->family==AF_INET?ipv4_name(e,f,side->remote_addr,side->remote_port):
            side->family==AF_INET6?ipv6_name(e,f,&side->remote6,side->remote_port,side->remote_scope):
            unix_name(e,f,peer(side)->address);
        if(rc<0)return rc;
    }
    if(e && writing)return -K_ENOTSUP;
    return stream_io(side,writing,b,c,(unsigned)d);
}
long posix_socket_call(uint64_t nr,uint64_t a,uint64_t b,uint64_t c,uint64_t d,uint64_t e) {
    return posix_socket_message(nr,a,b,c,d,e,0);
}

long posix_dispatch(uint64_t nr,uint64_t a,uint64_t b,uint64_t c) {
    if(!task_active) return -ENOSYS;
    if(nr==KILONS_SYS_EVENTFD)return event_create(a,(unsigned)b);
    if(nr==KILONS_SYS_PROC_SNAPSHOT) {
        struct kilons_proc_info info;
        if(!user_range(b,sizeof info,1))return -EFAULT;
        if(a>0x7ffffffeU)return -EINVAL;
        int next=process_snapshot((unsigned)a,&info);
        if(next>0)store_user(b,&info,sizeof info);
        return next;
    }
    if(nr==KILONS_SYS_MOUNT_INFO) {
        struct vfs_mount_info info;
        struct kilons_mount_info out={0};
        if(!user_range(b,sizeof out,1))return -EFAULT;
        if(a>0x7fffffffU)return -EINVAL;
        int rc=vfs_mount_info((unsigned)a,&info);
        if(rc==1) {
            for(unsigned i=0;i<sizeof out.path;i++)out.path[i]=info.path[i];
            out.readonly=info.read_only;out.open_descriptors=info.open_descriptors;
            store_user(b,&out,sizeof out);
        }
        return rc;
    }
    if(nr==KILONS_SYS_MOUNT) {
        if(active_io->uid!=0)return -K_EPERM;
        if(c<KILONS_FS_KILOFS || c>KILONS_FS_ISO9660)return -EINVAL;
        char source[256],target[256];struct vfs_base sb={0},tb={0};
        int rc=user_path_at(-100,a,source,&sb);if(rc<0)return rc;
        rc=user_path_at(-100,b,target,&tb);if(rc<0)return rc;
        int fd=vfs_open_mode_from(sb,source,VFS_READ,0,0);
        if(fd<0)return -vfs_errno();
        int kind=vfs_device_kind(fd);
        (void)vfs_close(fd);
        if(kind<7)return -K_ENOTSUP;
        if(c==KILONS_FS_KILOFS)rc=vfs_mount_kilofs_extra(target,kind-7);
        else if(c==KILONS_FS_FAT32)rc=vfs_mount_fat32(target,kind-7);
        else if(c==KILONS_FS_EXFAT)rc=vfs_mount_exfat(target,kind-7);
        else rc=vfs_mount_iso9660(target,kind-7);
        return rc<0?-vfs_errno():0;
    }
    if(nr==KILONS_SYS_UMOUNT) {
        if(active_io->uid!=0)return -K_EPERM;
        char path[256];struct vfs_base base={0};
        int rc=user_path_at(-100,a,path,&base);if(rc<0)return rc;
        rc=vfs_umount(path);return rc<0?-vfs_errno():0;
    }
    if(nr==KILONS_SYS_BOOT_LOG) {
#ifdef KILONS_HOST_TEST
        (void)a;(void)b;(void)c;
        return -ENOSYS;
#else
        if(c>4096)return -EINVAL;
        if(!c)return 0;
        if(!user_range(b,c,1))return -EFAULT;
        char bytes[256];
        size_t n=console_log_read((size_t)a,bytes,c<sizeof bytes?(size_t)c:sizeof bytes);
        if(n)store_user(b,bytes,n);
        return (long)n;
#endif
    }
    if(nr==KILONS_SYS_GETENTROPY) {
        if(b>256)return -EINVAL;
        if(!b)return 0;
        if(!user_range(a,b,1))return -EFAULT;
        unsigned eax=1,ebx,ecx,edx;
        __asm__ volatile("cpuid" : "+a"(eax),"=b"(ebx),"=c"(ecx),"=d"(edx));
        if(!(ecx&(1U<<30)))return -K_EIO;
        unsigned char bytes[256];
        for(unsigned i=0;i<b;) {
            uint64_t value=0;
            unsigned char ready=0;
            for(unsigned attempt=0;attempt<10 && !ready;attempt++)
                ready=kilons_rdrand64(&value);
            if(!ready)return -K_EIO;
            for(unsigned j=0;j<8 && i<b;j++,i++)bytes[i]=(unsigned char)(value>>(j*8));
        }
        store_user(a,bytes,(size_t)b);
        return 0;
    }
    if(nr==KILONS_SYS_GETRESUID || nr==KILONS_SYS_GETRESGID) {
        if(!user_range(a,sizeof(uint32_t),1) || !user_range(b,sizeof(uint32_t),1) ||
           !user_range(c,sizeof(uint32_t),1))return -EFAULT;
        uint32_t real=nr==KILONS_SYS_GETRESUID?active_io->ruid:active_io->rgid;
        uint32_t effective=nr==KILONS_SYS_GETRESUID?active_io->uid:active_io->gid;
        uint32_t saved=nr==KILONS_SYS_GETRESUID?active_io->suid:active_io->sgid;
        store_user(a,&real,sizeof real);store_user(b,&effective,sizeof effective);
        store_user(c,&saved,sizeof saved);
        return 0;
    }
    if(nr==KILONS_SYS_SETRESUID || nr==KILONS_SYS_SETRESGID) {
        int group=nr==KILONS_SYS_SETRESGID;
        uint32_t *real=group?&active_io->rgid:&active_io->ruid;
        uint32_t *effective=group?&active_io->gid:&active_io->uid;
        uint32_t *saved=group?&active_io->sgid:&active_io->suid;
        uint32_t values[]={(uint32_t)a,(uint32_t)b,(uint32_t)c};
        if(active_io->uid!=0) {
            for(unsigned i=0;i<3;i++)
                if(values[i]!=UINT32_MAX && values[i]!=*real &&
                   values[i]!=*effective && values[i]!=*saved)return -K_EPERM;
        }
        if(values[0]!=UINT32_MAX)*real=values[0];
        if(values[1]!=UINT32_MAX)*effective=values[1];
        if(values[2]!=UINT32_MAX)*saved=values[2];
        vfs_set_credentials(active_io->uid,active_io->gid);
        return 0;
    }
    if(nr<=1)return transfer(nr==1,a,b,c,true);
    if(nr==KILONS_SYS_TTY) {
        if(!valid_fd(a))return -EBADF;
        int backend=task_fds[a].backend;
        /* FIONREAD reports bytes immediately readable from the open description. */
        if(b==KILONS_FIONREAD) {
            int count=0;
            unsigned side=0;
            struct pty_pair *pty=pty_for(backend,&side);
            struct endpoint *sock=endpoint(backend);
            int pi=pipe_id(backend);
            if(pty && pty->used) {
                count=side ? (pty->attr.c_lflag&ICANON ?
                    (pty->record_count?pty->records[pty->record_head]:0) : pty->input.count)
                    : pty->output.count;
            } else if(sock && sock->refs) {
                count=(int)((sock->type==SOCK_DGRAM && sock->packet_count)?
                    sock->packets[sock->packet_head].length : sock->count);
            } else if(pi>=0 && pipe_accepts(backend,false) && pipes[pi].used) {
                count=(int)pipes[pi].count;
            } else if(terminal_backend(backend)) {
                terminal_pump(KILONS_MAX_CANON);
                count=(int)(tty_input.length-tty_input.pos);
            } else return -K_ENOTTY;
            if(!user_range(c,sizeof count,1))return -EFAULT;
            store_user(c,&count,sizeof count);return 0;
        }
        if(b==KILONS_TIOCNOTTY) {
            unsigned side=0;
            struct pty_pair *pty=pty_for(backend,&side);
            if(pty && !side)return -K_ENOTTY;
            uint32_t pid=process_thread_group(task_pid);
            int sid=process_group_id(pid,0,true);
            if(pty && pty->used) {
                if(!pty->session || pty->session!=(uint32_t)sid)return -K_ENOTTY;
                if(sid==(int)pid) {
                    if(pty->foreground)(void)ring3_terminal_signal(pty->foreground,SIGHUP);
                    pty->session=pty->foreground=0;
                }
                return 0;
            }
            if(!terminal_backend(backend) || !terminal_session || terminal_session!=(uint32_t)sid)
                return -K_ENOTTY;
            if(sid==(int)pid) {
                if(terminal_foreground)(void)ring3_terminal_signal(terminal_foreground,SIGHUP);
                terminal_session=terminal_foreground=0;
            }
            return 0;
        }
        if(pty_for(backend,NULL))return pty_control(backend,b,c);
        if(b==KILONS_BLKINSTALLCLAIM || b==KILONS_BLKINSTALLRECOVER || b==KILONS_BLKINSTALLOVERWRITE)
            return vfs_install_claim(backend,b==KILONS_BLKINSTALLRECOVER?1:b==KILONS_BLKINSTALLOVERWRITE?2:0);
        if(b==KILONS_BLKGETSIZE64 || b==KILONS_BLKGETIDENTITY) {
            struct block_identity id;
            int rc=vfs_block_identity(backend,&id);
            if(rc<0)return rc;
            if(b==KILONS_BLKGETSIZE64) {
                uint64_t bytes=id.sectors*512;
                if(id.sectors>UINT64_MAX/512)return -EINVAL;
                if(!user_range(c,sizeof bytes,1))return -EFAULT;
                store_user(c,&bytes,sizeof bytes);
            } else {
                if(!user_range(c,sizeof id,1))return -EFAULT;
                store_user(c,&id,sizeof id);
            }
            return 0;
        }
        if(vfs_device_kind(backend)==6) {
            /* The syscall is serialized on the bootstrap CPU. Keep the large
             * transfer buffer off the kernel stack and never DMA user memory. */
            static union {struct kgpu_caps caps;struct kgpu_texture texture;
                struct kgpu_destroy destroy;struct kgpu_submit submit;
                struct kgpu_transfer transfer;struct kgpu_chunk chunk;} data;
            size_t size=kgpu_ioctl_size(b);
            if(!size)return -K_ENOTTY;
            int output=(b==KGPU_GET_CAPS || b==KGPU_READ);
            int input=(b!=KGPU_GET_CAPS);
            if((input && !user_range(c,size,0)) || (output && !user_range(c,size,1)))return -EFAULT;
            unsigned char *dst=(unsigned char *)&data;
            if(input)for(size_t i=0;i<size;i++)dst[i]=((const unsigned char *)(uintptr_t)c)[i];
            else for(size_t i=0;i<size;i++)dst[i]=0;
            int rc=vfs_gpu_control(backend,b,&data);
            if(!rc && output)store_user(c,&data,size);
            return rc;
        }
        if(vfs_device_kind(backend)==4 || vfs_device_kind(backend)==5) {
            int kind=kilons_sound_ioctl_kind(b);
            if(!kind)return -K_ENOTTY;
            if(kind==1)return vfs_audio_control(backend,b,NULL);
            size_t size=(b==SNDCTL_DSP_GETOSPACE || b==SNDCTL_DSP_GETISPACE)?sizeof(audio_buf_info):sizeof(int);
            union {audio_buf_info space;int value;} data={0};
            if(!user_range(c,size,1) || (kind==4 && !user_range(c,size,0)))return -EFAULT;
            if(kind==4) {
                const unsigned char *src=(const unsigned char *)(uintptr_t)c;
                for(size_t j=0;j<size;j++)((unsigned char *)&data)[j]=src[j];
            }
            int rc=vfs_audio_control(backend,b,&data);
            if(!rc)store_user(c,&data,size);
            return rc;
        }
        if(b==FBIOGET_VSCREENINFO || b==FBIOGET_FSCREENINFO) {
            union {struct fb_var_screeninfo var;struct fb_fix_screeninfo fix;} data;
            size_t size=b==FBIOGET_VSCREENINFO?sizeof data.var:sizeof data.fix;
            if(!user_range(c,size,1))return -EFAULT;
            int rc=vfs_framebuffer_info(backend,b,&data);
            if(rc<0)return rc;
            store_user(c,&data,size);return 0;
        }
        return terminal_control(backend,b,c);
    }
    if(nr==137 || nr==138) { /* statvfs(path) / fstatvfs(fd) */
        struct kilons_statvfs info;
        if(!user_range(b,sizeof info,1))return -EFAULT;
        int rc;
        if(nr==137) {
            char path[256];struct vfs_base base={0};
            rc=user_path_at(AT_FDCWD,a,path,&base);
            if(rc)return rc;
            rc=vfs_statvfs_from(base,path,&info);
        } else {
            if(!valid_fd(a))return -EBADF;
            int fd=task_fds[a].backend;
            if(fd<0)return -EINVAL;
            rc=vfs_fstatvfs(fd,&info);
        }
        if(rc<0)return -vfs_errno();
        store_user(b,&info,sizeof info);return 0;
    }
    if(nr==63) { /* uname */
        static const struct utsname identity={"kilons","kilons",KILONS_VERSION_STRING,
                                               KILONS_VERSION_STRING,"amd64"};
        if(!user_range(a,sizeof identity,1))return -EFAULT;
        store_user(a,&identity,sizeof identity);
        return 0;
    }
    if(nr==KILONS_SYS_CPU_TIMES) {
        struct kilons_cpu_times usage;
        if(!user_range(a,sizeof usage,1) ||
           (b && !user_range(b,sizeof(uint64_t),1)))return -EFAULT;
        if(!process_cpu_times(task_pid,&usage.user,&usage.system,
                              &usage.children_user,&usage.children_system))return -EINVAL;
        store_user(a,&usage,sizeof usage);
        /* Return elapsed ticks separately through an optional user pointer. */
        if(b) {
            uint64_t elapsed=interrupt_ticks();
            store_user(b,&elapsed,sizeof elapsed);
        }
        return 0;
    }
    if(nr==KILONS_SYS_GETRLIMIT || nr==KILONS_SYS_SETRLIMIT) {
        if(a!=KILONS_RLIMIT_NOFILE && a!=KILONS_RLIMIT_FSIZE)return -EINVAL;
        struct kilons_rlimit limit=a==KILONS_RLIMIT_NOFILE?
            (struct kilons_rlimit){active_io->fd_soft,active_io->fd_hard}:
            (struct kilons_rlimit){active_io->file_soft,active_io->file_hard};
        if(nr==KILONS_SYS_GETRLIMIT) {
            if(!user_range(b,sizeof limit,1))return -EFAULT;
            store_user(b,&limit,sizeof limit);return 0;
        }
        if(!user_range(b,sizeof limit,0))return -EFAULT;
        unsigned char *out=(unsigned char *)&limit;
        const unsigned char *in=(const unsigned char *)(uintptr_t)b;
        for(size_t i=0;i<sizeof limit;i++)out[i]=in[i];
        if(limit.cur>limit.max || (a==KILONS_RLIMIT_NOFILE && limit.max>FD_MAX))
            return -EINVAL;
        uint64_t hard=a==KILONS_RLIMIT_NOFILE?active_io->fd_hard:active_io->file_hard;
        if(limit.max>hard && active_io->uid!=0)return -K_EPERM;
        if(a==KILONS_RLIMIT_NOFILE) {
            active_io->fd_soft=(unsigned)limit.cur;
            active_io->fd_hard=(unsigned)limit.max;
        } else {
            active_io->file_soft=limit.cur;
            active_io->file_hard=limit.max;
        }
        return 0;
    }
    if(nr==512) { /* Resolve a pathname for realpath(). */
        char path[256],resolved[256];
        struct vfs_base base={0};
        int rc=user_path_at(AT_FDCWD,a,path,&base);
        if(rc)return rc;
        if(vfs_resolve_from(base,path,resolved)<0)return -vfs_errno();
        size_t length=1;
        while(resolved[length-1])length++;
        if(c<length)return -K_ERANGE;
        if(!user_range(b,length,1))return -EFAULT;
        store_user(b,resolved,length);
        return 0;
    }
    if(nr==115) { /* No supplementary groups are currently assigned. */
        return (int64_t)a<0?-EINVAL:0;
    }
    if(nr==228 || nr==229) { /* clock_gettime / clock_getres */
        if(a>1)return -EINVAL;
        if(nr==229 && !b)return 0;
        if(!user_range(b,16,1))return -EFAULT;
        uint64_t ticks=interrupt_ticks(); /* nominal PIT 100 Hz */
        int64_t stamp[2];
        stamp[0]=(int64_t)(ticks/100);
        stamp[1]=(int64_t)((ticks%100)*10000000ULL);
        if(a==0)wall_clock_read(&stamp[0],&stamp[1]);
        if(nr==229){stamp[0]=0;stamp[1]=10000000L;}
        store_user(b,stamp,sizeof stamp);
        return 0;
    }
    if(nr==162) { /* POSIX sync has no error return. */
        (void)vfs_sync_all();return 0;
    }
    if(nr==74) { /* fsync(fd) */
        if(!valid_fd(a))return -EBADF;
        if(task_fds[a].backend<0 || fifo_for(task_fds[a].backend))return -EINVAL; /* fsync has no meaning on TTY/pipe */
        int rc=vfs_fsync(task_fds[a].backend);
        return rc<0?-(long)vfs_errno():0;
    }
    if(nr==22 || nr==293) {
        unsigned flags=nr==22?0:(unsigned)b;
        if(flags&~(O_NONBLOCK|O_CLOEXEC|O_CLOFORK))return -EINVAL;
        if(!user_range(a,2*sizeof(int),1))return -EFAULT;
        int first=find_free_fd(0),second,which=-1;
        if(first<0)return first;
        second=find_free_fd((unsigned)first+1U);
        if(second<0)return second;
        for(int i=0;i<PIPE_SLOTS;i++)if(!pipes[i].used){which=i;break;}
        if(which<0)return -EMFILE;
        pipes[which]=(struct kernel_pipe){0};
        pipes[which].used=1;pipes[which].readers=1;pipes[which].writers=1;
        task_fds[first]=(struct task_fd){-100-which*2,VFS_READ,1};
        task_fds[second]=(struct task_fd){-101-which*2,VFS_WRITE,1};
        active_io->fd_flags[first]=active_io->fd_flags[second]=descriptor_flags(flags);
        pipes[which].status[0]=pipes[which].status[1]=flags&O_NONBLOCK;
        int descriptors[]={first,second};
        store_user(a,descriptors,sizeof descriptors);
        return 0;
    }
    if(nr==2)return posix_openat(-100,a,b,c);
    if(nr==4)return posix_fstatat(-100,a,b,0,c);
    if(nr==5){
        size_t bytes=stat_size(c);
        if(!bytes)return -EINVAL;
        if(!user_range(b,bytes,1))return -EFAULT;
        struct vfs_info info={0};
        unsigned type=0;
        if(!valid_fd(a))return -EBADF;
        int backend=task_fds[a].backend;
        if(event_for(backend)) {
            type=0020000U;info.dev=9;info.ino=(unsigned)(EVENTFD_BASE-backend)+1;info.links=1;
        } else if(pty_for(backend,NULL)) {
            unsigned side;struct pty_pair *p=pty_for(backend,&side);
            type=0020000U;info.mode=0620;info.dev=8;
            info.ino=100U+(unsigned)(p-ptys)*2U+side;info.links=1;
        } else if(backend>=0){
            if(vfs_fstat(backend,&info)<0)return -vfs_errno();
        } else if(endpoint(backend)) {
            type=0140000U;info.ino=SOCKET_BASE-backend+1;info.dev=7;info.links=1;
        } else {
            int pipe=pipe_id(backend);
            type=pipe>=0?0010000U:0020000U;
            info.dev=pipe>=0?5:6;
            info.ino=pipe>=0?(unsigned)pipe+1:1;
        }
        return copy_stat(b,&info,type,bytes);
    }
    if(nr==88)return posix_symlinkat(a,-100,b);
    if(nr==266)return posix_symlinkat(a,(int)b,c);
    if(nr==89)return posix_readlinkat(-100,a,b,c);
    if(nr==KILONS_SYS_MKFIFOAT) {
        struct vfs_base base={0};
        char full[256];
        int rc=user_path_at((int)a,b,full,&base);
        if(rc)return rc;
        return vfs_mkfifo_from(base,full,(unsigned)c&~active_io->mask)<0?-vfs_errno():0;
    }
    if(nr==83)return posix_mkdirat(-100,a,(unsigned)b);
    if(nr==258)return posix_mkdirat((int)a,b,(unsigned)c);
    if(nr==84 || nr==87)return posix_unlinkat(-100,a,nr==84?AT_REMOVEDIR:0);
    if(nr==263)return posix_unlinkat((int)a,b,(int)c);
    if(nr==82)return posix_renameat(-100,a,-100,b);
    if(nr==21)return posix_faccessat(-100,a,(int)b,0);
    if(nr==95) {
        unsigned previous=active_io->mask;
        active_io->mask=(unsigned)a&0777;
        return previous;
    }
    if(nr==76) { /* truncate(path,length) */
        char path[256];
        struct vfs_base base={0};
        int rc=user_path_at(AT_FDCWD,a,path,&base);
        if(rc)return rc;
        if(b>INT64_MAX)return -EINVAL;
        if(b>active_io->file_soft)return -27;
        struct vfs_info info;
        if(vfs_stat_from(base,path,&info,0)<0)return -vfs_errno();
        if(vfs_truncate_from(base,path,(size_t)b)<0)return -vfs_errno();
        ring3_shared_file_truncate(info.dev,info.ino,b);
        return 0;
    }
    if(nr==77) { /* ftruncate(fd,length) */
        if(!valid_fd(a) || task_fds[a].backend<0 ||
           !(task_fds[a].mode&VFS_WRITE)) return -EBADF;
        if(b>INT64_MAX) return -EINVAL;
        if(b>active_io->file_soft)return -27;
        struct vfs_info info;
        if(vfs_fstat(task_fds[a].backend,&info)<0)return -vfs_errno();
        if(vfs_ftruncate(task_fds[a].backend,(size_t)b)<0)return -vfs_errno();
        ring3_shared_file_truncate(info.dev,info.ino,b);
        return 0;
    }
    if(nr==3) { /* close */
        if(a>=FD_MAX) return -EBADF;
        return fd_release((unsigned)a);
    }
    if(nr==32 || nr==33 || nr==292) {
        if(nr==292 && (a==b || (c&~(uint64_t)(O_CLOEXEC|O_CLOFORK))))return -EINVAL; /* dup / dup2: shared open file description */
        if(!valid_fd(a)) return -EBADF;
        int target=-1;
        if(nr==32) {
            target=find_free_fd(0);
            if(target<0)return target;
        } else {
            if(b>=FD_MAX)return -EBADF;
            target=(int)b;
            if((unsigned)target==a)return target;
            if(b>=active_io->fd_soft)return -EBADF;
            if(!reserve_fds(active_io,(unsigned)b+1U))return -12;
        }
        /* Retain source before closing dup2 target; failed ref acquisition
         * must never destroy a perfectly valid target descriptor. */
        if(task_fds[a].backend>=0 && vfs_retain(task_fds[a].backend)<0)return -EBADF;
        if(event_for(task_fds[a].backend))event_ref(task_fds[a].backend);
        else if(pty_for(task_fds[a].backend,NULL))pty_ref(task_fds[a].backend);
        else if(pipe_id(task_fds[a].backend)>=0)pipe_retain(task_fds[a].backend);
        else if(endpoint(task_fds[a].backend))endpoint(task_fds[a].backend)->refs++;
        if(nr!=32 && task_fds[target].used)(void)fd_release((unsigned)target);
        task_fds[target]=task_fds[a];
        active_io->fd_flags[target]=nr==292?descriptor_flags(c):0;
        return target;
    }
    if(nr==72) { /* fcntl(fd, cmd, arg): stable small core */
        if(!valid_fd(a))return -EBADF;
        /* POSIX socket ownership commands require a socket descriptor. */
        if(b==F_SETOWN || b==F_GETOWN)return -22;
        bool query=b==F_GETLK || b==F_OFD_GETLK;
        if(query || b==F_SETLK || b==F_SETLKW || b==F_OFD_SETLK || b==F_OFD_SETLKW) {
            struct flock lock;
            if(!user_range(c,sizeof lock,0) ||
               (query && !user_range(c,sizeof lock,1)))return -EFAULT;
            const unsigned char *bytes=(const unsigned char *)(uintptr_t)c;
            for(unsigned i=0;i<sizeof lock;i++)((unsigned char *)&lock)[i]=bytes[i];
            if(!query) {
                unsigned mode=task_fds[a].mode;
                if(lock.l_type==F_RDLCK && !(mode&VFS_READ))return -EBADF;
                if(lock.l_type==F_WRLCK && !(mode&VFS_WRITE))return -EBADF;
            }
            int rc=record_request(task_pid,task_fds[a].backend,(int)b,&lock);
            if(!rc && query)store_user(c,&lock,sizeof lock);
            return rc;
        }
        if(b==F_GETFD)return active_io->fd_flags[a]; /* F_GETFD */
        if(b==2){ /* F_SETFD */
            if(c&~(uint64_t)(FD_CLOEXEC|FD_CLOFORK))return -EINVAL;
            active_io->fd_flags[a]=(unsigned)c;return 0;
        }
        if(b==3){ /* F_GETFL */
            int mode=task_fds[a].mode;
            int acc=(mode&(O_SEARCH|O_EXEC))?mode:(mode&VFS_READ)?((mode&VFS_WRITE)?2:0):1;
            if(task_fds[a].backend>=0)acc|=vfs_get_sync(task_fds[a].backend);
            if(task_fds[a].backend>=0 && vfs_get_append(task_fds[a].backend)>0)acc|=02000;
            if(task_fds[a].backend>=0 && vfs_get_nonblock(task_fds[a].backend)>0)acc|=O_NONBLOCK;
            int id=pipe_id(task_fds[a].backend);
            unsigned side;
            struct pty_pair *pty=pty_for(task_fds[a].backend,&side);
            struct event_counter *event=event_for(task_fds[a].backend);
            if(event)acc|=event->flags&O_NONBLOCK;
            else if(pty)acc|=pty->flags[side];
            else if(id>=0 && task_fds[a].backend<0)acc|=pipes[id].status[pipe_accepts(task_fds[a].backend,true)];
            else if(endpoint(task_fds[a].backend))acc|=endpoint(task_fds[a].backend)->flags;
            else if(task_fds[a].backend<0)acc|=terminal_flags[-1-task_fds[a].backend];
            return acc;
        }
        if(b==F_SETFL) {
            const unsigned known=O_ACCMODE|O_APPEND|O_NONBLOCK|O_SYNC|O_NOCTTY|O_CREAT|
                                 O_EXCL|O_TRUNC|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC|O_CLOFORK;
            if(c&~(uint64_t)known)return -EINVAL;
            unsigned side;
            struct pty_pair *pty=pty_for(task_fds[a].backend,&side);
            struct event_counter *event=event_for(task_fds[a].backend);
            if(event){event->flags=(event->flags&EVENTFD_SEMAPHORE)|(c&O_NONBLOCK);return 0;}
            if(pty){pty->flags[side]=c&O_NONBLOCK;return 0;}
            int id=pipe_id(task_fds[a].backend);
            if(id>=0 && task_fds[a].backend<0){
                pipes[id].status[pipe_accepts(task_fds[a].backend,true)]=c&(O_NONBLOCK|O_APPEND);
                return 0;
            }
            if(endpoint(task_fds[a].backend)) {
                endpoint(task_fds[a].backend)->flags=c&(O_NONBLOCK|O_APPEND);
                return 0;
            }
            if(task_fds[a].backend<0) {
                terminal_flags[-1-task_fds[a].backend]=c&(O_NONBLOCK|O_APPEND);
                return 0;
            }
            (void)vfs_set_nonblock(task_fds[a].backend,!!(c&O_NONBLOCK));
            if(vfs_set_append(task_fds[a].backend,!!(c&O_APPEND))<0)return -EBADF;
            vfs_set_sync(task_fds[a].backend,(unsigned)c&O_SYNC);
            return 0;
        }
        if(b==F_DUPFD || b==F_DUPFD_CLOEXEC || b==F_DUPFD_CLOFORK) { /* F_DUPFD / F_DUPFD_CLOEXEC */
            if(c>=active_io->fd_soft)return -EINVAL;
            int to=find_free_fd((unsigned)c);
            if(to<0)return to;
            int backend=task_fds[a].backend;
            if(backend>=0 && vfs_retain(backend)<0)return -EBADF;
            if(event_for(backend))event_ref(backend);
            else if(pty_for(backend,NULL))pty_ref(backend);
            else if(pipe_id(backend)>=0)pipe_retain(backend);
            else if(endpoint(backend))endpoint(backend)->refs++;
            task_fds[to]=task_fds[a];
            active_io->fd_flags[to]=b==F_DUPFD_CLOEXEC?FD_CLOEXEC:b==F_DUPFD_CLOFORK?FD_CLOFORK:0;return to;
        }
        return -EINVAL;
    }
    if(nr==8) { /* POSIX SEEK_SET / SEEK_CUR / SEEK_END */
        if(!valid_fd(a)) return -EBADF;
        /* dup2() can attach a seekable file to stdin/stdout/stderr.
         * Terminals and pipes remain non-seekable regardless of fd number. */
        if(task_fds[a].backend<0) return -ESPIPE;
        return (long)vfs_lseek(task_fds[a].backend,(int64_t)b,(unsigned)c);
    }
    if(nr==90)return posix_fchmodat(-100,a,(unsigned)b,0);
    if(nr==91) {
        if(!valid_fd(a))return -EBADF;
        if(task_fds[a].backend<0)return -EINVAL;
        return vfs_fchmod(task_fds[a].backend,(unsigned)b)<0?-vfs_errno():0;
    }
    if(nr==80 || nr==81) {
        int fd,new_reference=0;
        if(nr==80) {
            char full[256];
            struct vfs_base base={0};
            int rc=user_path_at(AT_FDCWD,a,full,&base);
            if(rc)return rc;
            fd=vfs_open_mode_from(base,full,VFS_READ|VFS_DIRECTORY|VFS_EXEC,0,0);
            if(fd<0)return -vfs_errno();
            if(vfs_cwd_mark(fd)<0) {
                int err=vfs_errno();(void)vfs_close(fd);return -(long)err;
            }
            new_reference=1;
        } else {
            if(!valid_fd(a))return -EBADF;
            fd=task_fds[a].backend;
            if(fd<0)return -K_ENOTDIR;
            struct vfs_info info;
            if(vfs_fstat(fd,&info)<0)return -vfs_errno();
            if(!info.is_dir)return -K_ENOTDIR;
            if(task_fds[a].mode!=O_SEARCH && vfs_faccess(fd,1)<0)return -vfs_errno();
            if(vfs_cwd_retain(fd)<0)return -vfs_errno();
            new_reference=1;
        }
        if(active_io->cwd_fd>=0 && vfs_cwd_release(active_io->cwd_fd)<0) {
            int err=vfs_errno();
            if(new_reference)(void)vfs_cwd_release(fd);
            return -(long)err;
        }
        active_io->cwd_fd=fd;
        return 0;
    }
    if(nr==79) {
        if(!b)return -EINVAL;
        const char *cwd=cwd_path();
        if(!cwd)return -ENOENT;
        unsigned n=0;while(cwd[n])n++;n++;
        if(b<n)return -34; /* ERANGE */
        if(!user_range(a,n,1))return -EFAULT;
        for(unsigned i=0;i<n;i++)((char *)(uintptr_t)a)[i]=cwd[i];
        return (long)a;
    }
    if(nr==140 || nr==141)
        return process_priority(task_pid,(int)a,(uint32_t)b,nr==141,(int)c,
                                active_io->ruid,active_io->uid);
    if(nr==102)return active_io->ruid;
    if(nr==104)return active_io->rgid;
    if(nr==107)return active_io->uid;
    if(nr==108)return active_io->gid;
    if(nr==105 || nr==106 || nr==117 || nr==119)
        return set_identity(nr==106 || nr==119,nr==117 || nr==119,(unsigned)a);
    if(nr==39) return (long)process_thread_group(task_pid);
    if(nr==110) return (long)process_parent_of(process_thread_group(task_pid));
    if(nr==61) { /* waitpid(pid,status,0|WNOHANG), including pid=-1 */
        if(c>1)return -EINVAL;
        if(b && !user_range(b,sizeof(int),1))return -EFAULT;
        int status=0;
        int rc=ring3_wait_status(task_pid,(int)a,&status);
        if(rc==-EAGAIN && c==1)return 0;
        if(rc>0 && b)store_user(b,&status,sizeof status);
        return rc;
    }
    if(nr==60) return -ENOSYS; /* exit is handled in ring3 interrupt stub */
    return -ENOSYS;
}
