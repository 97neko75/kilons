#include <stdint.h>
#include <kilons/keyboard.h>
#include "../../../include/local_socket.h"
#include <stdbool.h>
#include <stddef.h>
#include <kilons/heap.h>
#include <kilons/memory.h>
#include <kilons/vm.h>
#include <kilons/tss.h>
#include <kilons/console.h>
#include <kilons/posix.h>
#include <kilons/record_lock.h>
#include <kilons/process.h>
#include <kilons/user_signal.h>
#include <kilons/interrupt.h>
#include <kilons/vfs.h>
#include <kilons/ring3.h>
#include <kilons/power.h>
#include <kilons/boot_module.h>
_Static_assert(offsetof(struct user_context,r15)==0, "ring3 frame r15 offset");
_Static_assert(offsetof(struct user_context,rax)==112, "ring3 frame rax offset");
_Static_assert(offsetof(struct user_context,rip)==120, "ring3 frame RIP offset");
_Static_assert(offsetof(struct user_context,ss)==152, "ring3 frame SS offset");
_Static_assert(sizeof(struct user_context)==160, "ring3 saved-frame size");
#define PAGE 4096ULL
#define ANON_BASE (VM_USER_BASE+VM_ANON_FIRST*PAGE)
#define MAP_PAGE_SHARED 1U
#define MAP_PAGE_WRITABLE 2U
#define MAPPED_FILE_CACHE_SLOTS 8192U
struct mapped_file_page { int backend;uint64_t offset;unsigned length,flags;bool can_write; };
struct mapped_file_cache_page { uint64_t pa,device,inode,offset;unsigned id;bool used; };
static unsigned char mapping_io_page[PAGE];
static struct mapped_file_cache_page mapped_file_cache[MAPPED_FILE_CACHE_SLOTS];
static bool init_completed;
static uint32_t next_pid=1,init_pid;
struct ehdr { unsigned char ident[16];uint16_t type,machine;uint32_t version;uint64_t entry,phoff,shoff;uint32_t flags;uint16_t ehsize,phentsize,phnum,shentsize,shnum,shstrndx; } __attribute__((packed));
struct phdr {uint32_t type,flags;uint64_t offset,vaddr,paddr,filesz,memsz,align;} __attribute__((packed));
struct fpu_signal_frame {
    struct fpu_state state;
    struct fpu_signal_frame *previous;
};
static struct fpu_state initial_fpu;
struct user_task {
    uint32_t pid;
    bool used,started;
    int reason,exit_status; /* 1=yield, 2=exit/fault, 3=wait */
    int wait_child,wait_status;
    uint32_t wait_group;
    uint64_t wait_user_status;
    bool wait_write_pending,wait_peek,wait_info;
    uint32_t wait_uid;
    unsigned wait_events;
    uint64_t pipe_written,io_total;
    bool io_writing;
    int opening_fd;
    uint64_t sleep_start,sleep_sec,sleep_nsec,sleep_remaining;
    uint64_t timer_start,timer_ticks,timer_interval,wait_set;
    struct pollfd *poll_fds;
    unsigned poll_capacity;
    unsigned poll_count;
    bool poll_timed,poll_selecting,timer_first;
    struct user_signals signals;
    struct vm_space space;
    struct mapped_file_page mapped_files[VM_ANON_PAGES];
    struct user_context regs;
    struct fpu_state fpu;
    struct fpu_signal_frame *fpu_signals;
    uint8_t supervisor_stack[32768] __attribute__((aligned(16)));
};
static struct user_task **tasks;
static unsigned task_count,task_capacity;
static struct user_task *current_task;
static int mapped_sync_page(struct user_task *,unsigned);
static int mapped_sync_range(struct user_task *,unsigned,unsigned);
static void mapped_release_range(struct user_task *,unsigned,unsigned);
static void mapped_cache_prune(void);
static void zero_bytes(void *memory,size_t length) {
    unsigned char *p=memory;
    while(length--)*p++=0;
}
static bool grow_task_table(void) {
    unsigned next=task_capacity?task_capacity*2U:8U;
    size_t bytes;
    if(next<task_capacity || __builtin_mul_overflow((size_t)next,sizeof(*tasks),&bytes))return false;
    struct user_task **grown=kmalloc(bytes);
    if(!grown)return false;
    for(unsigned i=0;i<task_capacity;i++)grown[i]=tasks[i];
    for(unsigned i=task_capacity;i<next;i++)grown[i]=NULL;
    struct user_task **previous=tasks;
    tasks=grown;
    task_capacity=next;
    if(previous)(void)kfree(previous);
    return true;
}
static void mapped_release_all(struct user_task *t) {
    mapped_release_range(t,0,VM_ANON_PAGES);
}
static int mapped_clone(struct user_task *dst,const struct user_task *src) {
    for(unsigned i=0;i<VM_ANON_PAGES;i++) {
        struct mapped_file_page page=src->mapped_files[i];
        if(!page.backend)continue;
        if(vfs_retain(page.backend)<0) {
            mapped_release_range(dst,0,i);
            dst->mapped_files[i]=(struct mapped_file_page){0};
            return -24;
        }
        dst->mapped_files[i]=page;
    }
    return 0;
}
static void print_hex64(uint64_t n) {
    static const char digits[]="0123456789abcdef";
    console_write("0x");
    for(int shift=60;shift>=0;shift-=4)console_putc(digits[(n>>shift)&15]);
}
static void print_uint(uint64_t n) {
    char buffer[21];unsigned i=20;buffer[i]=0;
    do {buffer[--i]=(char)('0'+n%10);n/=10;} while(n);
    console_write(buffer+i);
}
/* All ELF pages are allocated before a process becomes runnable. A separate
 * PML4/CR3 and physical frame set exist for every loaded image. */
/* Serialized exec staging. Segment contents are read directly into their
 * allocated frames, so large static programs need no whole-file buffer. */
static bool load_elf(struct vm_space *space,int fd,size_t len,uint64_t *entry) {
    static struct ehdr header;
    static struct phdr ph[16];
    static uint8_t used[VM_IMAGE_PAGES],writable[VM_IMAGE_PAGES],executable_page[VM_IMAGE_PAGES];
    if(len<sizeof header || vfs_exec_read_at(fd,0,&header,sizeof header)!=(int)sizeof header)return false;
    const struct ehdr *h=&header;
    if(h->ident[0]!=127 || h->ident[1]!='E' || h->ident[2]!='L' || h->ident[3]!='F' ||
       h->ident[4]!=2 || h->ident[5]!=1 || h->ident[6]!=1 || h->type!=2 ||
       h->machine!=62 || h->version!=1 || h->ehsize!=sizeof *h ||
       h->phentsize!=sizeof(struct phdr) || !h->phnum || h->phnum>16 ||
       h->phoff>len || (uint64_t)h->phnum*sizeof(struct phdr)>len-h->phoff)return false;
    size_t phbytes=h->phnum*sizeof(struct phdr);
    if(vfs_exec_read_at(fd,h->phoff,ph,phbytes)!=(int)phbytes)return false;
    for(unsigned i=0;i<VM_IMAGE_PAGES;i++)used[i]=writable[i]=executable_page[i]=0;
    bool loaded=false,executable=false;
    for(unsigned i=0;i<h->phnum;i++) {
        const struct phdr *seg=&ph[i];
        if(seg->type!=1 || (!seg->memsz && !seg->filesz))continue;
        loaded=true;
        if(!seg->memsz || seg->filesz>seg->memsz || seg->offset>len ||
           seg->filesz>len-seg->offset || seg->vaddr<VM_USER_BASE ||
           seg->memsz>VM_IMAGE_PAGES*PAGE || seg->vaddr-VM_USER_BASE>VM_IMAGE_PAGES*PAGE-seg->memsz ||
           (seg->flags&~7U) || ((seg->flags&2U)&&(seg->flags&1U)))return false;
        for(unsigned k=0;k<i;k++) {
            const struct phdr *other=&ph[k];
            if(other->type==1 && other->memsz && other->vaddr<seg->vaddr+seg->memsz &&
               seg->vaddr<other->vaddr+other->memsz)return false;
        }
        unsigned first=(unsigned)((seg->vaddr-VM_USER_BASE)/PAGE);
        unsigned last=(unsigned)((seg->vaddr-VM_USER_BASE+seg->memsz-1)/PAGE);
        for(unsigned j=first;j<=last;j++) {
            if(used[j] && (writable[j]!=!!(seg->flags&2) || executable_page[j]!=!!(seg->flags&1)))return false;
            used[j]=1;writable[j]=!!(seg->flags&2);executable_page[j]=!!(seg->flags&1);
        }
        if((seg->flags&1U) && h->entry>=seg->vaddr && h->entry-seg->vaddr<seg->memsz)executable=true;
    }
    if(!loaded || !executable)return false;
    for(unsigned j=0;j<VM_IMAGE_PAGES;j++)if(used[j]) {
        uint64_t pa=page_alloc();if(!pa)return false;
        uint8_t *dst=memory_phys_ptr(pa);
        if(!dst){(void)page_free(pa);return false;}
        for(unsigned k=0;k<PAGE;k++)dst[k]=0;
        if(!vm_space_map(space,j,pa,writable[j],executable_page[j])){(void)page_free(pa);return false;}
    }
    for(unsigned i=0;i<h->phnum;i++) {
        const struct phdr *seg=&ph[i];if(seg->type!=1)continue;
        uint64_t done=0;
        while(done<seg->filesz) {
            uint64_t off=seg->vaddr+done-VM_USER_BASE;
            unsigned page=(unsigned)(off/PAGE),within=(unsigned)(off%PAGE);
            size_t count=PAGE-within;if(count>seg->filesz-done)count=(size_t)(seg->filesz-done);
            uint8_t *dst=memory_phys_ptr(space->owned[page]);
            if(!dst || vfs_exec_read_at(fd,seg->offset+done,dst+within,count)!=(int)count)return false;
            done+=count;
        }
    }
    *entry=h->entry;return true;
}
static bool load_stack(struct vm_space *space) {
    for(unsigned i=VM_STACK_FIRST;i<VM_STACK_FIRST+VM_STACK_PAGES;i++) {
        uint64_t pa=page_alloc();if(!pa)return false;
        uint8_t *dst=(uint8_t *)memory_phys_ptr(pa);
        if(!dst) { (void)page_free(pa);return false; }
        for(unsigned j=0;j<PAGE;j++)dst[j]=0;
        if(!vm_space_map(space,i,pa,true,false)) { (void)page_free(pa);return false; }
    }
    return true;
}
/* Read ELF headers and segments through the executable descriptor. */
static int load_program(struct vm_space *space,const char *path,int backend,uint64_t *entry,struct vfs_info *executable) {
    if(path) {
        backend=vfs_open(path,VFS_READ|VFS_EXEC,0);
        if(backend<0)return -vfs_errno();
    }
    struct vfs_info info;
    int rc=vfs_fstat(backend,&info);
    if(rc<0){if(path)(void)vfs_close(backend);return -vfs_errno();}
    bool loaded=load_elf(space,backend,info.size,entry);
    if(path)(void)vfs_close(backend);
    if(!loaded)return -8;
    if(executable)*executable=info;
    if(!load_stack(space))return -12; /* ENOMEM, caller rolls back */
    return 0;
}
static struct user_task *free_task(void) {
    for(unsigned i=0;i<task_count;i++)if(!tasks[i] || !tasks[i]->used) {
        if(!tasks[i])tasks[i]=kmalloc(sizeof(*tasks[i]));
        if(!tasks[i])return NULL;
        zero_bytes(tasks[i],sizeof(*tasks[i]));
        return tasks[i];
    }
    if(task_count==task_capacity && !grow_task_table())return NULL;
    struct user_task *task=kmalloc(sizeof(*task));
    if(!task)return NULL;
    zero_bytes(task,sizeof(*task));
    tasks[task_count++]=task;
    return task;
}
/* Release all process-private state and return the task storage to the heap. */
static void discard_fpu_signals(struct user_task *t) {
    while(t->fpu_signals) {
        struct fpu_signal_frame *f=t->fpu_signals;
        t->fpu_signals=f->previous;(void)kfree(f);
    }
}
/* A fork from inside a signal handler inherits the saved FP context too. */
static bool clone_fpu_signals(struct user_task *dst,const struct user_task *src) {
    struct fpu_signal_frame **tail=&dst->fpu_signals;
    for(const struct fpu_signal_frame *p=src->fpu_signals;p;p=p->previous) {
        struct fpu_signal_frame *f=kmalloc(sizeof *f);
        if(!f){discard_fpu_signals(dst);return false;}
        *f=*p;f->previous=NULL;*tail=f;tail=&f->previous;
    }
    return true;
}
static void forget_task(struct user_task *t) {
    if(!t)return;
    discard_fpu_signals(t);
    mapped_release_all(t);
    if(t->poll_fds)(void)kfree(t->poll_fds);
    mapped_cache_prune();
    if(current_task==t)current_task=NULL;
    for(unsigned i=0;i<task_count;i++)if(tasks[i]==t) {
        tasks[i]=NULL;
        break;
    }
    (void)kfree(t);
    while(task_count && !tasks[task_count-1])task_count--;
}
/* PIDs are positive int values in the current syscall ABI. Recycle only IDs
 * whose exit state has been reaped, and wrap without a lifetime PID ceiling. */
static uint32_t allocate_pid(void) {
    uint64_t occupied=(uint64_t)process_live_count()+process_zombie_count();
    if(occupied>=0x7ffffffeULL)return 0;
    for(uint64_t n=0;n<=occupied;n++) {
        uint32_t candidate=next_pid;
        next_pid++;
        if(next_pid==0 || next_pid>=0x7fffffffU)next_pid=1;
        if(candidate && process_state_of(candidate)==PROCESS_FREE)return candidate;
    }
    return 0;
}
#include <kilons/exec_args.h>
#define STACK_TOP (VM_USER_BASE+(VM_STACK_FIRST+VM_STACK_PAGES)*PAGE)
static int setup_task(struct user_task *t,const char *path) {
    t->fpu=initial_fpu;
    t->regs=(struct user_context){0};
    t->space=(struct vm_space){0};
    if(!vm_space_create(&t->space))return -12;
    uint64_t entry=0;
    int result=load_program(&t->space,path,-1,&entry,NULL);
    if(result<0) {
        vm_space_destroy(&t->space);
        return result;
    }
    t->regs.rip=entry;t->regs.cs=0x2b;t->regs.flags=0x202;
    t->regs.ss=0x33;
    static const struct exec_args normal={
        .argc=1,.count=2,.used=sizeof("/sbin/init")+sizeof("PATH=/bin"),
        .text="/sbin/init\0PATH=/bin"
    };
    static const struct exec_args desktop={
        .argc=2,.count=3,.used=sizeof("/sbin/init")+sizeof("--desktop")+sizeof("PATH=/bin"),
        .text="/sbin/init\0--desktop\0PATH=/bin"
    };
    const struct exec_args *initial=boot_module_desktop_requested()?&desktop:&normal;
    if(!exec_args_stack(initial,&t->space,STACK_TOP,&t->regs.rsp)){
        vm_space_destroy(&t->space);return -12;
    }
    return 0;
}
static int start_init(void) {
    struct user_task *t=free_task();if(!t)return -11;
    uint32_t pid=allocate_pid();
    if(!pid){forget_task(t);return -11;}
    int rc=setup_task(t,"/sbin/init");
    if(rc<0) {forget_task(t);return rc;}
    if(!process_create_child(pid,0)) {
        vm_space_destroy(&t->space);forget_task(t);return -11;
    }
    t->pid=pid;t->reason=0;t->exit_status=255;t->started=false;
    t->wait_child=0;t->wait_user_status=0;t->wait_write_pending=false;
    t->used=true;
    return (int)pid;
}
/* fork duplicates saved registers and shares private writable pages
 * through copy-on-write. Child sees rax=0, parent sees the new PID. */
int ring3_fork(const struct user_context *parent_context) {
    if(!current_task || !parent_context)return -22;
    struct user_task *t=free_task();if(!t)return -11;
    uint32_t pid=allocate_pid();
    if(!pid){forget_task(t);return -11;}
    /* The caller is currently in a syscall. Its live FP registers have
     * not necessarily been saved since the most recent dispatch. */
    fpu_save(&current_task->fpu);
    t->fpu=current_task->fpu;
    if(!clone_fpu_signals(t,current_task)){forget_task(t);return -12;}
    t->space=(struct vm_space){0};
    if(!vm_space_clone(&t->space,&current_task->space)) {forget_task(t);return -12;}
    if(mapped_clone(t,current_task)<0) {vm_space_destroy(&t->space);forget_task(t);return -24;}
    if(!process_create_child(pid,current_task->pid)) {
        vm_space_destroy(&t->space);forget_task(t);return -11;
    }
    if(!posix_task_clone(current_task->pid,pid)) {
        (void)process_abort(pid);vm_space_destroy(&t->space);forget_task(t);return -24;
    }
    /* Only live handler frames need to survive a fork inside a handler. */
    struct user_signals *dst=&t->signals,*src=&current_task->signals;
    for(unsigned i=0;i<32;i++) {
        dst->actions[i]=src->actions[i];
        dst->restorers[i]=src->restorers[i];
    }
    dst->mask=src->mask;
    dst->pending=0;
    dst->suspended=false;
    dst->suspend_mask=src->suspend_mask;
    dst->depth=src->depth;
    for(unsigned i=0;i<src->depth;i++)dst->frames[i]=src->frames[i];
    t->pid=pid;t->regs=*parent_context;t->regs.rax=0;
    t->reason=0;t->exit_status=255;t->started=true;
    t->wait_child=0;t->wait_user_status=0;t->wait_write_pending=false;
    t->used=true;
    return (int)pid;
}
/* A vfork parent resumes after image replacement or child termination.
 * It still owns the right to reap the child through waitpid. */
enum { WAIT_IO = 4, WAIT_VFORK, WAIT_RECORD_LOCK, WAIT_SIGNAL, WAIT_TIMER,
       WAIT_PIPE_WRITE, WAIT_POLL, WAIT_SET, WAIT_FIFO };
static void release_vfork_parent(uint32_t child) {
    for(unsigned i=0;i<task_count;i++) {
        struct user_task *parent=tasks[i];
        if(!parent)continue;
        if(parent->used && parent->reason==WAIT_VFORK && parent->wait_child==(int)child)
            (void)process_wake(parent->pid);
    }
}
static int replace_image(int backend,uint64_t argv,uint64_t envp) {
    /* ELF loading and argument staging run in the serialized dispatcher. */
    static struct exec_args args;
    int rc=exec_args_read(&args,&current_task->space,argv,envp);
    if(rc<0)return rc;
    static struct vm_space replacement;
    replacement=(struct vm_space){0};
    if(!vm_space_create(&replacement))return -12;
    uint64_t entry=0;
    struct vfs_info executable;
    rc=load_program(&replacement,NULL,backend,&entry,&executable);
    if(rc<0) {
        vm_space_destroy(&replacement);return rc;
    }
    struct user_context regs={0};
    regs.rip=entry;regs.cs=0x2b;regs.ss=0x33;regs.flags=0x202;
    if(!exec_args_stack(&args,&replacement,STACK_TOP,&regs.rsp)) {
        vm_space_destroy(&replacement);return -12;
    }
    rc=mapped_sync_range(current_task,0,VM_ANON_PAGES);
    if(rc<0){vm_space_destroy(&replacement);return rc;}
    mapped_release_all(current_task);
    vm_space_activate(NULL);
    vm_space_destroy(&current_task->space);
    mapped_cache_prune();
    current_task->space=replacement;
    posix_exec_ids(executable.mode,executable.uid,executable.gid);
    posix_task_exec_close(current_task->pid);
    process_mark_exec(current_task->pid);
    signal_after_exec(&current_task->signals);
    discard_fpu_signals(current_task);
    current_task->fpu=initial_fpu;
    fpu_restore(&initial_fpu);
    current_task->regs=regs;
    release_vfork_parent(current_task->pid);
    current_task->reason=1;
    return 0;
}
int ring3_execve(uint64_t path,uint64_t argv,uint64_t envp) {
    if(!current_task)return -22;
    char name[256];
    for(unsigned i=0;;i++){
        if(i==sizeof name)return -36;
        if(path>UINT64_MAX-i)return -14;
        if(!vm_space_copyin(&current_task->space,&name[i],path+i,1))return -14;
        if(!name[i])break;
    }
    int fd=posix_open_exec(name);
    if(fd<0)return fd;
    int rc=replace_image(fd,argv,envp);
    (void)vfs_close(fd);
    return rc;
}
/* Anonymous and file mappings use the bounded per-process mmap arena. */
struct mapped_file { int backend;uint64_t offset,size,saved,inode;unsigned device; };
static int mapped_sync_page(struct user_task *task,unsigned page) {
    if(!task || page>=VM_ANON_PAGES)return -22;
    struct mapped_file_page *mapping=&task->mapped_files[page];
    if(!mapping->backend || !(mapping->flags&MAP_PAGE_SHARED) ||
       !(mapping->flags&MAP_PAGE_WRITABLE) || !mapping->length)return 0;
    if(!vm_space_mapping_read(&task->space,ANON_BASE+(uint64_t)page*PAGE,
                              mapping_io_page,mapping->length))return -14;
    int64_t saved=vfs_offset(mapping->backend);
    if(saved<0)return (int)saved;
    if(mapping->offset>SIZE_MAX || vfs_seek(mapping->backend,(size_t)mapping->offset)<0)
        return mapping->offset>SIZE_MAX?-75:-vfs_errno();
    int result=0;
    size_t done=0;
    while(done<mapping->length) {
        int written=vfs_write(mapping->backend,mapping_io_page+done,mapping->length-done);
        if(written<0){result=-vfs_errno();break;}
        if(!written){result=-28;break;}
        done+=(size_t)written;
    }
    if(vfs_seek(mapping->backend,(size_t)saved)<0 && !result)result=-vfs_errno();
    if(!result && vfs_fsync(mapping->backend)<0)result=-vfs_errno();
    return result;
}
static int mapped_sync_range(struct user_task *task,unsigned first,unsigned pages) {
    if(!task || first>VM_ANON_PAGES || pages>VM_ANON_PAGES-first)return -22;
    for(unsigned i=0;i<pages;i++) {
        int rc=mapped_sync_page(task,first+i);
        if(rc)return rc;
    }
    return 0;
}
static void mapped_release_range(struct user_task *task,unsigned first,unsigned pages) {
    if(!task || first>=VM_ANON_PAGES)return;
    if(pages>VM_ANON_PAGES-first)pages=VM_ANON_PAGES-first;
    for(unsigned i=0;i<pages;i++) {
        struct mapped_file_page *mapping=&task->mapped_files[first+i];
        if(mapping->backend>0)(void)vfs_close(mapping->backend);
        *mapping=(struct mapped_file_page){0};
    }
}
static int populate_file(void *context,unsigned page,void *dst) {
    const struct mapped_file *file=context;
    uint64_t pos=file->offset+page*PAGE;
    if(pos>=file->size)return -6;
    size_t rest=file->size-pos;
    if(rest>PAGE)rest=PAGE;
    if(vfs_seek(file->backend,pos)<0)return -vfs_errno();
    int error=0;
    while(rest) {
        int n=vfs_read(file->backend,dst,rest);
        if(n<=0){error=n<0?-vfs_errno():-5;break;}
        dst=(unsigned char *)dst+n;
        rest-=(size_t)n;
    }
    if(vfs_seek(file->backend,file->saved)<0)return -vfs_errno();
    return error;
}
static void mapped_cache_prune(void) {
    for(unsigned i=0;i<MAPPED_FILE_CACHE_SLOTS;i++) {
        struct mapped_file_cache_page *entry=&mapped_file_cache[i];
        if(!entry->used)continue;
        unsigned refs=vm_shared_cache_references(entry->id,entry->pa);
        if(refs==1) {
            (void)vm_shared_cache_release(entry->id,entry->pa);
            *entry=(struct mapped_file_cache_page){0};
        } else if(!refs)*entry=(struct mapped_file_cache_page){0};
    }
}
static int mapped_cache_page(const struct mapped_file *file,unsigned page,
                             struct mapped_file_cache_page **result) {
    uint64_t offset=file->offset+(uint64_t)page*PAGE;
    for(unsigned i=0;i<MAPPED_FILE_CACHE_SLOTS;i++) {
        struct mapped_file_cache_page *entry=&mapped_file_cache[i];
        if(entry->used && entry->device==file->device && entry->inode==file->inode &&
           entry->offset==offset) {
            if(!vm_shared_cache_references(entry->id,entry->pa))
                *entry=(struct mapped_file_cache_page){0};
            else {*result=entry;return 0;}
        }
    }
    unsigned slot=MAPPED_FILE_CACHE_SLOTS;
    for(unsigned i=0;i<MAPPED_FILE_CACHE_SLOTS;i++)if(!mapped_file_cache[i].used){slot=i;break;}
    if(slot==MAPPED_FILE_CACHE_SLOTS)return -12;
    uint64_t pa=page_alloc();
    if(!pa)return -12;
    unsigned char *dst=(unsigned char *)memory_phys_ptr(pa);
    if(!dst){(void)page_free(pa);return -12;}
    for(unsigned i=0;i<PAGE;i++)dst[i]=0;
    if(!page_claim_mapping(pa)){(void)page_free(pa);return -12;}
    int rc=populate_file((void *)file,page,dst);
    if(rc<0) {
        (void)page_release_mapping(pa);(void)page_free(pa);return rc;
    }
    unsigned id=vm_shared_cache_create(pa);
    if(!id) {
        (void)page_release_mapping(pa);(void)page_free(pa);return -12;
    }
    mapped_file_cache[slot]=(struct mapped_file_cache_page){
        pa,file->device,file->inode,offset,id,true
    };
    *result=&mapped_file_cache[slot];
    return 0;
}
void ring3_shared_file_write(unsigned device,uint64_t inode,uint64_t offset,
                             const void *data,uint64_t length) {
    if(!data || !length || offset>UINT64_MAX-length)return;
    uint64_t end=offset+length;
    const unsigned char *src=data;
    for(unsigned i=0;i<MAPPED_FILE_CACHE_SLOTS;i++) {
        struct mapped_file_cache_page *entry=&mapped_file_cache[i];
        if(!entry->used || entry->device!=device || entry->inode!=inode ||
           entry->offset>=end || offset>=entry->offset+PAGE)continue;
        uint64_t first=offset>entry->offset?offset:entry->offset;
        uint64_t last=end<entry->offset+PAGE?end:entry->offset+PAGE;
        unsigned char *dst=(unsigned char *)memory_phys_ptr(entry->pa);
        if(!dst)continue;
        for(uint64_t pos=first;pos<last;pos++)
            dst[pos-entry->offset]=src[pos-offset];
    }
}
long ring3_mmap(uint64_t addr,uint64_t length,uint64_t prot,uint64_t flags,uint64_t fd,uint64_t off) {
    enum { SHARED=1,PRIVATE=2,FIXED=16,ANONYMOUS=32 };
    unsigned mode=flags&(SHARED|PRIVATE);
    if(!current_task || !length || (prot&~7ULL) || (flags&~0x33ULL) ||
       (mode!=SHARED && mode!=PRIVATE) || (off&(PAGE-1)) ||
       ((flags&FIXED) && (addr&(PAGE-1))))return -22;
    if(length>VM_ANON_PAGES*PAGE)return -12;
    if((prot&2) && (prot&4))return -13;
    unsigned pages=(unsigned)((length+PAGE-1)/PAGE);
    struct mapped_file file={0};
    bool can_write=false;
    if(flags&ANONYMOUS) {
        if(fd!=UINT64_MAX || off)return -22;
    } else {
        if(fd>INT32_MAX)return -9;
        int backend=posix_map_backend((int)fd,&can_write);
        if(backend<0)return backend;
        if(mode==SHARED && (prot&2) && !can_write)return -13;
        if(off>INT64_MAX)return -22;
        if(length-1>INT64_MAX-off)return -75;
        struct vfs_info info;
        if(vfs_fstat(backend,&info)<0)return -vfs_errno();
        if(info.is_dir || vfs_device_kind(backend))return -95;
        int64_t saved=vfs_offset(backend);
        if(saved<0)return saved;
        file=(struct mapped_file){backend,off,info.size,(uint64_t)saved,info.ino,info.dev};
    }
    unsigned fixed_first=0;
    bool fixed_range=(flags&FIXED) && addr>=ANON_BASE &&
                     (addr-ANON_BASE)/PAGE<VM_ANON_PAGES &&
                     pages<=VM_ANON_PAGES-(unsigned)((addr-ANON_BASE)/PAGE);
    if(fixed_range) {
        fixed_first=(unsigned)((addr-ANON_BASE)/PAGE);
        int sync=mapped_sync_range(current_task,fixed_first,pages);
        if(sync<0)return sync;
    }
    unsigned retained=0;
    if(!(flags&ANONYMOUS) && mode==SHARED) {
        while(retained<pages && vfs_retain(file.backend)==0)retained++;
        if(retained!=pages) {
            int error=-vfs_errno();
            while(retained--) (void)vfs_close(file.backend);
            return error;
        }
    }
    static uint64_t shared_frames[VM_ANON_PAGES];
    static uint16_t shared_ids[VM_ANON_PAGES];
    bool cached_shared=!(flags&ANONYMOUS) && mode==SHARED;
    if(cached_shared) {
        mapped_cache_prune();
        for(unsigned i=0;i<pages;i++) {
            struct mapped_file_cache_page *entry=NULL;
            int rc=mapped_cache_page(&file,i,&entry);
            if(rc<0) {
                while(retained--) (void)vfs_close(file.backend);
                mapped_cache_prune();
                return rc;
            }
            shared_frames[i]=entry->pa;
            shared_ids[i]=(uint16_t)entry->id;
        }
    }
    int64_t mapped=cached_shared?
        vm_space_map_shared_region(&current_task->space,pages,addr,flags&FIXED,prot,
                                   shared_frames,shared_ids):
        vm_space_map_region(&current_task->space,pages,addr,flags&FIXED,mode==SHARED,
                            prot,flags&ANONYMOUS?NULL:populate_file,&file);
    if(mapped<0) {
        while(retained--) (void)vfs_close(file.backend);
        mapped_cache_prune();
        return mapped;
    }
    unsigned first=(unsigned)(((uint64_t)mapped-ANON_BASE)/PAGE);
    mapped_release_range(current_task,first,pages);
    if(!(flags&ANONYMOUS) && mode==SHARED) {
        uint64_t file_offset=off,remaining=length;
        for(unsigned i=0;i<pages;i++) {
            uint64_t available=file_offset<file.size?file.size-file_offset:0;
            uint64_t bytes=available<PAGE?available:PAGE;
            if(bytes>remaining)bytes=remaining;
            current_task->mapped_files[first+i]=(struct mapped_file_page){
                file.backend,file_offset,(unsigned)bytes,
                MAP_PAGE_SHARED|((prot&2)?MAP_PAGE_WRITABLE:0),can_write
            };
            file_offset+=PAGE;
            remaining-=remaining<PAGE?remaining:PAGE;
        }
    }
    mapped_cache_prune();
    return mapped;
}
long ring3_munmap(uint64_t addr,uint64_t length) {
    if(!current_task || !length || length>VM_ANON_PAGES*PAGE || (addr&(PAGE-1)))return -22;
    unsigned pages=(unsigned)((length+PAGE-1)/PAGE);
    if(addr<ANON_BASE || (addr-ANON_BASE)/PAGE>=VM_ANON_PAGES ||
       pages>VM_ANON_PAGES-(unsigned)((addr-ANON_BASE)/PAGE))return -22;
    unsigned first=(unsigned)((addr-ANON_BASE)/PAGE);
    int sync=mapped_sync_range(current_task,first,pages);
    if(sync<0)return sync;
    if(!vm_space_unmap_anonymous(&current_task->space,addr,pages))return -22;
    mapped_release_range(current_task,first,pages);
    mapped_cache_prune();
    return 0;
}
long ring3_mprotect(uint64_t addr,uint64_t length,uint64_t prot) {
    if(!current_task || !length || length>VM_ANON_PAGES*PAGE || (addr&(PAGE-1)) || (prot&~7ULL))return -22;
    if((prot&2) && (prot&4))return -13;
    unsigned pages=(unsigned)((length+PAGE-1)/PAGE);
    if(addr<ANON_BASE || (addr-ANON_BASE)/PAGE>=VM_ANON_PAGES ||
       pages>VM_ANON_PAGES-(unsigned)((addr-ANON_BASE)/PAGE))return -12;
    unsigned first=(unsigned)((addr-ANON_BASE)/PAGE);
    if(prot&2)for(unsigned i=0;i<pages;i++) {
        const struct mapped_file_page *mapping=&current_task->mapped_files[first+i];
        if(mapping->backend && (mapping->flags&MAP_PAGE_SHARED) && !mapping->can_write)return -13;
    }
    int result=vm_space_anon_protection(&current_task->space,addr,pages,(unsigned)prot);
    if(result==0 && (prot&2))for(unsigned i=0;i<pages;i++) {
        struct mapped_file_page *mapping=&current_task->mapped_files[first+i];
        if(mapping->backend && (mapping->flags&MAP_PAGE_SHARED))
            mapping->flags|=MAP_PAGE_WRITABLE;
    }
    return result;
}
long ring3_msync(uint64_t addr,uint64_t length,uint64_t flags) {
    enum { MS_ASYNC=1,MS_INVALIDATE=2,MS_SYNC=4 };
    uint64_t sync=flags&(MS_ASYNC|MS_SYNC);
    if(!current_task || !length || length>VM_ANON_PAGES*PAGE || (addr&(PAGE-1)) ||
       (flags&~(MS_ASYNC|MS_INVALIDATE|MS_SYNC)) ||
       (sync!=MS_ASYNC && sync!=MS_SYNC))return -22;
    unsigned pages=(unsigned)((length+PAGE-1)/PAGE);
    if(addr<ANON_BASE || (addr-ANON_BASE)/PAGE>=VM_ANON_PAGES ||
       pages>VM_ANON_PAGES-(unsigned)((addr-ANON_BASE)/PAGE))return -12;
    unsigned first=(unsigned)((addr-ANON_BASE)/PAGE);
    if(!vm_space_anon_range_mapped(&current_task->space,addr,pages))return -12;
    return mapped_sync_range(current_task,first,pages);
}
int ring3_wait_status(uint32_t caller,int child,int *status) {
    int result=process_collect_selected(caller,child,status);
    return result==0?-11:result;
}

static struct user_task *task_for_pid(uint32_t pid) {
    for(unsigned i=0;i<task_count;i++)
        if(tasks[i] && tasks[i]->used && tasks[i]->pid==pid)return tasks[i];
    return NULL;
}
bool ring3_signal_ignored_or_blocked(uint32_t pid,int sig) {
    struct user_task *task=task_for_pid(pid);
    return task && signal_valid(sig) &&
           (signal_ignored(&task->signals,sig) || (task->signals.mask&(1ULL<<sig)));
}
static void notify_parent(uint32_t child,bool job_event) {
    struct user_task *parent=task_for_pid(process_parent_of(child));
    if(parent && !(job_event && (parent->signals.actions[SIGCHLD].flags&SA_NOCLDSTOP)))
        signal_queue(&parent->signals,SIGCHLD);
}
static void queue_signal(uint32_t pid,int sig) {
    struct user_task *t=task_for_pid(pid);
    if(!t)return;
    bool stopped=process_is_stopped(pid);
    signal_queue(&t->signals,sig);
    if(sig==SIGSTOP || sig==SIGCONT) {
        if(stopped==(sig==SIGCONT))notify_parent(pid,true);
    } else if(signal_stop(sig) && !t->signals.actions[sig].handler &&
              !(t->signals.mask & (1ULL<<sig))) {
        t->signals.pending&=~(1ULL<<sig);
        process_stop(pid,sig);
        if(!stopped)notify_parent(pid,true);
    }
}
int ring3_terminal_signal(uint32_t pgid,int sig) {
    if(!init_pid || !pgid || !signal_valid(sig))return -22;
    return process_send_signal(init_pid,-(int)pgid,sig,0,0,queue_signal);
}
/* ITIMER_REAL belongs to the process. It survives exec, starts disarmed
 * in a forked child, and coalesces missed expirations into one SIGALRM. */
struct timer_value {int64_t sec,usec;};
struct interval_value {struct timer_value interval,value;};
static int timer_ticks(struct timer_value duration,uint64_t *ticks) {
    if(duration.sec<0 || duration.usec<0 || duration.usec>=1000000)return -22;
    if((uint64_t)duration.sec>(UINT64_MAX-101)/100)return -75;
    *ticks=(uint64_t)duration.sec*100+((uint64_t)duration.usec+9999)/10000;
    return 0;
}
static struct timer_value timer_value(uint64_t ticks) {
    return (struct timer_value){(int64_t)(ticks/100),(int64_t)(ticks%100)*10000};
}
static void timer_update(struct user_task *task,uint64_t now) {
    uint64_t late=now-task->timer_start;
    if(!task->timer_ticks || late<task->timer_ticks)return;
    signal_queue(&task->signals,SIGALRM);
    if(task->timer_interval)
        task->timer_start=now-(late-task->timer_ticks)%task->timer_interval;
    task->timer_ticks=task->timer_interval;
    task->timer_first=false;
}
static long interval_timer(struct user_task *task,struct user_context *ctx) {
    if(ctx->rdi!=0)return -22;
    bool setting=ctx->rax==38;
    struct interval_value input;
    uint64_t interval=0,first=0;
    if(setting) {
        if(!vm_space_copyin(&task->space,&input,ctx->rsi,sizeof input))return -14;
        int rc=timer_ticks(input.interval,&interval);
        if(!rc)rc=timer_ticks(input.value,&first);
        if(rc)return rc;
    }
    uint64_t now=interrupt_ticks();
    timer_update(task,now);
    uint64_t out=setting?ctx->rdx:ctx->rsi;
    if(out || !setting) {
        uint64_t left=task->timer_ticks?task->timer_ticks-(now-task->timer_start):0;
        /* The extra tick at arming prevents early delivery. */
        if(left>1 && task->timer_first && task->timer_start==now)left--;
        struct interval_value old={timer_value(task->timer_interval),timer_value(left)};
        if(!vm_space_copyout(&task->space,out,&old,sizeof old))return -14;
    }
    if(setting) {
        task->timer_start=now;
        task->timer_first=!!first;
        task->timer_ticks=first?first+1:0;
        task->timer_interval=interval;
    }
    return 0;
}
static int take_waited_signal(struct user_task *task) {
    uint64_t available=task->signals.pending & task->wait_set;
    if(!available)return 0;
    for(int sig=1;sig<32;sig++)if(available&(1ULL<<sig)) {
        task->signals.pending&=~(1ULL<<sig);
        return sig;
    }
    return 0;
}

static void elapsed_time(const struct user_task *task,uint64_t *sec,uint64_t *nsec) {
    uint64_t elapsed=interrupt_ticks()-task->sleep_start;
    uint64_t ticks=elapsed?elapsed-1:0;
    *sec=ticks/100;
    *nsec=(ticks%100)*10000000;
}

static int poll_result(struct user_task *task,uint64_t destination) {
    int ready=posix_poll(task->pid,task->poll_fds,task->poll_count,task->poll_selecting);
    uint64_t sec=0,nsec=0;
    if(task->poll_timed)elapsed_time(task,&sec,&nsec);
    if(!ready && (!task->poll_timed || sec<task->sleep_sec ||
                 (sec==task->sleep_sec && nsec<task->sleep_nsec)))return -11;
    if(task->poll_count && !vm_space_copyout(&task->space,destination,task->poll_fds,
                                            task->poll_count*sizeof task->poll_fds[0]))return -14;
    return ready;
}

static int dispatch_poll(struct user_context *ctx) {
    struct user_task *task=current_task;
    struct {int64_t sec,nsec;} timeout={0};
    long result=-22;
    if(ctx->rsi>KILONS_POLL_MAX || ctx->r8>1)goto done;
    if(ctx->rsi>task->poll_capacity) {
        struct pollfd *grown=kmalloc((size_t)ctx->rsi*sizeof(*grown));
        if(!grown){result=-12;goto done;}
        if(task->poll_fds)(void)kfree(task->poll_fds);
        task->poll_fds=grown;task->poll_capacity=(unsigned)ctx->rsi;
    }
    result=-14;
    size_t size=ctx->rsi*sizeof task->poll_fds[0];
    if(size && (!vm_space_copyin(&task->space,task->poll_fds,ctx->rdi,size) ||
                !vm_user_check(ctx->rdi,size,true)))goto done;
    if(ctx->rdx && !vm_space_copyin(&task->space,&timeout,ctx->rdx,sizeof timeout))goto done;
    result=-22;
    if(timeout.sec<0 || timeout.nsec<0 || timeout.nsec>=1000000000)goto done;
    if(ctx->r10 && signal_suspend(&task->signals,&task->space,ctx->r10)<0) {
        result=-14;
        goto done;
    }
    task->poll_count=(unsigned)ctx->rsi;
    task->poll_selecting=!!ctx->r8;
    task->poll_timed=!!ctx->rdx;
    task->sleep_start=interrupt_ticks();
    task->sleep_sec=(uint64_t)timeout.sec;
    task->sleep_nsec=(uint64_t)timeout.nsec;
    if(signal_ready(&task->signals)) {
        result=-4;
        goto done;
    }
    result=poll_result(task,ctx->rdi);
    if(result==-11) {
        task->regs=*ctx;
        task->reason=WAIT_POLL;
        return 1;
    }
    signal_cancel_suspend(&task->signals);
done:
    ctx->rax=(uint64_t)result;
    return 0;
}

static int dispatch(struct user_context *ctx) {
    static bool boot_syscall_seen;
    if(!current_task)return 1;
    if(KILONS_DIAGNOSTIC && !boot_syscall_seen) {
        boot_syscall_seen=true;
        console_write("kilons: P0 BOOT first user syscall nr=");
        print_uint(ctx->rax);
        console_write("\n");
    }
    if(ctx->rax==60) { /* _exit(status) */
        current_task->reason=2;
        current_task->exit_status=(int)((ctx->rdi&255U)<<8);
        return 1;
    }
    if(ctx->rax==26) { /* msync */
        ctx->rax=(uint64_t)ring3_msync(ctx->rdi,ctx->rsi,ctx->rdx);
        return 0;
    }
    if(ctx->rax==9) { /* mmap: validate all six ABI arguments */
        ctx->rax=(uint64_t)ring3_mmap(ctx->rdi,ctx->rsi,ctx->rdx,ctx->r10,ctx->r8,ctx->r9);
        return 0;
    }
    if(ctx->rax==11) { /* munmap */
        ctx->rax=(uint64_t)ring3_munmap(ctx->rdi,ctx->rsi);
        return 0;
    }
    if(ctx->rax==10) { /* mprotect */
        ctx->rax=(uint64_t)ring3_mprotect(ctx->rdi,ctx->rsi,ctx->rdx);
        return 0;
    }
    if(ctx->rax==57 || ctx->rax==58) {
        bool suspend_parent=ctx->rax==58;
        int child=ring3_fork(ctx);
        ctx->rax=(uint64_t)(int64_t)child;
        if(suspend_parent && child>0) {
            current_task->regs=*ctx;
            current_task->reason=WAIT_VFORK;
            current_task->wait_child=child;
            return 1;
        }
        return 0;
    }
    if(ctx->rax==109) {
        ctx->rax=(uint64_t)(int64_t)process_set_group(current_task->pid,(int)ctx->rdi,(int)ctx->rsi);
        return 0;
    }
    if(ctx->rax==121 || ctx->rax==124) {
        ctx->rax=(uint64_t)(int64_t)process_group_id(current_task->pid,(int)ctx->rdi,ctx->rax==124);
        return 0;
    }
    if(ctx->rax==112) {
        ctx->rax=(uint64_t)(int64_t)process_new_session(current_task->pid);
        return 0;
    }
    if(ctx->rax==17 || ctx->rax==18) {
        ctx->rax=(uint64_t)posix_positioned_io(ctx->rax==18,(int)ctx->rdi,ctx->rsi,ctx->rdx,(int64_t)ctx->r10);
        return 0;
    }
    if(ctx->rax==260) {
        ctx->rax=(uint64_t)posix_chownat((int)ctx->rdi,ctx->rsi,(unsigned)ctx->rdx,(unsigned)ctx->r10,(int)ctx->r8,(int)ctx->r9);
        return 0;
    }
    if(ctx->rax==280) {
        ctx->rax=(uint64_t)posix_utimens((int)ctx->rdi,ctx->rsi,ctx->rdx,(int)ctx->r10,(int)ctx->r8);
        return 0;
    }
    struct user_signals *signals=&current_task->signals;
    if(ctx->rax==13 || ctx->rax==14) {
        ctx->rax=ctx->rax==13?signal_action(signals,&current_task->space,ctx):
                             signal_mask(signals,&current_task->space,ctx);
        return 0;
    }
    if(ctx->rax==515) {
        uint64_t target=ctx->rdi;
        if(!target || !vm_space_check(&current_task->space,target-1,1,true)) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        while(signals->depth) {
            struct saved_handler *frame=&signals->frames[signals->depth-1];
            if(target<frame->context.rsp)break;
            if(!current_task->fpu_signals)break;
            signals->mask=frame->mask;signals->depth--;
            struct fpu_signal_frame *f=current_task->fpu_signals;
            current_task->fpu_signals=f->previous;(void)kfree(f);
        }
        ctx->rax=0;return 0;
    }
    if(ctx->rax==15) {
        struct fpu_signal_frame *f=current_task->fpu_signals;
        if(!f || !signal_return(signals,ctx))ctx->rax=(uint64_t)-22;
        else {
            current_task->fpu_signals=f->previous;
            fpu_restore(&f->state);
            current_task->fpu=f->state;
            (void)kfree(f);
        }
        return 0;
    }
    if(ctx->rax==127) {
        uint64_t pending=signals->pending & signals->mask;
        ctx->rax=vm_space_copyout(&current_task->space,ctx->rdi,&pending,sizeof pending)?0:(uint64_t)-14;
        return 0;
    }
    if(ctx->rax==36 || ctx->rax==38) {
        ctx->rax=(uint64_t)interval_timer(current_task,ctx);
        return 0;
    }
    if(ctx->rax==128) { /* synchronous wait for a member of a blocked signal set */
        uint64_t set;
        if(!vm_space_copyin(&current_task->space,&set,ctx->rdi,sizeof set)) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        current_task->wait_set=set & KILONS_SIGNAL_SET & ~((1ULL<<SIGKILL)|(1ULL<<SIGSTOP));
        int sig=take_waited_signal(current_task);
        if(sig){ctx->rax=(uint64_t)sig;return 0;}
        current_task->regs=*ctx;
        current_task->reason=WAIT_SET;
        return 1;
    }
    if(ctx->rax==35) {
        struct {int64_t sec,nsec;} req;
        if(!vm_space_copyin(&current_task->space,&req,ctx->rdi,sizeof req)) {
            ctx->rax=(uint64_t)-14;
            return 0;
        }
        if(req.sec<0 || req.nsec<0 || req.nsec>=1000000000) {
            ctx->rax=(uint64_t)-22;
            return 0;
        }
        if(!req.sec && !req.nsec){ctx->rax=0;return 0;}
        /* Count only complete ticks; the first IRQ may be imminent. */
        current_task->sleep_sec=(uint64_t)req.sec;
        current_task->sleep_nsec=(uint64_t)req.nsec;
        current_task->sleep_start=interrupt_ticks();
        current_task->sleep_remaining=ctx->rsi;
        current_task->regs=*ctx;
        current_task->regs.rax=0;
        current_task->reason=WAIT_TIMER;
        return 1;
    }
    if(ctx->rax==34 || ctx->rax==130) {
        if(ctx->rax==130 && signal_suspend(signals,&current_task->space,ctx->rdi)<0) {
            ctx->rax=(uint64_t)-14;
            return 0;
        }
        ctx->rax=(uint64_t)-4;
        current_task->regs=*ctx;
        current_task->reason=WAIT_SIGNAL;
        return 1;
    }
    if(ctx->rax==62) {
        int sig=(int)ctx->rsi;
        int rc=(sig && !signal_valid(sig))?-22:
            process_send_signal(current_task->pid,(int)ctx->rdi,sig,posix_real_uid(),posix_effective_uid(),queue_signal);
        ctx->rax=(uint64_t)(int64_t)rc;
        if(!rc && process_is_stopped(current_task->pid)) {
            current_task->regs=*ctx;
            current_task->reason=1;
            return 1;
        }
        return 0;
    }
    if(ctx->rax==247) {
        /* libc uses the same encoded exit status as waitpid. The group
         * parameter can explicitly select pgid 1 independently of "any". */
        int selector=(int)ctx->rdi,status=0;
        uint32_t uid=0;
        unsigned group=(unsigned)ctx->r10,options=(unsigned)ctx->rdx;
        unsigned events=options>>2;
        if(!events || options&~31U || !vm_user_check(ctx->rsi,2*sizeof(status),true)) {
            ctx->rax=(uint64_t)(int64_t)((!events || options&~31U)?-22:-14);
            return 0;
        }
        if(!selector && !group)group=(unsigned)process_group_id(current_task->pid,0,false);
        int rc=process_wait_events(current_task->pid,selector,group,&status,!!(options&2),&uid,events);
        if(rc || (options&1)) {
            unsigned event[2]={(unsigned)status,uid};
            if(rc>0 && !vm_space_copyout(&current_task->space,ctx->rsi,event,sizeof event))rc=-14;
            ctx->rax=(uint64_t)(int64_t)rc;
            return 0;
        }
        current_task->wait_child=selector;
        current_task->wait_group=group;
        current_task->wait_events=events;
        current_task->wait_info=true;
        current_task->wait_peek=!!(options&2);
        current_task->wait_user_status=ctx->rsi;
        current_task->wait_write_pending=false;
        current_task->regs=*ctx;
        current_task->reason=3;
        return 1;
    }
    if(ctx->rax==265) {
        ctx->rax=(uint64_t)posix_linkat((int)ctx->rdi,ctx->rsi,(int)ctx->rdx,ctx->r10,(int)ctx->r8);
        return 0;
    }
    if(ctx->rax==264) {
        ctx->rax=(uint64_t)posix_renameat((int)ctx->rdi,ctx->rsi,(int)ctx->rdx,ctx->r10);
        return 0;
    }
    if(ctx->rax==439 || ctx->rax==452) {
        ctx->rax=ctx->rax==439?(uint64_t)posix_faccessat((int)ctx->rdi,ctx->rsi,(int)ctx->rdx,(int)ctx->r10):
                               (uint64_t)posix_fchmodat((int)ctx->rdi,ctx->rsi,(unsigned)ctx->rdx,(int)ctx->r10);
        return 0;
    }
    if(ctx->rax==2 || ctx->rax==257) {
        long result=ctx->rax==2?posix_openat(-100,ctx->rdi,ctx->rsi,(unsigned)ctx->rdx):
                                 posix_openat((int)ctx->rdi,ctx->rsi,ctx->rdx,(unsigned)ctx->r10);
        if(result>=0 && posix_fifo_pending(current_task->pid,(int)result)) {
            current_task->opening_fd=(int)result;
            current_task->regs=*ctx;
            current_task->reason=WAIT_FIFO;
            return 1;
        }
        ctx->rax=(uint64_t)result;
        return 0;
    }
    if(ctx->rax==267) {
        ctx->rax=(uint64_t)posix_readlinkat((int)ctx->rdi,ctx->rsi,ctx->rdx,ctx->r10);
        return 0;
    }
    if(ctx->rax==262) {
        ctx->rax=(uint64_t)posix_fstatat((int)ctx->rdi,ctx->rsi,ctx->rdx,(int)ctx->r10,ctx->r8);
        return 0;
    }
    if(ctx->rax==322) {
        int backend=posix_exec_backend((int)ctx->rdi);
        int rc=backend<0?backend:replace_image(backend,ctx->rsi,ctx->rdx);
        if(rc==0)return 1;
        ctx->rax=(uint64_t)(int64_t)rc;
        return 0;
    }
    if(ctx->rax==59) { /* execve: successful call never returns to old image */
        int rc=ring3_execve(ctx->rdi,ctx->rsi,ctx->rdx);
        if(rc==0)return 1;
        ctx->rax=(uint64_t)(int64_t)rc;return 0;
    }
    if(ctx->rax==24) { /* sched_yield() */
        ctx->rax=0;
        current_task->regs=*ctx;
        current_task->reason=1;
        return 1;
    }
    if(ctx->rax==KILONS_SYS_PPOLL)return dispatch_poll(ctx);
    uint64_t nr=ctx->rax;
    bool message=nr==KILONS_SYS_SEND || nr==KILONS_SYS_RECV;
    bool socket_call=message || nr==KILONS_SYS_SOCKETPAIR || nr==KILONS_SYS_SHUTDOWN ||
                     nr==KILONS_SYS_GETSOCKOPT || nr==KILONS_SYS_SOCKET ||
                     nr==KILONS_SYS_BIND || nr==KILONS_SYS_LISTEN ||
                     nr==KILONS_SYS_CONNECT || nr==KILONS_SYS_ACCEPT ||
                     nr==KILONS_SYS_ACCEPT4 || nr==KILONS_SYS_GETSOCKNAME ||
                     nr==KILONS_SYS_GETPEERNAME;
    bool vector=nr==KILONS_SYS_READV || nr==KILONS_SYS_WRITEV;
    bool positioned=nr==KILONS_SYS_PREADV || nr==KILONS_SYS_PWRITEV;
    bool writing=nr==1 || nr==KILONS_SYS_SEND || nr==KILONS_SYS_WRITEV || nr==KILONS_SYS_PWRITEV;
    uint64_t total=ctx->rdx;
    long result=socket_call?posix_socket_message(nr,ctx->rdi,ctx->rsi,ctx->rdx,ctx->r10,ctx->r8,ctx->r9):
        vector || positioned?
        posix_vector_io(writing,(int)ctx->rdi,ctx->rsi,(int)ctx->rdx,(int64_t)ctx->r10,
                        positioned,0,&total):
        posix_dispatch(nr,ctx->rdi,ctx->rsi,ctx->rdx);
    if(writing && !positioned && result>0 && (uint64_t)result<total &&
       posix_blocking_pipe_writer(current_task->pid,ctx->rdi)) {
        current_task->pipe_written=(uint64_t)result;
        current_task->io_total=total;
        current_task->regs=*ctx;
        current_task->reason=WAIT_PIPE_WRITE;
        return 1;
    }
    if(writing && result==-32 && !(message && (ctx->r10&MSG_NOSIGNAL)))signal_queue(signals,SIGPIPE);
    if(result==-27 && (writing || nr==76 || nr==77))signal_queue(signals,SIGXFSZ);
    if(nr==1 && result==-14 && current_task->pid==init_pid) {
        static unsigned failed_writes;
        if(failed_writes++<3) {
            console_write("kilons: P0 BOOT EFAULT write(fd=");print_uint(ctx->rdi);
            console_write(", buf=");print_hex64(ctx->rsi);
            console_write(", len=");print_uint(ctx->rdx);
            console_write(", reason=");
            uint64_t count=ctx->rdx;
            if(count>4096U-(ctx->rsi&4095U))count=4096U-(ctx->rsi&4095U);
            print_uint((unsigned)vm_user_check_reason(ctx->rsi,count,false));
            console_write(")\n");
        }
    }
    bool connecting=nr==KILONS_SYS_CONNECT;
    bool accepting=nr==KILONS_SYS_ACCEPT || nr==KILONS_SYS_ACCEPT4;
    bool io_writing=writing || connecting;
    uint64_t wait_total=(connecting || accepting)?1:total;
    if((nr<=1 || vector || connecting || accepting || (message && !(ctx->r10&MSG_DONTWAIT))) && result==-11 &&
       ((!writing && posix_tty_blocking(current_task->pid,ctx->rdi)) ||
        posix_io_should_wait(current_task->pid,ctx->rdi,io_writing,wait_total))){
        /* No bytes transferred. Resume at the int $0x80 instruction with
         * its original arguments once a peer makes progress or closes. */
        current_task->regs=*ctx;
        current_task->regs.rip-=2;
        current_task->io_total=wait_total;
        current_task->io_writing=io_writing;
        current_task->reason=WAIT_IO;
        return 1;
    }
    if(nr==72 && (ctx->rsi==F_SETLKW || ctx->rsi==F_OFD_SETLKW) && result==-11) {
        current_task->regs=*ctx;
        current_task->reason=WAIT_RECORD_LOCK;
        return 1;
    }
    if(nr==61 && result==-11 && ctx->rdx==0) {
        /* The child exists but has not exited. Suspend this parent instead
         * of making userspace poll in a sched_yield() loop. */
        current_task->wait_events=1;
        current_task->wait_info=false;
        current_task->wait_peek=false;
        current_task->wait_child=(int)ctx->rdi;
        if(!current_task->wait_child)
            current_task->wait_group=(uint32_t)process_group_id(current_task->pid,0,false);
        current_task->wait_user_status=ctx->rsi;
        current_task->wait_write_pending=false;
        current_task->regs=*ctx;
        current_task->reason=3;
        return 1;
    }
    ctx->rax=(uint64_t)result;
    return 0;
}
int ring3_trap_syscall(struct user_context *ctx) {
    if(dispatch(ctx))return 1;
    if(signal_ready(&current_task->signals)) {
        current_task->regs=*ctx;
        current_task->reason=1;
        return 1;
    }
    return 0;
}
/* IRQ0 samples the current task. Time spent in interrupt-masked kernel
 * sections is not sampled by this single-CPU backend. */
void ring3_account_tick(bool system) {
    if(current_task)process_account_tick(current_task->pid,system);
}
bool ring3_preempt(const uint64_t *regs,uint64_t rip,uint64_t cs,
                   uint64_t flags,uint64_t rsp,uint64_t ss) {
    if(!current_task || (cs&3U)!=3U)return false;
    /* IRQ stack layout matches the saved registers; vector and error code
     * are excluded from the resulting user iret frame. */
    struct user_context *r=&current_task->regs;
    r->r15=regs[0];r->r14=regs[1];r->r13=regs[2];r->r12=regs[3];
    r->r11=regs[4];r->r10=regs[5];r->r9=regs[6];r->r8=regs[7];
    r->rdi=regs[8];r->rsi=regs[9];r->rbp=regs[10];r->rbx=regs[11];
    r->rdx=regs[12];r->rcx=regs[13];r->rax=regs[14];
    current_task->regs.rip=rip;
    current_task->regs.cs=cs;
    current_task->regs.flags=flags;
    current_task->regs.rsp=rsp;
    current_task->regs.ss=ss;
    current_task->reason=1;
    return true;
}
void ring3_on_fault(uint64_t vector,uint64_t error,uint64_t rip,uint64_t address) {
    (void)error;(void)rip;(void)address;
    if(!current_task) { console_write("kilons: invalid user fault context\n");for(;;)__asm__ volatile("cli;hlt"); }
    int sig=(vector==0 || vector==16 || vector==19)?SIGFPE:vector==6?SIGILL:SIGSEGV;
    if(current_task->signals.actions[sig].handler>1 && !(current_task->signals.mask & (1ULL<<sig))) {
        signal_queue(&current_task->signals,sig);
        current_task->reason=1;
        return;
    }
    current_task->reason=2;
    current_task->exit_status=sig; /* SIGFPE, SIGILL, SIGSEGV */
    console_write("kilons: isolated user exception PID=");print_uint(current_task->pid);
    console_write(" vector=");print_uint(vector);console_write("; kernel continues\n");
}
static void run_task(struct user_task *t) {
    static bool first_init_dispatch=true;
    bool trace_init = KILONS_DIAGNOSTIC && t->pid==init_pid && first_init_dispatch;
    if(trace_init)first_init_dispatch=false;
    if(!process_start(t->pid)) {
        if(t->pid==init_pid)console_write("kilons: P0 BOOT ERROR init not READY\n");
        return;
    }
    if(trace_init)console_write("kilons: P0 BOOT init process selected\n");
    bool first_run = !t->started;
    if(!t->started) {
        if(!posix_task_begin(t->pid)) {
            /* A missing task_io slot is fatal to this process, not to the
             * kernel. Report status through the normal wait/reap channel. */
            console_write("kilons: process IO allocation failed PID=");
            print_uint(t->pid);console_write("\n");
            release_vfork_parent(t->pid);
            (void)process_exit(t->pid,255<<8);
            vm_space_destroy(&t->space);
            forget_task(t);
            return;
        }
        t->started=true;
    }
    posix_task_activate(t->pid);
    /* Check the private address space on first dispatch. Rechecking all
     * 512 entries on every keyboard-poll yield would harm responsiveness. */
    if(first_run && !vm_space_validate(&t->space)) {
        console_write("kilons: P0 BOOT ERROR user page-table audit FAIL\n");
        posix_task_end();
        (void)process_exit(t->pid,255<<8);
        release_vfork_parent(t->pid);
        vm_space_destroy(&t->space);
        forget_task(t);
        posix_task_activate(0);
        return;
    }
    if(trace_init)console_write("kilons: P0 BOOT init IO and VM verified\n");
    vm_space_activate(&t->space);
    if(t->wait_write_pending) {
        unsigned event[2]={(unsigned)t->wait_status,t->wait_uid};
        if(t->wait_user_status &&
           !vm_space_copyout(&t->space,t->wait_user_status,event,t->wait_info?sizeof event:sizeof(int)))
            t->regs.rax=(uint64_t)(int64_t)-14; /* EFAULT rather than kernel fault */
        t->wait_write_pending=false;
    }
    tss_set_rsp0((uint64_t)(uintptr_t)(t->supervisor_stack+sizeof(t->supervisor_stack)));
    current_task=t;
    bool finish_pipe=t->reason==WAIT_PIPE_WRITE;
    t->reason=0;
    if(finish_pipe) {
        struct user_context *r=&t->regs;
        if(!signal_ready(&t->signals)) {
            long n;
            if(r->rax==KILONS_SYS_WRITEV) {
                uint64_t total;
                n=posix_vector_io(true,(int)r->rdi,r->rsi,(int)r->rdx,0,false,
                                  t->pipe_written,&total);
            } else {
                n=posix_dispatch(1,r->rdi,r->rsi+t->pipe_written,t->io_total-t->pipe_written);
            }
            if(n>0)t->pipe_written+=(uint64_t)n;
            if(n==-32)signal_queue(&t->signals,SIGPIPE);
            if(t->pipe_written<t->io_total && (n>0 || n==-11) &&
               posix_blocking_pipe_writer(t->pid,r->rdi))t->reason=WAIT_PIPE_WRITE;
        }
        if(!t->reason)r->rax=t->pipe_written;
    }
    if(trace_init)console_write("kilons: P0 BOOT entering user iret\n");
    int sig=signal_ready(&t->signals);
    if(sig) {
        t->signals.pending&=~(1ULL<<sig);
        if(!t->signals.actions[sig].handler) {
            if(signal_stop(sig)) {
                signal_cancel_suspend(&t->signals);
                process_stop(t->pid,sig);
                notify_parent(t->pid,true);
                t->reason=1;
            } else {
                t->reason=2;
                t->exit_status=sig;
            }
        } else {
            /* Preserve the interrupted FP environment across nested handlers.
             * Allocate before publishing the signal frame. */
            struct fpu_signal_frame *f=kmalloc(sizeof *f);
            if(!f || !signal_enter(&t->signals,&t->space,&t->regs,sig)) {
                if(f)(void)kfree(f);
                t->reason=2;t->exit_status=SIGSEGV;
            } else {
                f->state=t->fpu;f->previous=t->fpu_signals;t->fpu_signals=f;
            }
        }
    }
    if(!t->reason)ring3_resume(&t->regs,&t->fpu);
    process_note_uid(t->pid,posix_real_uid(),posix_saved_uid());
    current_task=NULL;
    vm_space_activate(NULL);
    if(t->reason==1) {
        (void)process_suspend(t->pid);
    } else if(t->reason==3 || t->reason==WAIT_IO || t->reason==WAIT_VFORK || t->reason==WAIT_RECORD_LOCK || t->reason==WAIT_SIGNAL || t->reason==WAIT_TIMER || t->reason==WAIT_PIPE_WRITE || t->reason==WAIT_POLL || t->reason==WAIT_SET || t->reason==WAIT_FIFO) {
        (void)process_block(t->pid);
    } else {
        release_vfork_parent(t->pid);
        if(t->reason!=2)t->exit_status=255<<8;
        if(t->pid==init_pid)init_completed=t->exit_status==0;
        (void)mapped_sync_range(t,0,VM_ANON_PAGES);
        posix_task_end();
        uint32_t parent_pid=process_parent_of(t->pid);
        struct user_task *parent=task_for_pid(parent_pid);
        notify_parent(t->pid,false);
        (void)process_exit(t->pid,t->exit_status);
        if(parent && (parent->signals.actions[SIGCHLD].handler==1 ||
                      (parent->signals.actions[SIGCHLD].flags&SA_NOCLDWAIT))) {
            int status;
            (void)process_collect(parent_pid,t->pid,&status);
        }
        mapped_release_all(t);
        vm_space_destroy(&t->space);
        mapped_cache_prune();
        if(KILONS_DIAGNOSTIC) {
            console_write("kilons: user PID=");print_uint(t->pid);
            console_write(" exited status=");print_uint((unsigned)t->exit_status);console_write("\n");
        }
        forget_task(t);
    }
    /* Exit must release task descriptors BEFORE clearing the active task.
     * A yielding/blocked task keeps its own IO table for its next run. */
    posix_task_activate(0);
}
/* Complete a sleeping wait only after the child's resources were released.
 * User memory is written later under the parent's own CR3. */
static void wake_waiters(void) {
    for(unsigned i=0;i<task_count;i++) {
        struct user_task *t=tasks[i];
        if(!t)continue;
        if(!t->used)continue;
        if(t->timer_ticks)timer_update(t,interrupt_ticks());
        if(process_state_of(t->pid)!=PROCESS_BLOCKED)continue;
        int sig=signal_ready(&t->signals);
        if(t->reason==WAIT_VFORK && sig!=SIGKILL)continue;
        if(sig && signal_stop(sig) && !t->signals.actions[sig].handler) {
            t->signals.pending&=~(1ULL<<sig);
            process_stop(t->pid,sig);
            notify_parent(t->pid,true);
            continue;
        }
        if(process_is_stopped(t->pid))continue;
        if(t->reason==WAIT_FIFO) {
            if(!posix_fifo_pending(t->pid,t->opening_fd)) {
                t->regs.rax=(uint64_t)t->opening_fd;
                (void)process_wake(t->pid);
                continue;
            }
            if(!sig)continue;
            /* Roll back the unpublished descriptor before EINTR or retry. */
            posix_fifo_cancel(t->pid,t->opening_fd);
        }
        if(t->reason==WAIT_SET) {
            int waited=take_waited_signal(t);
            if(waited || sig) {
                t->regs.rax=waited?(uint64_t)waited:(uint64_t)-4;
                (void)process_wake(t->pid);
            }
            continue;
        }
        if(t->reason==WAIT_PIPE_WRITE) {
            /* A large vector has already made progress. Its tail does not
             * inherit the atomic-write threshold of a fresh writev. */
            uint64_t needed=t->regs.rax==KILONS_SYS_WRITEV?1:t->io_total-t->pipe_written;
            if(sig || !posix_io_should_wait(t->pid,t->regs.rdi,true,needed))
                (void)process_wake(t->pid);
            continue;
        }
        if(t->reason==WAIT_POLL) {
            int result=sig?-4:poll_result(t,t->regs.rdi);
            if(result!=-11) {
                if(!sig)signal_cancel_suspend(&t->signals);
                t->regs.rax=(uint64_t)(int64_t)result;
                (void)process_wake(t->pid);
            }
            continue;
        }
        if(t->reason==WAIT_TIMER) {
            uint64_t sec,nsec;
            elapsed_time(t,&sec,&nsec);
            if(sec<t->sleep_sec || (sec==t->sleep_sec && nsec<t->sleep_nsec)) {
                if(!sig)continue;
                uint64_t remaining[2]={t->sleep_sec-sec,t->sleep_nsec};
                if(remaining[1]<nsec){remaining[0]--;remaining[1]+=1000000000;}
                remaining[1]-=nsec;
                t->regs.rax=(uint64_t)-4;
                if(t->sleep_remaining && !vm_space_copyout(&t->space,t->sleep_remaining,
                                                            remaining,sizeof remaining))
                    t->regs.rax=(uint64_t)-14;
            }
            (void)process_wake(t->pid);
            continue;
        }
        if(t->reason==3) {
            int status=0;
            int result=process_wait_events(t->pid,t->wait_child,t->wait_group,&status,
                                           t->wait_peek,&t->wait_uid,t->wait_events);
            if(result) {
                t->regs.rax=(uint64_t)(int64_t)result;
                if(result>0 && t->wait_user_status) {
                    t->wait_status=status;
                    t->wait_write_pending=true;
                }
                (void)process_wake(t->pid);
                continue;
            }
        }
        if(sig) {
            if(t->reason==WAIT_IO)posix_cancel_input(t->pid);
            if(t->reason==WAIT_RECORD_LOCK)record_cancel_wait(t->pid);
            bool restart=(t->signals.actions[sig].flags&SA_RESTART)!=0;
            if(t->reason!=WAIT_SIGNAL && t->reason!=WAIT_VFORK) {
                if(restart && t->reason!=WAIT_IO)t->regs.rip-=2;
                if(!restart) {
                    if(t->reason==WAIT_IO)t->regs.rip+=2;
                    t->regs.rax=(uint64_t)-4;
                }
            }
            (void)process_wake(t->pid);
            continue;
        }
        if(t->reason==WAIT_SIGNAL)continue;
        if(t->reason==WAIT_RECORD_LOCK) {
            int rc=record_resume(t->pid);
            if(rc!=-11) {
                t->regs.rax=(uint64_t)(int64_t)rc;
                (void)process_wake(t->pid);
            }
            continue;
        }
        if(t->reason==WAIT_IO){
            if(!posix_io_should_wait(t->pid,t->regs.rdi,t->io_writing,t->io_total))
                (void)process_wake(t->pid);
            continue;
        }

    }
}
void ring3_boot(void) {
    fpu_init(&initial_fpu);
    if(!vm_user_init()) {console_write("kilons: user VM unavailable\n");goto fail;}

    if(KILONS_DIAGNOSTIC) {
        if(!vm_space_selftest()) {console_write("kilons: independent CR3 selftest FAIL\n");goto fail;}
        console_write("kilons: independent CR3 mappings selftest PASS\n");
    }
    int init=start_init();
    if(init<1) {console_write("kilons: cannot start /sbin/init\n");goto fail;}
    init_pid=(uint32_t)init;
    process_set_reaper(init_pid);
    console_write("kilons: started /sbin/init\n");
    unsigned cursor=0;
    for(;;) {
        bool ran=false;
        for(unsigned step=0;step<task_count;step++) {
            unsigned id=(cursor+step)%task_count;
            struct user_task *t=tasks[id];
            if(!t)continue;
            if(t->used && process_state_of(t->pid)==PROCESS_READY && !process_is_stopped(t->pid)) {
                run_task(t);wake_waiters();
                cursor=task_count?(id+1)%task_count:0;
                ran=true;
                break;
            }
        }
        /* A successful PID 1 exit is an explicit console shutdown.
         * Sleeping or stopped background jobs must not delay ACPI S5. */
        if(init_completed)break;
        if(!ran) {
            if(!process_live_count())break;
            /* Guest boot fix: do not switch kernel worker contexts while
             * the Ring 3 dispatcher owns the launcher's saved stack. */
            /* Poll the controller while idle as well. Firmware interrupt
             * routing may leave IRQ1 unavailable after bootloader handoff.
             * HLT would prevent the dispatcher from seeing queued input. */
            keyboard_service();
            interrupt_poll_timer();
            __asm__ volatile("sti;pause" ::: "memory");
            wake_waiters();
        }
    }
    if(init_completed){
        /* Flush shared mappings for any tasks left behind by init before
         * closing the filesystem. A failed write must leave it dirty. */
        for(unsigned i=0;i<task_count;i++)if(tasks[i] &&
            mapped_sync_range(tasks[i],0,VM_ANON_PAGES)<0) {
            console_write("kilons: ERROR mapped file sync failed; shutdown halted\n");
            goto fail;
        }
        if(vfs_shutdown()<0) {
            console_write("kilons: ERROR filesystem sync failed; shutdown halted\n");
            goto fail;
        }
        (void)power_shutdown();
        console_write("kilons: firmware did not power off; halting\n");
    }
    console_write("kilons: init exited; no privileged shell fallback\n");
fail:
    for(;;)__asm__ volatile("cli;hlt");
}
