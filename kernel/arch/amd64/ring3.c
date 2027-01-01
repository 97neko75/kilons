#include <kilons/checked.h>
#include <kilons/smp.h>
#include <kilons/smp_topology.h>
#include <kilons/ac97.h>
#include <kilons/virtio_gpu.h>
#include <stdint.h>
#include <kilons/keyboard.h>
#include "../../../include/local_socket.h"
#include <kilons/usb_host.h>
#include "../../../include/socket_message.h"
#include <stdbool.h>
#include <stddef.h>
#include <kilons/heap.h>
#include <kilons/memory.h>
#include "../../../include/memory_abi.h"
#include "../../../include/smp_abi.h"
#include <kilons/vm.h>
#include <kilons/tss.h>
#include <kilons/console.h>
#include <kilons/posix.h>
#include <kilons/record_lock.h>
#include <kilons/process.h>
#include <kilons/user_signal.h>
#include <kilons/interrupt.h>
#include <kilons/file_time.h>
#include <kilons/net.h>
#include <kilons/vfs.h>
#include <kilons/ring3.h>
#include <kilons/power.h>
#include <kilons/boot_module.h>
#include "../../../include/tls_abi.h"
#include "../../../include/unwind_abi.h"
#include "../../../include/net_control.h"
#include "../../../include/pthread_mutex_abi.h"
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
struct mapped_file_cache_page { uint64_t pa,device,inode,offset;unsigned id,next;bool used; };
static unsigned char mapping_io_page[PAGE];
static struct mapped_file_cache_page mapped_file_cache[MAPPED_FILE_CACHE_SLOTS];
static unsigned mapped_cache_entries;
#define MAPPED_CACHE_BUCKETS (MAPPED_FILE_CACHE_SLOTS*2U)
static unsigned mapped_cache_buckets[MAPPED_CACHE_BUCKETS];
/* Bucket links are one-based slot numbers. */
static unsigned mapped_cache_bucket(unsigned device,uint64_t inode,uint64_t offset) {
    uint64_t x=inode ^ ((offset/PAGE)*UINT64_C(0x9e3779b97f4a7c15)) ^
               ((uint64_t)device<<32);
    x^=x>>33;x*=UINT64_C(0xff51afd7ed558ccd);x^=x>>33;
    return (unsigned)x&(MAPPED_CACHE_BUCKETS-1U);
}
static struct mapped_file_cache_page *mapped_cache_find(unsigned device,uint64_t inode,uint64_t offset) {
    unsigned bucket=mapped_cache_bucket(device,inode,offset);
    for(unsigned i=mapped_cache_buckets[bucket];i;i=mapped_file_cache[i-1].next) {
        struct mapped_file_cache_page *entry=&mapped_file_cache[i-1];
        if(entry->device==device && entry->inode==inode && entry->offset==offset)return entry;
    }
    return NULL;
}
static void mapped_cache_remove(struct mapped_file_cache_page *entry) {
    unsigned bucket=mapped_cache_bucket((unsigned)entry->device,entry->inode,entry->offset);
    unsigned *link=&mapped_cache_buckets[bucket];
    while(*link && &mapped_file_cache[*link-1]!=entry)link=&mapped_file_cache[*link-1].next;
    if(*link) {
        *link=entry->next;*entry=(struct mapped_file_cache_page){0};mapped_cache_entries--;
    }
}
static bool init_completed;
static uint32_t next_pid=1,init_pid;
struct ehdr { unsigned char ident[16];uint16_t type,machine;uint32_t version;uint64_t entry,phoff,shoff;uint32_t flags;uint16_t ehsize,phentsize,phnum,shentsize,shnum,shstrndx; } __attribute__((packed));
struct phdr {uint32_t type,flags;uint64_t offset,vaddr,paddr,filesz,memsz,align;} __attribute__((packed));
struct fpu_signal_frame {
    struct fpu_state state;
    struct fpu_signal_frame *previous;
};
static struct fpu_state initial_fpu;
/* Address-space ownership is shared by threads. Fork creates a new owner. */
struct task_memory {
    unsigned refs;
    struct vm_space space;
    struct mapped_file_page mapped_files[VM_ANON_PAGES];
    unsigned char *tls_image;
    uint64_t tls_filesz,tls_size,tls_align,tls_vaddr;
    uint64_t tls_offsets[KILONS_TLS_MODULES];
    unsigned tls_count;
    uint64_t init_list,fini_list,phdr,phnum,entry,interp_base,unwind,unwind_count,elf_images;
};
struct robust_mutex_node { uint64_t address; struct robust_mutex_node *next; };
struct user_task {
    struct robust_mutex_node *robust_mutexes;
    unsigned futex_id;
    uint64_t futex_pa, futex_key;
    uint32_t pid;
    unsigned slice_ticks,slice_limit;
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
    bool wait_signal_timed;
    uint64_t wait_signal_info;
    struct user_signals signals;
    struct task_memory *memory;
    uint64_t fs_base,thread_stack,thread_stack_pages,thread_tls,thread_tls_pages,thread_value;
    uint64_t clear_tid_address;
    uint64_t musl_robust_list;
    bool thread_parked;
    bool cancel_pending,cancel_disabled,cancel_async,cancel_point;
    uint64_t cancel_entry;
    bool dns_pending,dns_ipv6,dns_ptr;
    int dns_handle;
    uint64_t dns_result_address;
    size_t dns_result_size;
    bool echo_pending,echo_ipv6;
    int echo_handle;
    uint64_t echo_result_address;
    struct user_context regs;
    struct fpu_state fpu;
    struct fpu_signal_frame *fpu_signals;
    uint8_t supervisor_stack[32768] __attribute__((aligned(16)));
};
static struct user_task **tasks;
static unsigned task_count,task_capacity;
static struct user_task *cpu_tasks[SMP_MAX_CPUS];
static bool shutting_down;
#define current_task (cpu_tasks[smp_cpu_index()])
static bool task_in_use_elsewhere(struct user_task *t) {
    for(unsigned i=0;i<SMP_MAX_CPUS;i++)
        if(cpu_tasks[i] && cpu_tasks[i]->memory==t->memory)return true;
    return false;
}
static int mapped_sync_page(struct user_task *,unsigned);
static int mapped_sync_range(struct user_task *,unsigned,unsigned);
static void mapped_release_range(struct user_task *,unsigned,unsigned);
static void mapped_cache_prune(void);
static void zero_bytes(void *memory,size_t length) {
    unsigned char *p=memory;
    while(length--)*p++=0;
}
static struct task_memory *memory_create(void) {
    struct task_memory *memory=kmalloc(sizeof *memory);
    if(!memory)return NULL;
    zero_bytes(memory,sizeof *memory);
    memory->refs=1;
    memory->tls_align=16;
    return memory;
}
/* The kernel runs with no TLS accesses. Only user FS is changed here. */
static void user_fs_set(uint64_t base) {
    __asm__ volatile("wrmsr" :: "c"(0xc0000100U),"a"((uint32_t)base),
                     "d"((uint32_t)(base>>32)) : "memory");
}
static bool thread_tls_allocate(struct task_memory *memory,uint64_t *base,
                                uint64_t *pages,uint64_t *fs) {
    uint64_t align=memory->tls_align;
    if(!align)align=1;
    if(align>PAGE || (align&(align-1)) || memory->tls_size>1024U*1024U)return false;
    uint64_t span=(memory->tls_size+align-1)&~(align-1);
    uint64_t tcb_align=align<16?16:align;
    uint64_t dtv_bytes=(memory->tls_count+1U)*sizeof(uint64_t);
    uint64_t offset=(dtv_bytes+span+tcb_align-1)&~(tcb_align-1);
    unsigned count=(unsigned)((offset+4096+PAGE-1)/PAGE);
    uint64_t address=vm_space_anonymous(&memory->space,count);
    if(!address)return false;
    uint64_t self=address+offset;
    uint64_t dtv[KILONS_TLS_MODULES+1]={0};
    dtv[0]=memory->tls_count;
    for(unsigned i=0;i<memory->tls_count;i++)dtv[i+1]=self-memory->tls_offsets[i];
    if((memory->tls_filesz && !vm_space_copyout(&memory->space,address+offset-span,memory->tls_image,
                                               (size_t)memory->tls_filesz)) ||
       !vm_space_copyout(&memory->space,address,dtv,(memory->tls_count+1U)*sizeof(uint64_t)) ||
       !vm_space_copyout(&memory->space,self,&self,sizeof self) ||
       !vm_space_copyout(&memory->space,self+8,&address,sizeof address)) {
        (void)vm_space_unmap_anonymous(&memory->space,address,count);
        return false;
    }
    *base=address;*pages=count;*fs=address+offset;
    return true;
}
static bool grow_task_table(void) {
    unsigned next=task_capacity?task_capacity*2U:8U;
    size_t bytes;
    if(next<task_capacity || kilons_mul_size((size_t)next,sizeof(*tasks),&bytes))return false;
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
        struct mapped_file_page page=src->memory->mapped_files[i];
        if(!page.backend)continue;
        if(vfs_retain(page.backend)<0) {
            mapped_release_range(dst,0,i);
            dst->memory->mapped_files[i]=(struct mapped_file_page){0};
            return -24;
        }
        dst->memory->mapped_files[i]=page;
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
#include "elf_dynamic.inc"
static bool load_elf(struct task_memory *memory,int fd,size_t len,uint64_t *entry) {
    struct vm_space *space=&memory->space;
    static struct ehdr header;
    static struct phdr ph[16];
    static uint8_t used[VM_IMAGE_PAGES],writable[VM_IMAGE_PAGES],executable_page[VM_IMAGE_PAGES];
    if(len<sizeof header || vfs_exec_read_at(fd,0,&header,sizeof header)!=(int)sizeof header)return false;
    const struct ehdr *h=&header;
    if(h->type==3)return elf_load_dynamic(memory,fd,len,entry);
    if(h->ident[0]!=127 || h->ident[1]!='E' || h->ident[2]!='L' || h->ident[3]!='F' ||
       h->ident[4]!=2 || h->ident[5]!=1 || h->ident[6]!=1 || h->type!=2 ||
       h->machine!=62 || h->version!=1 || h->ehsize!=sizeof *h ||
       h->phentsize!=sizeof(struct phdr) || !h->phnum || h->phnum>16 ||
       h->phoff>len || (uint64_t)h->phnum*sizeof(struct phdr)>len-h->phoff)return false;
    size_t phbytes=h->phnum*sizeof(struct phdr);
    if(vfs_exec_read_at(fd,h->phoff,ph,phbytes)!=(int)phbytes)return false;
    for(unsigned i=0;i<h->phnum;i++)
        if(ph[i].type==2)return elf_load_dynamic(memory,fd,len,entry);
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
    /* PT_TLS describes the initial AMD64 variant-II template. Validate it
     * against a readable PT_LOAD and the same file bytes before publishing. */
    const struct phdr *tls=NULL;
    for(unsigned i=0;i<h->phnum;i++)if(ph[i].type==7) {
        const struct phdr *seg=&ph[i];
        if(tls || seg->filesz>seg->memsz || seg->memsz>1024U*1024U ||
           (seg->filesz && (seg->offset>len || seg->filesz>len-seg->offset)) ||
           seg->align>PAGE || (seg->align && (seg->align&(seg->align-1))))return false;
        /* TLS zero-fill is per-thread storage and need not be covered by a
         * PT_LOAD. Only the initialized template must be file-backed. */
        bool contained=!seg->filesz;
        for(unsigned j=0;j<h->phnum;j++) {
            const struct phdr *load=&ph[j];
            if(load->type!=1 || !(load->flags&4) || seg->vaddr<load->vaddr)continue;
            uint64_t delta=seg->vaddr-load->vaddr;
            if(delta<=load->filesz && seg->filesz<=load->filesz-delta &&
               seg->offset==load->offset+delta)contained=true;
        }
        if(!contained)return false;
        tls=seg;
    }
    if(tls) {
        memory->tls_size=tls->memsz;
        memory->tls_filesz=tls->filesz;
        memory->tls_vaddr=tls->vaddr;
        memory->tls_align=tls->align?tls->align:1;
        if(tls->memsz) {
            memory->tls_count=1;
            memory->tls_offsets[0]=(tls->memsz+memory->tls_align-1)&~(memory->tls_align-1);
        }
        if(tls->filesz) {
            memory->tls_image=kmalloc((size_t)tls->filesz);
            if(!memory->tls_image ||
               vfs_exec_read_at(fd,tls->offset,memory->tls_image,(size_t)tls->filesz)!=(int)tls->filesz)
                return false;
        }
    }
    if(KILONS_DIAGNOSTIC && len>8U*1024U*1024U)console_write("kilons: large ELF mapping\n");
    if(!vm_space_load_image(space,used,writable,executable_page))return false;
    if(KILONS_DIAGNOSTIC && len>8U*1024U*1024U)console_write("kilons: large ELF loading\n");
    /* Reading a page at a time repeatedly validates the inode's indirect
     * trees. Batch file I/O, then scatter into the already-owned frames.
     * The buffer is private to this serialized ELF loader. */
    const size_t batch_size=64U*1024U;
    uint8_t *batch=kmalloc(batch_size);
    if(!batch)return false;
    bool copied=true;
    for(unsigned i=0;i<h->phnum && copied;i++) {
        const struct phdr *seg=&ph[i];if(seg->type!=1)continue;
        uint64_t done=0;
        while(done<seg->filesz) {
            size_t chunk=batch_size;
            if(chunk>seg->filesz-done)chunk=(size_t)(seg->filesz-done);
            if(vfs_exec_read_at(fd,seg->offset+done,batch,chunk)!=(int)chunk) {
                copied=false;break;
            }
            size_t pos=0;
            while(pos<chunk) {
                uint64_t off=seg->vaddr+done+pos-VM_USER_BASE;
                unsigned page=(unsigned)(off/PAGE),within=(unsigned)(off%PAGE);
                size_t count=PAGE-within;if(count>chunk-pos)count=chunk-pos;
                uint8_t *dst=memory_phys_ptr(space->owned[page]);
                if(!dst){copied=false;break;}
                for(size_t n=0;n<count;n++)dst[within+n]=batch[pos+n];
                pos+=count;
            }
            done+=chunk;
        }
    }
    kfree(batch);
    if(KILONS_DIAGNOSTIC && len>8U*1024U*1024U)console_write("kilons: large ELF copied\n");
    if(!copied)return false;
    uint64_t phaddr=vm_space_anonymous(space,1);
    uint64_t catalog=phaddr+((phbytes+7)&~(size_t)7);
    struct kilons_elf_image image={.phdr=phaddr,.phnum=h->phnum,.tls_id=memory->tls_count?1:0};
    const char name[]="/proc/self/exe";
    for(unsigned i=0;i<sizeof name;i++)image.name[i]=name[i];
    uint64_t count=1;
    if(!phaddr || !vm_space_copyout(space,phaddr,ph,phbytes) ||
       !vm_space_copyout(space,catalog,&count,sizeof count) ||
       !vm_space_copyout(space,catalog+sizeof count,&image,sizeof image) ||
       !vm_space_protect_anonymous(space,phaddr,1,false))return false;
    memory->phdr=phaddr;memory->phnum=h->phnum;memory->entry=h->entry;
    memory->elf_images=catalog;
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
static int load_program(struct task_memory *memory,const char *path,int backend,uint64_t *entry,struct vfs_info *executable) {
    struct vm_space *space=&memory->space;
    if(path) {
        backend=vfs_open(path,VFS_READ|VFS_EXEC,0);
        if(backend<0)return -vfs_errno();
    }
    struct vfs_info info;
    int rc=vfs_fstat(backend,&info);
    if(rc<0){if(path)(void)vfs_close(backend);return -vfs_errno();}
    bool loaded=load_elf(memory,backend,info.size,entry);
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
enum { WAIT_IO = 4, WAIT_VFORK, WAIT_RECORD_LOCK, WAIT_SIGNAL, WAIT_TIMER,
       WAIT_PIPE_WRITE, WAIT_POLL, WAIT_SET, WAIT_FIFO, WAIT_JOIN, WAIT_PARKED,
       WAIT_THREAD_EXIT, WAIT_FUTEX, WAIT_DNS, WAIT_FUTEX_TIMED, WAIT_ECHO };
static void futex_unpin(struct user_task *t) {
    if(t->futex_id) {
        (void)vm_shared_cache_release(t->futex_id,t->futex_pa);
        t->futex_id=0;t->futex_pa=0;
    }
}
static void futex_wake_key(struct user_task *self,bool shared,uint64_t key,unsigned count) {
    for(unsigned i=0;i<task_count && count;i++) {
        struct user_task *other=tasks[i];
        if(!other || !other->used ||
           (other->reason!=WAIT_FUTEX && other->reason!=WAIT_FUTEX_TIMED) ||
           !!other->futex_id!=shared || other->futex_key!=key ||
           (!shared && other->memory!=self->memory))continue;
        if(process_wake(other->pid)){other->regs.rax=0;count--;}
    }
}
/* A musl robust list contains a head, a signed offset to the lock word,
 * and a pending operation. All pointers are validated in the exiting VM. */
static void musl_robust_release(struct user_task *t,uint64_t node,int64_t offset)
{
    struct vm_space *vm=&t->memory->space;
    uint64_t addr;
    if(offset<0) {
        if(node<(uint64_t)(-(offset+1))+1)return;
        addr=node-(uint64_t)(-(offset+1))-1;
    } else {
        if(node>UINT64_MAX-(uint64_t)offset)return;
        addr=node+(uint64_t)offset;
    }
    uint32_t word;
    if((addr&3) || !vm_space_copyin(vm,&word,addr,sizeof word) ||
       (word&0x3fffffffU)!=t->pid)return;
    uint32_t next=(word&0x80000000U)|0x40000000U;
    if(!vm_space_copyout(vm,addr,&next,sizeof next))return;
    futex_wake_key(t,false,addr,UINT32_MAX);
    unsigned id=0;uint64_t pa=0;
    if(vm_space_futex_pin(vm,addr,&id,&pa)) {
        futex_wake_key(t,true,((uint64_t)id<<12)|(addr&4095U),UINT32_MAX);
        (void)vm_shared_cache_release(id,pa);
    }
}
static void musl_robust_exit(struct user_task *t)
{
    if(!t->musl_robust_list || !t->memory)return;
    struct {uint64_t head;int64_t offset;uint64_t pending;} list;
    struct vm_space *vm=&t->memory->space;
    uint64_t address=t->musl_robust_list;
    t->musl_robust_list=0;
    if(!vm_space_copyin(vm,&list,address,sizeof list))return;
    if(list.offset < -4096 || list.offset > 4096)return;
    uint64_t node=list.head;
    for(unsigned i=0;i<2048 && node && node!=address;i++) {
        uint64_t next;
        if(!vm_space_copyin(vm,&next,node,sizeof next))break;
        if(node!=list.pending)musl_robust_release(t,node,list.offset);
        if(next==node)break;
        node=next;
    }
    if(list.pending && list.pending!=address)musl_robust_release(t,list.pending,list.offset);
}
static void robust_owner_died(struct user_task *t) {
    musl_robust_exit(t);
    while(t->robust_mutexes) {
        struct robust_mutex_node *node=t->robust_mutexes;
        t->robust_mutexes=node->next;
        struct kilons_mutex_layout m;
        uint64_t addr=node->address;
        struct vm_space *vm=&t->memory->space;
        if(vm_space_copyin(vm,&m,addr,sizeof m) && m.robust && m.owner==t->pid) {
            /* Publish the recovery state before releasing the owner word. */
            int32_t recovery=1;
            uint32_t zero=0;
            (void)vm_space_copyout(vm,addr+offsetof(struct kilons_mutex_layout,recovery),&recovery,sizeof recovery);
            (void)vm_space_copyout(vm,addr+offsetof(struct kilons_mutex_layout,depth),&zero,sizeof zero);
            (void)vm_space_copyout(vm,addr+offsetof(struct kilons_mutex_layout,state),&zero,sizeof zero);
            (void)vm_space_copyout(vm,addr+offsetof(struct kilons_mutex_layout,owner),&zero,sizeof zero);
            uint64_t key=addr+offsetof(struct kilons_mutex_layout,owner);
            unsigned id=0;uint64_t pa=0;
            if(m.shared && vm_space_futex_pin(vm,key,&id,&pa)) {
                futex_wake_key(t,true,((uint64_t)id<<12)|(key&4095U),UINT32_MAX);
                (void)vm_shared_cache_release(id,pa);
            } else if(!m.shared)futex_wake_key(t,false,key,UINT32_MAX);
        }
        (void)kfree(node);
    }
}
static void forget_task(struct user_task *t) {
    if(!t)return;
    if(t->memory){robust_owner_died(t);futex_unpin(t);}
    if(t->dns_pending)net_dns_cancel(t->dns_handle);
    if(t->echo_pending){if(t->echo_ipv6)net6_echo_cancel(t->echo_handle);else net_echo_cancel(t->echo_handle);}
    discard_fpu_signals(t);
    if(t->memory && --t->memory->refs==0) {
        mapped_release_all(t);
        if(t->memory->space.pml4)vm_space_destroy(&t->memory->space);
        if(t->memory->tls_image)(void)kfree(t->memory->tls_image);
        (void)kfree(t->memory);
    }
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
static bool image_stack(const struct exec_args *args,struct task_memory *memory,uint64_t *rsp) {
    struct exec_aux aux[20];
    unsigned n=0;
    /* Publish an immutable initial TLS template and module offsets to libc.
     * The kernel copy is private and is released with task_memory. */
    bool tls_modules=memory->tls_count>1 || (memory->tls_count && !memory->tls_vaddr);
    if(tls_modules) {
        uint64_t header=(memory->tls_count*8U+15U)&~15ULL;
        uint64_t bytes=header+memory->tls_size;
        unsigned pages=(unsigned)((bytes+PAGE-1)/PAGE);
        uint64_t data=vm_space_anonymous(&memory->space,pages);
        if(!data || !vm_space_copyout(&memory->space,data,memory->tls_offsets,memory->tls_count*8U) ||
           !vm_space_copyout(&memory->space,data+header,memory->tls_image,memory->tls_size))return false;
        aux[n++]=(struct exec_aux){0x6b07,data};
        aux[n++]=(struct exec_aux){0x6b08,memory->tls_count};
        aux[n++]=(struct exec_aux){0x6b05,data+header};
    }
    if(memory->phdr) {
        aux[n++]=(struct exec_aux){3,memory->phdr}; /* AT_PHDR */
        aux[n++]=(struct exec_aux){4,sizeof(struct phdr)}; /* AT_PHENT */
        aux[n++]=(struct exec_aux){5,memory->phnum}; /* AT_PHNUM */
        aux[n++]=(struct exec_aux){9,memory->entry}; /* AT_ENTRY */
        if(memory->interp_base)aux[n++]=(struct exec_aux){7,memory->interp_base}; /* AT_BASE */
    }
    if(memory->unwind) {
        aux[n++]=(struct exec_aux){0x6b09,memory->unwind};
        aux[n++]=(struct exec_aux){0x6b0a,memory->unwind_count};
    }
    if(memory->elf_images)aux[n++]=(struct exec_aux){0x6b0b,memory->elf_images};
    aux[n++]=(struct exec_aux){6,PAGE}; /* AT_PAGESZ */
    aux[n++]=(struct exec_aux){0x6b03,memory->tls_size};
    aux[n++]=(struct exec_aux){0x6b04,memory->tls_align};
    if(!tls_modules)aux[n++]=(struct exec_aux){0x6b05,memory->tls_vaddr};
    aux[n++]=(struct exec_aux){0x6b06,memory->tls_filesz};
    if(memory->init_list)aux[n++]=(struct exec_aux){KILONS_AT_INIT,memory->init_list};
    if(memory->fini_list)aux[n++]=(struct exec_aux){KILONS_AT_FINI,memory->fini_list};
    return exec_args_stack_aux(args,&memory->space,STACK_TOP,rsp,aux,n);
}
static int setup_task(struct user_task *t,const char *path) {
    t->fpu=initial_fpu;
    t->regs=(struct user_context){0};
    t->memory=memory_create();
    if(!t->memory)return -12;
    if(!vm_space_create(&t->memory->space))return -12;
    uint64_t entry=0;
    int result=load_program(t->memory,path,-1,&entry,NULL);
    if(result<0) {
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
    static const struct exec_args installer={
        .argc=2,.count=3,.used=sizeof("/sbin/init")+sizeof("--installer")+sizeof("PATH=/bin"),
        .text="/sbin/init\0--installer\0PATH=/bin"
    };
    const struct exec_args *initial=boot_module_installer_requested()?&installer:
        boot_module_desktop_requested()?&desktop:&normal;
    if(!image_stack(initial,t->memory,&t->regs.rsp)){
        return -12;
    }
    if(!thread_tls_allocate(t->memory,&t->thread_tls,&t->thread_tls_pages,&t->fs_base))
        return -12;
    return 0;
}
static int start_init(void) {
    struct user_task *t=free_task();if(!t)return -11;
    uint32_t pid=allocate_pid();
    if(!pid){forget_task(t);return -11;}
    int rc=setup_task(t,"/sbin/init");
    if(rc<0) {forget_task(t);return rc;}
    if(!process_create_child(pid,0)) {
        forget_task(t);return -11;
    }
    process_set_name(pid,"/sbin/init");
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
    t->memory=memory_create();
    if(!t->memory){forget_task(t);return -12;}
    if(!vm_space_clone(&t->memory->space,&current_task->memory->space)) {forget_task(t);return -12;}
    t->memory->tls_size=current_task->memory->tls_size;
    t->memory->tls_filesz=current_task->memory->tls_filesz;
    t->memory->tls_vaddr=current_task->memory->tls_vaddr;
    t->memory->tls_align=current_task->memory->tls_align;
    t->memory->tls_count=current_task->memory->tls_count;
    t->memory->init_list=current_task->memory->init_list;
    t->memory->fini_list=current_task->memory->fini_list;
    t->memory->phdr=current_task->memory->phdr;
    t->memory->phnum=current_task->memory->phnum;
    t->memory->entry=current_task->memory->entry;
    t->memory->interp_base=current_task->memory->interp_base;
    t->memory->unwind=current_task->memory->unwind;
    t->memory->unwind_count=current_task->memory->unwind_count;
    t->memory->elf_images=current_task->memory->elf_images;
    for(unsigned i=0;i<t->memory->tls_count;i++)
        t->memory->tls_offsets[i]=current_task->memory->tls_offsets[i];
    if(t->memory->tls_filesz) {
        t->memory->tls_image=kmalloc((size_t)t->memory->tls_filesz);
        if(!t->memory->tls_image){forget_task(t);return -12;}
        for(uint64_t i=0;i<t->memory->tls_filesz;i++)
            t->memory->tls_image[i]=current_task->memory->tls_image[i];
    }
    if(mapped_clone(t,current_task)<0) {forget_task(t);return -24;}
    uint32_t parent=process_thread_group(current_task->pid);
    if(!process_create_child(pid,parent)) {
        forget_task(t);return -11;
    }
    if(!posix_task_clone(parent,pid)) {
        (void)process_abort(pid);forget_task(t);return -24;
    }
    /* Only live handler frames need to survive a fork inside a handler. */
    struct user_signals *dst=&t->signals,*src=&current_task->signals;
    for(unsigned i=0;i<32;i++) {
        dst->actions[i]=src->actions[i];
        dst->restorers[i]=src->restorers[i];
    }
    dst->mask=src->mask;
    dst->pending=0;dst->queued=0;
    dst->suspended=false;
    dst->suspend_mask=src->suspend_mask;
    dst->depth=src->depth;
    for(unsigned i=0;i<src->depth;i++)dst->frames[i]=src->frames[i];
    t->pid=pid;t->regs=*parent_context;t->regs.rax=0;
    t->fs_base=current_task->fs_base;
    t->reason=0;t->exit_status=255;t->started=true;
    t->wait_child=0;t->wait_user_status=0;t->wait_write_pending=false;
    t->used=true;
    return (int)pid;
}
/* A vfork parent resumes after image replacement or child termination.
 * It still owns the right to reap the child through waitpid. */

static void release_vfork_parent(uint32_t child) {
    for(unsigned i=0;i<task_count;i++) {
        struct user_task *parent=tasks[i];
        if(!parent)continue;
        if(parent->used && parent->reason==WAIT_VFORK && parent->wait_child==(int)child)
            (void)process_wake(parent->pid);
    }
}
/* Called only from the leader's syscall or after leaving user mode. */
static void discard_sibling_tasks(struct user_task *self,uint32_t group) {
    for(unsigned i=0;i<task_count;i++) {
        struct user_task *t=tasks[i];
        if(!t || t==self || !t->used || process_thread_group(t->pid)!=group)continue;
        process_thread_discard(t->pid);
        forget_task(t);
    }
    process_thread_discard_group(group);
}
static void discard_empty_memory(struct task_memory *memory) {
    if(!memory)return;
    if(memory->space.pml4)vm_space_destroy(&memory->space);
    if(memory->tls_image)(void)kfree(memory->tls_image);
    (void)kfree(memory);
}
static int replace_image(int backend,uint64_t argv,uint64_t envp,
                         const char *interpreter,const char *option,const char *script) {
    /* ELF loading and argument staging run in the serialized dispatcher. */
    uint32_t group=process_thread_group(current_task->pid);
    if(!group)return -3;
    static struct exec_args args;
    int rc=exec_args_read(&args,&current_task->memory->space,argv,envp);
    if(rc<0)return rc;
    if(interpreter && (rc=exec_args_script(&args,interpreter,option,script))<0)return rc;
    struct task_memory *replacement=memory_create();
    if(!replacement)return -12;
    if(!vm_space_create(&replacement->space)){discard_empty_memory(replacement);return -12;}
    uint64_t entry=0;
    struct vfs_info executable={0};
    rc=load_program(replacement,NULL,backend,&entry,&executable);
    if(rc<0) {
        discard_empty_memory(replacement);return rc;
    }
    struct user_context regs={0};
    regs.rip=entry;regs.cs=0x2b;regs.ss=0x33;regs.flags=0x202;
    uint64_t tls=0,tls_pages=0,fs=0;
    if(!image_stack(&args,replacement,&regs.rsp) ||
       !thread_tls_allocate(replacement,&tls,&tls_pages,&fs)) {
        discard_empty_memory(replacement);return -12;
    }
    rc=mapped_sync_range(current_task,0,VM_ANON_PAGES);
    if(rc<0){discard_empty_memory(replacement);return rc;}
    /* exec from any thread retains the process ID and destroys the other
     * threads only after the new image has been fully staged. */
    if(!process_thread_exec(current_task->pid)) {
        discard_empty_memory(replacement);return -3;
    }
    robust_owner_died(current_task);
    struct task_memory *old=current_task->memory;
    for(unsigned i=0;i<task_count;i++) {
        struct user_task *other=tasks[i];
        if(other && other!=current_task && other->used && other->memory==old)
            forget_task(other);
    }
    current_task->pid=group;
    posix_task_activate(group);
    vm_space_activate(NULL);
    /* Release file mappings while their owner still refers to the old VM. */
    mapped_release_all(current_task);
    discard_empty_memory(old);
    mapped_cache_prune();
    current_task->memory=replacement;
    current_task->thread_tls=tls;current_task->thread_tls_pages=tls_pages;
    current_task->thread_stack=current_task->thread_stack_pages=0;
    current_task->fs_base=fs;current_task->thread_parked=false;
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
        if(!vm_space_copyin(&current_task->memory->space,&name[i],path+i,1))return -14;
        if(!name[i])break;
    }
    int fd=posix_open_exec(name);
    if(fd<0)return fd;
    /* A script names one absolute ELF interpreter. Stage the new image before
     * changing the process, just as for an ELF exec. */
    char header[256],interpreter[256],*option=NULL;
    int n=vfs_read(fd,header,sizeof header);
    if(n<0){int err=vfs_errno();vfs_close(fd);return -(err?err:5);}
    int execfd=fd,script= n>=2 && header[0]=='#' && header[1]=='!';
    if(script) {
        unsigned end=2;
        while(end<(unsigned)n && header[end]!='\n')end++;
        if(end==(unsigned)n){vfs_close(fd);return -8;}
        while(end>2 && (header[end-1]==' ' || header[end-1]=='\t' || header[end-1]=='\r'))end--;
        unsigned begin=2;
        while(begin<end && (header[begin]==' ' || header[begin]=='\t'))begin++;
        if(begin==end || header[begin]!='/'){vfs_close(fd);return -8;}
        unsigned i=0;
        while(begin<end && header[begin]!=' ' && header[begin]!='\t') {
            if(!header[begin]){vfs_close(fd);return -8;}
            interpreter[i++]=header[begin++];
        }
        interpreter[i]=0;
        while(begin<end && (header[begin]==' ' || header[begin]=='\t'))begin++;
        if(begin<end) {header[end]=0;option=header+begin;
            for(unsigned j=begin;j<end;j++)if(!header[j]){vfs_close(fd);return -8;}}
        execfd=posix_open_exec(interpreter);
        if(execfd<0){vfs_close(fd);return execfd;}
    } else if(vfs_seek(fd,0)<0) {
        int err=vfs_errno();vfs_close(fd);return -(err?err:5);
    }
    int rc=replace_image(execfd,argv,envp,script?interpreter:NULL,option,script?name:NULL);
    if(rc==0)process_set_name(process_thread_group(current_task->pid),name);
    if(execfd!=fd)(void)vfs_close(execfd);
    (void)vfs_close(fd);
    return rc;
}
/* Anonymous and file mappings use the bounded per-process mmap arena. */
struct mapped_file { int backend;uint64_t offset,size,saved,inode;unsigned device; };
static int mapped_sync_page(struct user_task *task,unsigned page) {
    if(!task || page>=VM_ANON_PAGES)return -22;
    struct mapped_file_page *mapping=&task->memory->mapped_files[page];
    if(!mapping->backend || !(mapping->flags&MAP_PAGE_SHARED) ||
       !(mapping->flags&MAP_PAGE_WRITABLE) || !mapping->length)return 0;
    /* A mapping may outlive a truncate. Never extend the file on sync. */
    struct vfs_info info;
    if(vfs_fstat(mapping->backend,&info)<0)return -vfs_errno();
    if(mapping->offset>=info.size)return 0;
    unsigned length=mapping->length;
    if(length>info.size-mapping->offset)length=(unsigned)(info.size-mapping->offset);
    if(!vm_space_mapping_read(&task->memory->space,ANON_BASE+(uint64_t)page*PAGE,
                              mapping_io_page,length))return -14;
    int64_t saved=vfs_offset(mapping->backend);
    if(saved<0)return (int)saved;
    if(mapping->offset>SIZE_MAX || vfs_seek(mapping->backend,(size_t)mapping->offset)<0)
        return mapping->offset>SIZE_MAX?-75:-vfs_errno();
    int result=0;
    size_t done=0;
    while(done<length) {
        int written=vfs_write(mapping->backend,mapping_io_page+done,length-done);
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
        struct mapped_file_page *mapping=&task->memory->mapped_files[first+i];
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
    unsigned char *start=dst;
    size_t length=rest;
    while(rest) {
        int n=vfs_read(file->backend,dst,rest);
        if(n<=0){error=n<0?-vfs_errno():-5;break;}
        dst=(unsigned char *)dst+n;
        rest-=(size_t)n;
    }
    if(vfs_seek(file->backend,file->saved)<0)return -vfs_errno();
    if(!error)ring3_shared_file_read(file->device,file->inode,pos,start,length);
    return error;
}
static void mapped_cache_prune(void) {
    for(unsigned i=0;i<MAPPED_FILE_CACHE_SLOTS;i++) {
        struct mapped_file_cache_page *entry=&mapped_file_cache[i];
        if(!entry->used)continue;
        unsigned refs=vm_shared_cache_references(entry->id,entry->pa);
        if(refs==1) {
            if(vm_shared_cache_release(entry->id,entry->pa)) {
                mapped_cache_remove(entry);
            }
        } else if(!refs) {
            mapped_cache_remove(entry);
        }
    }
}
static int mapped_cache_page(const struct mapped_file *file,unsigned page,
                             struct mapped_file_cache_page **result) {
    uint64_t offset=file->offset+(uint64_t)page*PAGE;
    struct mapped_file_cache_page *existing=mapped_cache_find(file->device,file->inode,offset);
    if(existing) {
        if(vm_shared_cache_references(existing->id,existing->pa)){*result=existing;return 0;}
        mapped_cache_remove(existing);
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
    unsigned bucket=mapped_cache_bucket(file->device,file->inode,offset);
    mapped_file_cache[slot]=(struct mapped_file_cache_page){
        .pa=pa,.device=file->device,.inode=file->inode,.offset=offset,
        .id=id,.next=mapped_cache_buckets[bucket],.used=true
    };
    mapped_cache_buckets[bucket]=slot+1;mapped_cache_entries++;
    *result=&mapped_file_cache[slot];
    return 0;
}
/* File-backed MAP_SHARED pages are authoritative while mapped. */
static void mapped_cache_copy(unsigned device,uint64_t inode,uint64_t offset,
                              void *data,uint64_t length,bool into_cache) {
    if(!mapped_cache_entries || !data || !length || offset>UINT64_MAX-length)return;
    unsigned char *bytes=data;
    while(length) {
        uint64_t base=offset&~(PAGE-1),within=offset-base,part=PAGE-within;
        if(part>length)part=length;
        struct mapped_file_cache_page *entry=mapped_cache_find(device,inode,base);
        if(entry) {
            unsigned char *page=memory_phys_ptr(entry->pa);
            if(page)for(uint64_t i=0;i<part;i++) {
                if(into_cache)page[within+i]=bytes[i];
                else bytes[i]=page[within+i];
            }
        }
        bytes+=part;offset+=part;length-=part;
    }
}
void ring3_shared_file_read(unsigned device,uint64_t inode,uint64_t offset,
                            void *data,uint64_t length) {
    mapped_cache_copy(device,inode,offset,data,length,false);
}
void ring3_shared_file_write(unsigned device,uint64_t inode,uint64_t offset,
                             const void *data,uint64_t length) {
    mapped_cache_copy(device,inode,offset,(void *)data,length,true);
}
void ring3_shared_file_truncate(unsigned device,uint64_t inode,uint64_t size) {
    if(!mapped_cache_entries)return;
    for(unsigned i=0;i<MAPPED_FILE_CACHE_SLOTS;i++) {
        struct mapped_file_cache_page *entry=&mapped_file_cache[i];
        if(!entry->used || entry->device!=device || entry->inode!=inode ||
           size>=entry->offset+PAGE)continue;
        unsigned char *dst=memory_phys_ptr(entry->pa);
        if(!dst)continue;
        uint64_t start=size>entry->offset?size-entry->offset:0;
        for(uint64_t j=start;j<PAGE;j++)dst[j]=0;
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
    int64_t mapped=(flags&ANONYMOUS) && mode==PRIVATE?
        vm_space_map_zero(&current_task->memory->space,pages,addr,flags&FIXED,prot):
        cached_shared?
        vm_space_map_shared_region(&current_task->memory->space,pages,addr,flags&FIXED,prot,
                                   shared_frames,shared_ids):
        vm_space_map_region(&current_task->memory->space,pages,addr,flags&FIXED,mode==SHARED,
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
            current_task->memory->mapped_files[first+i]=(struct mapped_file_page){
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
    if(!vm_space_unmap_anonymous(&current_task->memory->space,addr,pages))return -22;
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
        const struct mapped_file_page *mapping=&current_task->memory->mapped_files[first+i];
        if(mapping->backend && (mapping->flags&MAP_PAGE_SHARED) && !mapping->can_write)return -13;
    }
    int result=vm_space_anon_protection(&current_task->memory->space,addr,pages,(unsigned)prot);
    if(result==0 && (prot&2))for(unsigned i=0;i<pages;i++) {
        struct mapped_file_page *mapping=&current_task->memory->mapped_files[first+i];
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
    if(!vm_space_anon_range_mapped(&current_task->memory->space,addr,pages))return -12;
    return mapped_sync_range(current_task,first,pages);
}
int ring3_wait_status(uint32_t caller,int child,int *status) {
    int result=process_collect_selected(process_thread_group(caller),child,status);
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
        signal_discard(&t->signals,sig);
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
        if(!vm_space_copyin(&task->memory->space,&input,ctx->rsi,sizeof input))return -14;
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
        if(!vm_space_copyout(&task->memory->space,out,&old,sizeof old))return -14;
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
        struct kilons_siginfo info;
        (void)signal_take(&task->signals,sig,&info);
        if(task->wait_signal_info && !vm_space_copyout(&task->memory->space,task->wait_signal_info,&info,sizeof info))return -14;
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
    if(task->poll_count && !vm_space_copyout(&task->memory->space,destination,task->poll_fds,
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
    if(size && (!vm_space_copyin(&task->memory->space,task->poll_fds,ctx->rdi,size) ||
                !vm_user_check(ctx->rdi,size,true)))goto done;
    if(ctx->rdx && !vm_space_copyin(&task->memory->space,&timeout,ctx->rdx,sizeof timeout))goto done;
    result=-22;
    if(timeout.sec<0 || timeout.nsec<0 || timeout.nsec>=1000000000)goto done;
    if(ctx->r10 && signal_suspend(&task->signals,&task->memory->space,ctx->r10)<0) {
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

/* The kernel owns each worker's stack and TLS mapping. They are released
 * after the worker has switched to its separate supervisor stack. */
static long create_user_thread(const struct user_context *ctx) {
    struct user_task *self=current_task;
    struct vm_space *space=&self->memory->space;
    if(!vm_space_check_execute(space,ctx->rdi,1) ||
       !vm_space_check_execute(space,ctx->rsi,1))return -14;
    uint64_t size=ctx->r10?ctx->r10:128U*1024U;
    if(size<16384 || size>8U*1024U*1024U)return -22;
    unsigned pages=(unsigned)((size+PAGE-1)/PAGE);
    struct user_task *t=free_task();
    if(!t)return -11;
    uint32_t tid=allocate_pid();
    if(!tid){forget_task(t);return -11;}
    t->memory=self->memory;
    t->memory->refs++;
    uint64_t stack=vm_space_anonymous(space,pages);
    if(!stack){forget_task(t);return -12;}
    uint64_t sp=stack+(uint64_t)pages*PAGE-sizeof(uint64_t),zero=0;
    if(!vm_space_copyout(space,sp,&zero,sizeof zero) ||
       !thread_tls_allocate(t->memory,&t->thread_tls,&t->thread_tls_pages,&t->fs_base)) {
        (void)vm_space_unmap_anonymous(space,stack,pages);
        forget_task(t);return -12;
    }
    if(!process_create_thread(tid,self->pid)) {
        (void)vm_space_unmap_anonymous(space,stack,pages);
        (void)vm_space_unmap_anonymous(space,t->thread_tls,(unsigned)t->thread_tls_pages);
        forget_task(t);return -11;
    }
    t->pid=tid;t->thread_stack=stack;t->thread_stack_pages=pages;
    t->regs=(struct user_context){.rip=ctx->rdi,.rsp=sp,.rdi=ctx->rsi,.rsi=ctx->rdx,
        .cs=0x2b,.ss=0x33,.flags=0x202};
    t->signals=self->signals;
    t->signals.pending=0;t->signals.queued=0;t->signals.depth=0;t->signals.suspended=false;
    fpu_save(&t->fpu);
    t->started=true;t->used=true;
    return tid;
}
/* A musl thread owns its stack and TLS. Validate all user addresses before
 * publishing the task. The clear-tid word is released on actual exit. */
static long create_external_thread(const struct user_context *ctx) {
    struct user_task *self=current_task;
    struct vm_space *space=&self->memory->space;
    uint64_t entry=ctx->rdi,stack=ctx->rsi,tidptr=ctx->rdx,fs=ctx->r10,clear=ctx->r8;
    if(!stack || !fs || !vm_space_check_execute(space,entry,1) ||
       !vm_space_check(space,stack-1,1,false) || !vm_space_check(space,fs,sizeof(uint64_t),true) ||
       (tidptr && !vm_space_check(space,tidptr,sizeof(uint32_t),true)) ||
       (clear && !vm_space_check(space,clear,sizeof(uint32_t),true)))return -14;
    struct user_task *t=free_task();
    if(!t)return -11;
    uint32_t tid=allocate_pid();
    if(!tid || !process_create_thread(tid,self->pid)){forget_task(t);return -11;}
    if(tidptr && !vm_space_copyout(space,tidptr,&tid,sizeof tid)) {
        process_thread_exit(tid,0);forget_task(t);return -14;
    }
    t->memory=self->memory;t->memory->refs++;
    t->pid=tid;t->fs_base=fs;t->clear_tid_address=clear;
    t->regs=(struct user_context){.rip=entry,.rsp=stack,.cs=0x2b,.ss=0x33,.flags=0x202};
    t->signals=self->signals;
    t->signals.pending=0;t->signals.queued=0;t->signals.depth=0;t->signals.suspended=false;
    fpu_save(&t->fpu);t->started=true;t->used=true;
    return tid;
}
static void clear_thread_tid(struct user_task *t) {
    if(!t->clear_tid_address)return;
    uint32_t zero=0;
    if(vm_space_copyout(&t->memory->space,t->clear_tid_address,&zero,sizeof zero))
        futex_wake_key(t,false,t->clear_tid_address,UINT32_MAX);
    t->clear_tid_address=0;
}
static int dispatch_thread(struct user_context *ctx) {
    struct user_task *t=current_task;
    uint32_t group=process_thread_group(t->pid);
    long result=0;
    switch(ctx->rax) {
    case KILONS_SYS_THREAD_CREATE:
        result=create_user_thread(ctx);
        break;
    case KILONS_SYS_THREAD_SELF:
        result=t->pid;
        break;
    case KILONS_SYS_THREAD_EXIT:
        clear_thread_tid(t);
        t->thread_value=ctx->rdi;
        robust_owner_died(t);
        if(t->pid==group) {
            process_leader_thread_exit(group,ctx->rdi);
            if(process_thread_live_count(group)) {
                t->thread_parked=true;t->reason=WAIT_PARKED;
            } else {
                t->exit_status=0;t->reason=2;
            }
        } else t->reason=WAIT_THREAD_EXIT;
        return 1;
    case KILONS_SYS_THREAD_JOIN: {
        uint64_t value=0;
        if(ctx->rsi && !vm_space_check(&t->memory->space,ctx->rsi,sizeof value,true)) {
            result=-14;break;
        }
        result=process_thread_join(t->pid,(uint32_t)ctx->rdi,&value);
        if(!result) {
            t->wait_child=(int)ctx->rdi;t->wait_user_status=ctx->rsi;
            t->regs=*ctx;t->reason=WAIT_JOIN;return 1;
        }
        if(result>0) {
            result=ctx->rsi && !vm_space_copyout(&t->memory->space,ctx->rsi,&value,sizeof value)?-14:0;
        }
        break;
    }
    case KILONS_SYS_THREAD_DETACH:
        result=process_thread_detach(t->pid,(uint32_t)ctx->rdi);
        break;
    case KILONS_SYS_THREAD_KILL:
        if(process_thread_group((uint32_t)ctx->rdi)!=group)result=-3;
        else if(ctx->rsi && !signal_valid((int)ctx->rsi))result=-22;
        else if(ctx->rsi)queue_signal((uint32_t)ctx->rdi,(int)ctx->rsi);
        break;
    default: result=-38;break;
    }
    ctx->rax=(uint64_t)result;
    return 0;
}
/* This kernel schedules user contexts on one CPU. The value check and
 * publication of WAIT_FUTEX occur in the same syscall dispatch. */
static int dispatch_futex(struct user_context *ctx) {
    struct user_task *t=current_task;
    uint32_t value;
    if((ctx->rdi&3U) || !vm_space_copyin(&t->memory->space,&value,ctx->rdi,sizeof value)) {
        ctx->rax=(uint64_t)-14;return 0;
    }
    bool shared=ctx->r10!=0;
    unsigned id=0;uint64_t pa=0,key=ctx->rdi;
    if(shared) {
        if(!vm_space_futex_pin(&t->memory->space,ctx->rdi,&id,&pa)) {
            ctx->rax=(uint64_t)-22;return 0;
        }
        key=((uint64_t)id<<12)|(ctx->rdi&4095U);
    }
    if(ctx->rax==KILONS_SYS_FUTEX_WAIT || ctx->rax==KILONS_SYS_FUTEX_WAIT_TIMED) {
        long error=0;
        if(value!=(uint32_t)ctx->rsi)error=-11;
        bool timed=ctx->rax==KILONS_SYS_FUTEX_WAIT_TIMED;
        if(!error && timed) {
            struct {int64_t sec,nsec;} delay;
            if(!vm_space_copyin(&t->memory->space,&delay,ctx->rdx,sizeof delay))error=-14;
            else if(delay.sec<0 || delay.nsec<0 || delay.nsec>=1000000000)error=-22;
            else if(!delay.sec && !delay.nsec)error=-110;
            else {
                t->sleep_start=interrupt_ticks();
                t->sleep_sec=(uint64_t)delay.sec;t->sleep_nsec=(uint64_t)delay.nsec;
            }
        }
        if(error) {
            if(id)(void)vm_shared_cache_release(id,pa);
            ctx->rax=(uint64_t)error;return 0;
        }
        t->futex_id=id;t->futex_pa=pa;t->futex_key=key;
        t->regs=*ctx;t->reason=timed?WAIT_FUTEX_TIMED:WAIT_FUTEX;
        return 1;
    }
    unsigned count=0;
    for(unsigned i=0;i<task_count;i++) {
        struct user_task *other=tasks[i];
        if(other && other->used && (other->reason==WAIT_FUTEX || other->reason==WAIT_FUTEX_TIMED) &&
           !!other->futex_id==shared && other->futex_key==key &&
           (shared || other->memory==t->memory) && count<ctx->rsi && process_wake(other->pid)) {
            other->regs.rax=0;count++;
        }
    }
    if(id)(void)vm_shared_cache_release(id,pa);
    ctx->rax=count;return 0;
}
static long robust_mutex_control(struct user_task *t,uint64_t address,bool add) {
    struct robust_mutex_node **link=&t->robust_mutexes;
    while(*link && (*link)->address!=address)link=&(*link)->next;
    if(!add) {
        if(*link){struct robust_mutex_node *n=*link;*link=n->next;(void)kfree(n);}
        return 0;
    }
    if(*link)return 0;
    struct kilons_mutex_layout m;
    if((address&3U) || !vm_space_copyin(&t->memory->space,&m,address,sizeof m) ||
       !vm_space_check(&t->memory->space,address,sizeof m,true))return -14;
    if(!m.robust || (m.shared!=0 && m.shared!=1))return -22;
    struct robust_mutex_node *n=kmalloc(sizeof *n);
    if(!n)return -12;
    n->address=address;n->next=NULL;*link=n;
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
    if(ctx->rax==KILONS_SYS_GETCPU) {ctx->rax=smp_cpu_index();return 0;}
    if(ctx->rax==KILONS_SYS_MEMORY_INFO) {
        struct memory_stats p;struct vm_fault_stats v;
        memory_get_stats(&p);vm_get_fault_stats(&v);
        struct kilons_memory_info info={
            p.firmware_usable_pages,p.metadata_pages,p.managed_pages,
            p.free_pages,p.allocated_pages,p.mapped_pages,p.highest_address,
            p.regions,v.demand_pages,v.cow_faults,v.cow_copies
        };
        ctx->rax=vm_space_copyout(&current_task->memory->space,ctx->rdi,&info,sizeof info)?0:(uint64_t)-14;
        return 0;
    }
    if(ctx->rax==630) {
        ctx->rax=(uint64_t)(int64_t)create_external_thread(ctx);return 0;
    }
    if(ctx->rax==632) {
        if(ctx->rsi!=3*sizeof(uint64_t))ctx->rax=(uint64_t)-22;
        else if(ctx->rdi && !vm_space_check(&current_task->memory->space,ctx->rdi,3*sizeof(uint64_t),false))
            ctx->rax=(uint64_t)-14;
        else {current_task->musl_robust_list=ctx->rdi;ctx->rax=0;}
        return 0;
    }
    if(ctx->rax==631) {
        current_task->clear_tid_address=ctx->rdi;
        ctx->rax=current_task->pid;return 0;
    }
    if(ctx->rax==KILONS_SYS_ROBUST_MUTEX) {
        ctx->rax=(uint64_t)robust_mutex_control(current_task,ctx->rdi,ctx->rsi!=0);
        return 0;
    }
    if(ctx->rax==KILONS_SYS_THREAD_CANCEL) {
        uint32_t target=(uint32_t)ctx->rdi;
        struct user_task *other=task_for_pid(target);
        if(!other || process_thread_group(target)!=process_thread_group(current_task->pid) ||
           process_state_of(target)==PROCESS_ZOMBIE)ctx->rax=(uint64_t)-3;
        else {other->cancel_pending=true;ctx->rax=0;}
        return 0;
    }
    if(ctx->rax==KILONS_SYS_CANCEL_CONTROL) {
        struct user_task *t=current_task;
        long result=0;
        switch(ctx->rdi) {
        case 0: result=!t->cancel_disabled && t->cancel_pending;break;
        case 1: result=t->cancel_disabled; t->cancel_disabled=!!ctx->rsi;break;
        case 2:
            if(!ctx->rdx || !vm_space_check_execute(&t->memory->space,ctx->rdx,1)){result=-14;break;}
            result=t->cancel_async;t->cancel_async=!!ctx->rsi;t->cancel_entry=ctx->rdx;break;
        case 3: t->cancel_point=true;result=!t->cancel_disabled && t->cancel_pending;break;
        case 4: t->cancel_point=false;result=!t->cancel_disabled && t->cancel_pending;break;
        default:result=-22;break;
        }
        ctx->rax=(uint64_t)result;return 0;
    }
    if(ctx->rax>=KILONS_SYS_THREAD_CREATE && ctx->rax<=KILONS_SYS_THREAD_KILL)
        return dispatch_thread(ctx);
    if(ctx->rax==KILONS_SYS_FUTEX_WAIT || ctx->rax==KILONS_SYS_FUTEX_WAIT_TIMED || ctx->rax==KILONS_SYS_FUTEX_WAKE)
        return dispatch_futex(ctx);
    if(ctx->rax==KILONS_SYS_NET_CONTROL) {
        struct vm_space *vm=&current_task->memory->space;
        unsigned saved_iface=net_current_index();
        unsigned iface=(unsigned)(ctx->rdi>>KILONS_NET_IFACE_SHIFT);
        unsigned op=(unsigned)(ctx->rdi & 0xffffU);
        if(iface && net_context_select(iface)<0) {ctx->rax=(uint64_t)-22;return 0;}
        long rc=0;
        if(op==KILONS_NET_IFACE_COUNT) {
            uint32_t n=net_interface_count();
            if(ctx->rdx!=sizeof n)rc=-22;
            else if(!vm_space_copyout(vm,ctx->rsi,&n,sizeof n))rc=-14;
        } else if(op==KILONS_NET_INFO) {
            struct net_config c=net_config_get();
            struct net_counters n=net_counters_get();
            struct kilons_net_info info={
                .flags=(net_has_device()?KILONS_NET_DEVICE:0)|(net_link_up()?KILONS_NET_UP:0),.dhcp_phase=net_dhcp_phase(),
                .address=c.address,.mask=c.mask,.gateway=c.gateway,.dns=c.dns,.mtu=NET_MTU,
                .rx_frames=n.rx_frames,.tx_frames=n.tx_frames,.rx_bytes=n.rx_bytes,
                .tx_bytes=n.tx_bytes,.invalid_ip=n.invalid_ip,.arp_timeouts=n.arp_timeouts};
            if(ctx->rdx!=sizeof info)rc=-22;
            else if(!vm_space_copyout(vm,ctx->rsi,&info,sizeof info))rc=-14;
        } else if(op==KILONS_NET_INFO6) {
            struct net6_info info;
            if(ctx->rdx!=sizeof info)rc=-22;
            else if((rc=net6_info_get(&info))==0 && !vm_space_copyout(vm,ctx->rsi,&info,sizeof info))rc=-14;
        } else if(op==KILONS_NET_ROUTES6) {
            struct net6_routes routes;
            if(ctx->rdx!=sizeof routes)rc=-22;
            else if((rc=net6_routes_get(&routes))==0 && !vm_space_copyout(vm,ctx->rsi,&routes,sizeof routes))rc=-14;
        } else if(op==KILONS_NET_LINK || op==KILONS_NET_ADDR6_ADD || op==KILONS_NET_ADDR6_DEL) {
            if(posix_effective_uid()!=0)rc=-1;
            else if(op==KILONS_NET_LINK) {
                uint32_t up;
                if(ctx->rdx!=sizeof up)rc=-22;
                else if(!vm_space_copyin(vm,&up,ctx->rsi,sizeof up))rc=-14;
                else if(up>1)rc=-22;
                else rc=net_link_set(up!=0);
            } else {
                struct kilons_net_addr6 a;
                if(ctx->rdx!=sizeof a)rc=-22;
                else if(!vm_space_copyin(vm,&a,ctx->rsi,sizeof a))rc=-14;
                else rc=op==KILONS_NET_ADDR6_ADD?net6_address_add(&a.address,a.prefix):net6_address_del(&a.address);
            }
        } else if(op==KILONS_NET_STATIC || op==KILONS_NET_DHCP) {
            if(posix_effective_uid()!=0)rc=-1;
            else if(op==KILONS_NET_DHCP) {
                if(!net_link_up())rc=-100;
                else {net_dhcp_start();if(net_dhcp_phase()==NET_DHCP_OFF)rc=-105;}
            } else {
                struct kilons_net_static c;
                if(ctx->rdx!=sizeof c)rc=-22;
                else if(!vm_space_copyin(vm,&c,ctx->rsi,sizeof c))rc=-14;
                else {
                    struct net_config config={c.address,c.mask,c.gateway,c.dns};
                    rc=net_config_static(&config);
                }
            }
        } else rc=-22;
        (void)net_context_select(saved_iface);
        ctx->rax=(uint64_t)(int64_t)rc;return 0;
    }
    if(ctx->rax==KILONS_SYS_NET_PING6) {
        struct vm_space *vm=&current_task->memory->space;
        struct kilons_net_ping6_request req;
        if(!vm_space_copyin(vm,&req,ctx->rdi,sizeof req) ||
           !vm_space_check(vm,ctx->rsi,sizeof(struct kilons_net_ping6_reply),true)) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        int h=net6_echo_start(&req.address,req.timeout);
        if(h<0){ctx->rax=(uint64_t)(int64_t)h;return 0;}
        current_task->echo_pending=true;current_task->echo_ipv6=true;current_task->echo_handle=h;
        current_task->echo_result_address=ctx->rsi;
        current_task->regs=*ctx;current_task->reason=WAIT_ECHO;return 1;
    }
    if(ctx->rax==KILONS_SYS_NET_PING) {
        struct vm_space *vm=&current_task->memory->space;
        if(ctx->rdi>UINT32_MAX || !ctx->rsi || ctx->rsi>10U*NET_HZ) {
            ctx->rax=(uint64_t)-22;return 0;
        }
        if(!vm_space_check(vm,ctx->rdx,sizeof(struct kilons_net_ping_reply),true)) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        int h=net_echo_start((uint32_t)ctx->rdi,(unsigned)ctx->rsi);
        if(h<0){ctx->rax=(uint64_t)(int64_t)h;return 0;}
        current_task->echo_pending=true;current_task->echo_ipv6=false;current_task->echo_handle=h;
        current_task->echo_result_address=ctx->rdx;
        current_task->regs=*ctx;current_task->reason=WAIT_ECHO;return 1;
    }
    if(ctx->rax==KILONS_SYS_RESOLVE || ctx->rax==KILONS_SYS_RESOLVE6 ||
       ctx->rax==KILONS_SYS_RESOLVE_PTR) {
        char name[254];
        unsigned i=0;
        for(;i<sizeof name;i++) {
            if(ctx->rdi>UINT64_MAX-i ||
               !vm_space_copyin(&current_task->memory->space,&name[i],ctx->rdi+i,1)) {
                ctx->rax=(uint64_t)-14;return 0;
            }
            if(!name[i])break;
        }
        if(i==sizeof name || !i){ctx->rax=(uint64_t)-22;return 0;}
        bool ipv6=ctx->rax==KILONS_SYS_RESOLVE6;
        bool ptr=ctx->rax==KILONS_SYS_RESOLVE_PTR;
        if(ptr && (!ctx->rdx || ctx->rdx>254 ||
           !vm_space_check(&current_task->memory->space,ctx->rsi,ctx->rdx,true))) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        if(ipv6 && !vm_space_check(&current_task->memory->space,ctx->rsi,16,true)) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        int h=ptr?net_dnsptr_start(name):ipv6?net_dns6_start(name):net_dns_start(name);
        if(h<0){ctx->rax=(uint64_t)(int64_t)h;return 0;}
        current_task->dns_pending=true;current_task->dns_ipv6=ipv6;current_task->dns_ptr=ptr;
        current_task->dns_result_address=ctx->rsi;current_task->dns_handle=h;
        current_task->dns_result_size=ptr?(size_t)ctx->rdx:0;
        current_task->regs=*ctx;current_task->reason=WAIT_DNS;
        return 1;
    }
    if(ctx->rax==158) { /* arch_prctl, user FS base */
        if(ctx->rdi==0x1002) {
            if(ctx->rsi && !vm_space_check(&current_task->memory->space,ctx->rsi,1,false))
                ctx->rax=(uint64_t)-14;
            else {
                current_task->fs_base=ctx->rsi;
                user_fs_set(ctx->rsi);ctx->rax=0;
            }
        } else if(ctx->rdi==0x1003) {
            uint64_t fs=current_task->fs_base;
            ctx->rax=vm_space_copyout(&current_task->memory->space,ctx->rsi,&fs,sizeof fs)?0:(uint64_t)-14;
        } else ctx->rax=(uint64_t)-22;
        return 0;
    }
    if(ctx->rax==60) { /* Exit this thread. */
        clear_thread_tid(current_task);
        ctx->rax=KILONS_SYS_THREAD_EXIT;
        return dispatch_thread(ctx);
    }
    if(ctx->rax==231) { /* Exit the process group. */
        current_task->reason=2;
        current_task->exit_status=(int)((ctx->rdi&255U)<<8);
        return 1;
    }
    if(ctx->rax==27 || ctx->rax==28) { /* mincore / madvise */
        uint64_t address=ctx->rdi,length=ctx->rsi,arg=ctx->rdx;
        long result=-22;
        if(!(address&(PAGE-1)) && length<=VM_ANON_PAGES*PAGE) {
            if(!length)result=0;
            else {
                unsigned pages=(unsigned)((length+PAGE-1)/PAGE);
                struct vm_space *space=&current_task->memory->space;
                if(ctx->rax==27) {
                    static uint8_t residency[VM_ANON_PAGES];
                    result=vm_space_mincore(space,address,pages,residency);
                    if(!result && !vm_space_copyout(space,arg,residency,pages))result=-14;
                } else if(arg==4)result=vm_space_discard(space,address,pages);
                else if(arg==3)result=vm_space_willneed(space,address,pages);
                else if(arg<=2)result=vm_space_anon_range_mapped(space,address,pages)?0:-12;
            }
        }
        ctx->rax=(uint64_t)result;return 0;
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
        ctx->rax=(uint64_t)(int64_t)process_set_group(process_thread_group(current_task->pid),(int)ctx->rdi,(int)ctx->rsi);
        return 0;
    }
    if(ctx->rax==121 || ctx->rax==124) {
        ctx->rax=(uint64_t)(int64_t)process_group_id(process_thread_group(current_task->pid),(int)ctx->rdi,ctx->rax==124);
        return 0;
    }
    if(ctx->rax==112) {
        ctx->rax=(uint64_t)(int64_t)process_new_session(process_thread_group(current_task->pid));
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
        bool action=ctx->rax==13;
        long result=action?signal_action(signals,&current_task->memory->space,ctx):
                           signal_mask(signals,&current_task->memory->space,ctx);
        if(action && !result) {
            uint32_t group=process_thread_group(current_task->pid);
            for(unsigned i=0;i<task_count;i++) {
                struct user_task *other=tasks[i];
                if(!other || !other->used || process_thread_group(other->pid)!=group)continue;
                for(unsigned j=0;j<32;j++) {
                    other->signals.actions[j]=signals->actions[j];
                    other->signals.restorers[j]=signals->restorers[j];
                }
            }
        }
        ctx->rax=(uint64_t)result;
        return 0;
    }
    if(ctx->rax==515) {
        uint64_t target=ctx->rdi;
        if(!target || !vm_space_check(&current_task->memory->space,target-1,1,true)) {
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
        if(!f || !signal_return(signals,&current_task->memory->space,ctx))ctx->rax=(uint64_t)-22;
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
        ctx->rax=vm_space_copyout(&current_task->memory->space,ctx->rdi,&pending,sizeof pending)?0:(uint64_t)-14;
        return 0;
    }
    if(ctx->rax==36 || ctx->rax==38) {
        ctx->rax=(uint64_t)interval_timer(current_task,ctx);
        return 0;
    }
    if(ctx->rax==KILONS_SYS_SIGWAITINFO) {
        struct user_task *t=current_task;uint64_t set;
        if(!vm_space_copyin(&t->memory->space,&set,ctx->rdi,sizeof set)) {ctx->rax=(uint64_t)-14;return 0;}
        if(ctx->rsi && !vm_space_check(&t->memory->space,ctx->rsi,sizeof(struct kilons_siginfo),true)) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        t->wait_set=set & KILONS_SIGNAL_SET & ~((1ULL<<SIGKILL)|(1ULL<<SIGSTOP));
        if(!t->wait_set){ctx->rax=(uint64_t)-22;return 0;}
        t->wait_signal_info=ctx->rsi;t->wait_signal_timed=ctx->rdx!=0;
        if(t->wait_signal_timed) {
            struct {int64_t sec,nsec;} delay;
            if(!vm_space_copyin(&t->memory->space,&delay,ctx->rdx,sizeof delay)){ctx->rax=(uint64_t)-14;return 0;}
            if(delay.sec<0 || delay.nsec<0 || delay.nsec>=1000000000){ctx->rax=(uint64_t)-22;return 0;}
            t->sleep_sec=delay.sec;t->sleep_nsec=delay.nsec;t->sleep_start=interrupt_ticks();
        }
        int sig=take_waited_signal(t);
        if(sig){ctx->rax=(uint64_t)(int64_t)sig;return 0;}
        if(t->wait_signal_timed && !t->sleep_sec && !t->sleep_nsec){ctx->rax=(uint64_t)-11;return 0;}
        t->regs=*ctx;t->reason=WAIT_SET;return 1;
    }
    if(ctx->rax==128) { /* synchronous wait for a member of a blocked signal set */
        uint64_t set;
        if(!vm_space_copyin(&current_task->memory->space,&set,ctx->rdi,sizeof set)) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        current_task->wait_signal_info=0;current_task->wait_signal_timed=false;
        current_task->wait_set=set & KILONS_SIGNAL_SET & ~((1ULL<<SIGKILL)|(1ULL<<SIGSTOP));
        int sig=take_waited_signal(current_task);
        if(sig){ctx->rax=(uint64_t)sig;return 0;}
        current_task->regs=*ctx;
        current_task->reason=WAIT_SET;
        return 1;
    }
    if(ctx->rax==230) { /* clock_nanosleep: relative or absolute deadline */
        struct {int64_t sec,nsec;} req,now;
        if(ctx->rdi>1 || (ctx->rsi&~1ULL)){ctx->rax=(uint64_t)-22;return 0;}
        if(!vm_space_copyin(&current_task->memory->space,&req,ctx->rdx,sizeof req)) {
            ctx->rax=(uint64_t)-14;return 0;
        }
        if(req.sec<0 || req.nsec<0 || req.nsec>=1000000000) {
            ctx->rax=(uint64_t)-22;return 0;
        }
        if(ctx->rsi&1) {
            uint64_t ticks=interrupt_ticks();
            now.sec=(int64_t)(ticks/100);now.nsec=(int64_t)((ticks%100)*10000000ULL);
            if(!ctx->rdi)wall_clock_read(&now.sec,&now.nsec);
            if(req.sec<now.sec || (req.sec==now.sec && req.nsec<=now.nsec)) {
                ctx->rax=0;return 0;
            }
            req.sec-=now.sec;req.nsec-=now.nsec;
            if(req.nsec<0){req.sec--;req.nsec+=1000000000;}
        }
        if(!req.sec && !req.nsec){ctx->rax=0;return 0;}
        current_task->sleep_sec=(uint64_t)req.sec;
        current_task->sleep_nsec=(uint64_t)req.nsec;
        current_task->sleep_start=interrupt_ticks();
        current_task->sleep_remaining=(ctx->rsi&1)?0:ctx->r10;
        current_task->regs=*ctx;current_task->regs.rax=0;
        current_task->reason=WAIT_TIMER;return 1;
    }
    if(ctx->rax==35) {
        struct {int64_t sec,nsec;} req;
        if(!vm_space_copyin(&current_task->memory->space,&req,ctx->rdi,sizeof req)) {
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
        if(ctx->rax==130 && signal_suspend(signals,&current_task->memory->space,ctx->rdi)<0) {
            ctx->rax=(uint64_t)-14;
            return 0;
        }
        ctx->rax=(uint64_t)-4;
        current_task->regs=*ctx;
        current_task->reason=WAIT_SIGNAL;
        return 1;
    }
    if(ctx->rax==KILONS_SYS_SIGQUEUE) {
        int sig=(int)ctx->rsi;uint32_t target=(uint32_t)ctx->rdi;
        int rc=(!target || target>0x7fffffffU || !signal_valid(sig))?-22:
            process_send_signal(process_thread_group(current_task->pid),(int)target,sig,
                                posix_real_uid(),posix_effective_uid(),NULL);
        if(!rc) {
            struct user_task *other=task_for_pid(target);
            struct kilons_siginfo info={.si_signo=sig,.si_code=KILONS_SI_QUEUE,
                .si_pid=(int)process_thread_group(current_task->pid),.si_uid=posix_real_uid(),
                .si_value={.sival_ptr=(void *)(uintptr_t)ctx->rdx}};
            rc=other?signal_queue_info(&other->signals,sig,&info,true):-3;
        }
        ctx->rax=(uint64_t)(int64_t)rc;return 0;
    }
    if(ctx->rax==62) {
        int sig=(int)ctx->rsi;
        int rc=(sig && !signal_valid(sig))?-22:
            process_send_signal(process_thread_group(current_task->pid),(int)ctx->rdi,sig,posix_real_uid(),posix_effective_uid(),queue_signal);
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
        int rc=process_wait_events(process_thread_group(current_task->pid),selector,group,&status,!!(options&2),&uid,events);
        if(rc || (options&1)) {
            unsigned event[2]={(unsigned)status,uid};
            if(rc>0 && !vm_space_copyout(&current_task->memory->space,ctx->rsi,event,sizeof event))rc=-14;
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
        int rc=backend<0?backend:replace_image(backend,ctx->rsi,ctx->rdx,NULL,NULL,NULL);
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
    bool ancillary=nr==KILONS_SYS_SENDMSG || nr==KILONS_SYS_RECVMSG;
    bool socket_call=message || ancillary || nr==KILONS_SYS_SOCKETPAIR || nr==KILONS_SYS_SHUTDOWN ||
                     nr==KILONS_SYS_GETSOCKOPT || nr==KILONS_SYS_SOCKET ||
                     nr==KILONS_SYS_BIND || nr==KILONS_SYS_LISTEN ||
                     nr==KILONS_SYS_CONNECT || nr==KILONS_SYS_ACCEPT ||
                     nr==KILONS_SYS_ACCEPT4 || nr==KILONS_SYS_GETSOCKNAME ||
                     nr==KILONS_SYS_GETPEERNAME;
    bool vector=nr==KILONS_SYS_READV || nr==KILONS_SYS_WRITEV;
    bool positioned=nr==KILONS_SYS_PREADV || nr==KILONS_SYS_PWRITEV;
    bool writing=nr==1 || nr==KILONS_SYS_SEND || nr==KILONS_SYS_SENDMSG || nr==KILONS_SYS_WRITEV || nr==KILONS_SYS_PWRITEV;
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
    if(writing && result==-32 && !((message && (ctx->r10&MSG_NOSIGNAL)) ||
       (ancillary && (ctx->rdx&MSG_NOSIGNAL))))signal_queue(signals,SIGPIPE);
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
    uint64_t wait_total=(connecting || accepting || ancillary)?1:total;
    if((nr<=1 || vector || connecting || accepting || (message && !(ctx->r10&MSG_DONTWAIT)) ||
       (ancillary && !(ctx->rdx&MSG_DONTWAIT))) && result==-11 &&
       ((!writing && posix_tty_blocking(current_task->pid,ctx->rdi)) ||
        posix_io_should_wait(current_task->pid,ctx->rdi,io_writing,wait_total))){
        /* No bytes transferred. Resume at the int $0x80 instruction with
         * its original arguments once a peer makes progress or closes. */
        current_task->regs=*ctx;
        current_task->regs.rip-=2;
        current_task->io_total=ancillary?1:wait_total;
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
    smp_kernel_lock();
    if(current_task)posix_task_activate(current_task->pid);
    if(dispatch(ctx))return 1;
    if(signal_ready(&current_task->signals) ||
       (current_task->cancel_pending && !current_task->cancel_disabled &&
        current_task->cancel_async && current_task->cancel_entry)) {
        current_task->regs=*ctx;
        current_task->reason=1;
        return 1;
    }
    smp_kernel_unlock();
    return 0;
}
/* Timer interrupts sample the task on the current CPU. Time spent in
 * interrupt-masked kernel sections is not sampled. */
void ring3_account_tick(bool system) {
    if(current_task)process_account_tick(current_task->pid,system);
}
bool ring3_timer_slice(void) {
    if(!current_task)return false;
    /* The limit is sampled on dispatch. Every runnable task gets at
     * least one tick even at the lowest priority. */
    return ++current_task->slice_ticks>=current_task->slice_limit;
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
    (void)error;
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
    console_write(" vector=");print_uint(vector);
    console_write(" rip=");print_hex64(rip);
    if(vector==14){console_write(" address=");print_hex64(address);}
    if(KILONS_DIAGNOSTIC) {
        uint64_t caller=0;
        (void)vm_space_copyin(&current_task->memory->space,&caller,current_task->regs.rsp,sizeof caller);
        console_write(" rdi=");print_hex64(current_task->regs.rdi);
        console_write(" rsi=");print_hex64(current_task->regs.rsi);
        console_write(" return=");print_hex64(caller);
    }
    console_write("; kernel continues\n");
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
            vm_space_destroy(&t->memory->space);
            forget_task(t);
            return;
        }
        t->started=true;
        process_note_uid(t->pid,posix_real_uid(),posix_saved_uid());
    }
    posix_task_activate(t->pid);
    /* Check the private address space on first dispatch. Rechecking all
     * 512 entries on every keyboard-poll yield would harm responsiveness. */
    if(first_run && !vm_space_validate(&t->memory->space)) {
        console_write("kilons: P0 BOOT ERROR user page-table audit FAIL\n");
        posix_task_end();
        (void)process_exit(t->pid,255<<8);
        release_vfork_parent(t->pid);
        vm_space_destroy(&t->memory->space);
        forget_task(t);
        posix_task_activate(0);
        return;
    }
    futex_unpin(t);
    if(trace_init)console_write("kilons: P0 BOOT init IO and VM verified\n");
    vm_space_activate(&t->memory->space);
    if(t->wait_write_pending) {
        unsigned event[2]={(unsigned)t->wait_status,t->wait_uid};
        if(t->wait_user_status &&
           !vm_space_copyout(&t->memory->space,t->wait_user_status,event,t->wait_info?sizeof event:sizeof(int)))
            t->regs.rax=(uint64_t)(int64_t)-14; /* EFAULT rather than kernel fault */
        t->wait_write_pending=false;
    }
    tss_set_rsp0((uint64_t)(uintptr_t)(t->supervisor_stack+sizeof(t->supervisor_stack)));
    current_task=t;
    t->slice_ticks=0;
    int encoded_priority=process_priority(t->pid,0,0,false,0,0,0);
    int nice=encoded_priority>0?20-encoded_priority:0;
    t->slice_limit=(unsigned)(5-nice/4);
    if(t->slice_limit<1)t->slice_limit=1;
    bool finish_pipe=t->reason==WAIT_PIPE_WRITE;
    t->reason=0;
    if(t->thread_parked) {
        t->reason=2;
        t->exit_status=0;
    }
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
    if(t->cancel_pending && !t->cancel_disabled && t->cancel_async && t->cancel_entry &&
       !t->thread_parked && t->regs.rsp>=16) {
        uint64_t sp=(t->regs.rsp & ~15ULL)-8,zero=0;
        if(vm_space_copyout(&t->memory->space,sp,&zero,sizeof zero)) {
            t->cancel_async=false;t->cancel_pending=false;
            t->regs.rsp=sp;t->regs.rip=t->cancel_entry;
        }
    }
    int sig=t->thread_parked?0:signal_ready(&t->signals);
    if(sig) {
        (void)signal_take(&t->signals,sig,&t->signals.delivery);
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
            if(!f || !signal_enter(&t->signals,&t->memory->space,&t->regs,sig)) {
                if(f)(void)kfree(f);
                t->reason=2;t->exit_status=SIGSEGV;
            } else {
                f->state=t->fpu;f->previous=t->fpu_signals;t->fpu_signals=f;
            }
        }
    }
    if(!t->reason) {
        user_fs_set(t->fs_base);
        smp_kernel_unlock();
        ring3_resume(&t->regs,&t->fpu);
    }
    uint32_t group=process_thread_group(t->pid);
    process_note_uid(group,posix_real_uid(),posix_saved_uid());
    current_task=NULL;
    vm_space_activate(NULL);
    if(t->reason==1) {
        (void)process_suspend(t->pid);
    } else if(t->reason==WAIT_THREAD_EXIT) {
        process_thread_exit(t->pid,t->thread_value);
        if(t->thread_stack)(void)vm_space_unmap_anonymous(&t->memory->space,t->thread_stack,(unsigned)t->thread_stack_pages);
        if(t->thread_tls)(void)vm_space_unmap_anonymous(&t->memory->space,t->thread_tls,(unsigned)t->thread_tls_pages);
        forget_task(t);
    } else if(t->reason==3 || t->reason==WAIT_IO || t->reason==WAIT_VFORK || t->reason==WAIT_RECORD_LOCK || t->reason==WAIT_SIGNAL || t->reason==WAIT_TIMER || t->reason==WAIT_PIPE_WRITE || t->reason==WAIT_POLL || t->reason==WAIT_SET || t->reason==WAIT_FIFO || t->reason==WAIT_JOIN || t->reason==WAIT_PARKED || t->reason==WAIT_FUTEX || t->reason==WAIT_FUTEX_TIMED || t->reason==WAIT_DNS || t->reason==WAIT_ECHO) {
        (void)process_block(t->pid);
    } else {
        release_vfork_parent(group);
        if(t->reason!=2)t->exit_status=255<<8;
        if(group==init_pid)init_completed=t->exit_status==0;
        (void)mapped_sync_range(t,0,VM_ANON_PAGES);
        posix_task_discard(group);
        uint32_t parent_pid=process_parent_of(group);
        struct user_task *parent=task_for_pid(parent_pid);
        notify_parent(group,false);
        discard_sibling_tasks(t,group);
        (void)process_group_exit(group,t->exit_status);
        if(parent && (parent->signals.actions[SIGCHLD].handler==1 ||
                      (parent->signals.actions[SIGCHLD].flags&SA_NOCLDWAIT))) {
            int status;
            (void)process_collect(parent_pid,group,&status);
        }
        if(KILONS_DIAGNOSTIC) {
            console_write("kilons: user PID=");print_uint(group);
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
        if(t->reason==WAIT_PARKED) {
            if(!process_thread_live_count(t->pid))(void)process_wake(t->pid);
            continue;
        }
        if(t->cancel_pending && !t->cancel_disabled && (t->cancel_point || t->cancel_async) &&
           t->reason!=WAIT_VFORK && t->reason!=WAIT_PARKED) {
            if(t->reason==WAIT_JOIN)process_thread_join_cancel(t->pid,(uint32_t)t->wait_child);
            if(t->reason==WAIT_IO)posix_cancel_input(t->pid);
            if(t->reason==WAIT_RECORD_LOCK)record_cancel_wait(t->pid);
            if(t->reason==WAIT_FIFO)posix_fifo_cancel(t->pid,t->opening_fd);
            if(t->reason==WAIT_DNS && t->dns_pending){net_dns_cancel(t->dns_handle);t->dns_pending=false;}
            if(t->reason==WAIT_ECHO && t->echo_pending){if(t->echo_ipv6)net6_echo_cancel(t->echo_handle);else net_echo_cancel(t->echo_handle);t->echo_pending=false;}
            if(t->reason==WAIT_POLL || t->reason==WAIT_SIGNAL)signal_cancel_suspend(&t->signals);
            if(t->reason==WAIT_IO)t->regs.rip+=2;
            t->regs.rax=(uint64_t)-125;
            (void)process_wake(t->pid);continue;
        }
        int sig=signal_ready(&t->signals);
        if(t->reason==WAIT_VFORK && sig!=SIGKILL)continue;
        if(sig && signal_stop(sig) && !t->signals.actions[sig].handler) {
            signal_discard(&t->signals,sig);
            process_stop(t->pid,sig);
            notify_parent(t->pid,true);
            continue;
        }
        if(process_is_stopped(t->pid))continue;
        if(t->reason==WAIT_ECHO) {
            struct net_echo_reply reply={0};
            uint32_t hop=0;uint64_t elapsed=0;
            int rc=t->echo_ipv6?net6_echo_result(t->echo_handle,&hop,&elapsed):net_echo_result(t->echo_handle,&reply);
            if(rc!=-11 || sig) {
                if(t->echo_ipv6)net6_echo_cancel(t->echo_handle);else net_echo_cancel(t->echo_handle);
                t->echo_pending=false;
                if(!sig && !rc) {
                    if(t->echo_ipv6) {
                        struct kilons_net_ping6_reply out={hop,0,elapsed};
                        if(!vm_space_copyout(&t->memory->space,t->echo_result_address,&out,sizeof out))rc=-14;
                    } else {
                        struct kilons_net_ping_reply out={reply.address,reply.ttl,reply.elapsed_ticks};
                        if(!vm_space_copyout(&t->memory->space,t->echo_result_address,&out,sizeof out))rc=-14;
                    }
                }
                t->regs.rax=(uint64_t)(int64_t)(sig?-4:rc);
                (void)process_wake(t->pid);
            }
            continue;
        }
        if(t->reason==WAIT_DNS) {
            uint32_t address=0;
            struct net6_addr addr6={{0}};
            char ptr_name[254];
            int rc=t->dns_ptr?net_dnsptr_result(t->dns_handle,ptr_name,t->dns_result_size):
                   t->dns_ipv6?net_dns6_result(t->dns_handle,&addr6):net_dns_result(t->dns_handle,&address);
            if(rc!=-11 || sig) {
                net_dns_cancel(t->dns_handle);t->dns_pending=false;
                if(!sig && !rc && t->dns_ipv6 &&
                   !vm_space_copyout(&t->memory->space,t->dns_result_address,addr6.bytes,16))rc=-14;
                if(!sig && !rc && t->dns_ptr) {
                    size_t n=0;while(ptr_name[n])n++;
                    if(!vm_space_copyout(&t->memory->space,t->dns_result_address,ptr_name,n+1))rc=-14;
                }
                t->regs.rax=sig?(uint64_t)-4:rc<0?(uint64_t)(int64_t)rc:
                            (t->dns_ipv6 || t->dns_ptr)?0:(uint64_t)address;
                (void)process_wake(t->pid);
            }
            continue;
        }
        if(t->reason==WAIT_JOIN) {
            uint64_t value=0;
            int result=process_thread_join(t->pid,(uint32_t)t->wait_child,&value);
            if(result || sig) {
                if(!result) {
                    /* Reissue the join after the signal handler returns. */
                    process_thread_join_cancel(t->pid,(uint32_t)t->wait_child);
                    t->regs.rip-=2;
                } else {
                    t->regs.rax=result<0?(uint64_t)(int64_t)result:0;
                    if(result>0 && t->wait_user_status &&
                       !vm_space_copyout(&t->memory->space,t->wait_user_status,&value,sizeof value))
                        t->regs.rax=(uint64_t)-14;
                }
                (void)process_wake(t->pid);
            }
            continue;
        }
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
            uint64_t sec=0,nsec=0;
            if(t->wait_signal_timed)elapsed_time(t,&sec,&nsec);
            bool timeout=t->wait_signal_timed && (sec>t->sleep_sec ||
                         (sec==t->sleep_sec && nsec>=t->sleep_nsec));
            if(waited || sig || timeout) {
                t->regs.rax=waited?(uint64_t)(int64_t)waited:timeout?(uint64_t)-11:(uint64_t)-4;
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
        if(t->reason==WAIT_FUTEX_TIMED && !sig) {
            uint64_t sec,nsec;
            elapsed_time(t,&sec,&nsec);
            if(sec>t->sleep_sec || (sec==t->sleep_sec && nsec>=t->sleep_nsec)) {
                t->regs.rax=(uint64_t)-110;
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
                if(t->sleep_remaining && !vm_space_copyout(&t->memory->space,t->sleep_remaining,
                                                            remaining,sizeof remaining))
                    t->regs.rax=(uint64_t)-14;
            }
            (void)process_wake(t->pid);
            continue;
        }
        if(t->reason==3) {
            int status=0;
            int result=process_wait_events(process_thread_group(t->pid),t->wait_child,t->wait_group,&status,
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
                if(restart && t->reason!=WAIT_IO && t->reason!=WAIT_FUTEX_TIMED)t->regs.rip-=2;
                if(!restart || t->reason==WAIT_FUTEX_TIMED) {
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
    console_boot_stage("Init process");
    console_boot_finish();
    smp_kernel_lock();
    smp_enable_users();
    console_write("kilons: user SMP dispatcher enabled\n");
    unsigned cursor=0;
    for(;;) {
        ac97_poll_all();
        virtio_gpu_poll();
        usb_host_poll(interrupt_ticks());
        net_poll(interrupt_ticks());
        bool ran=false;
        for(unsigned step=0;!shutting_down && step<task_count;step++) {
            unsigned id=(cursor+step)%task_count;
            struct user_task *t=tasks[id];
            if(t && t->used && !task_in_use_elsewhere(t) &&
               process_state_of(t->pid)==PROCESS_READY && !process_is_stopped(t->pid)) {
                run_task(t);wake_waiters();
                cursor=task_count?(id+1)%task_count:0;ran=true;break;
            }
        }
        if(init_completed)shutting_down=true;
        if(shutting_down) {
            bool busy=false;
            for(unsigned i=1;i<SMP_MAX_CPUS;i++)if(cpu_tasks[i])busy=true;
            if(!busy)break;
        }
        if(!ran) {
            if(!process_live_count() && !shutting_down)break;
            keyboard_service();interrupt_poll_timer();wake_waiters();
            smp_kernel_unlock();
            __asm__ volatile("sti; pause; cli":::"memory");
            smp_kernel_lock();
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
    console_boot_abort();
    for(;;)__asm__ volatile("cli;hlt");
}

/* Each CPU owns its launcher frame and TSS. Tasks sharing one address space
 * are kept on one CPU until the VM and process-group cancellation paths
 * support stopping a sibling in mid-instruction. Independent processes run
 * concurrently. Kernel entry and dispatch are serialized by the kernel lock. */
void ring3_secondary_loop(void) {
    unsigned cursor=0;
    smp_kernel_lock();
    for(;;) {
        bool ran=false;
        if(!shutting_down) {
            wake_waiters();
            for(unsigned step=0;step<task_count;step++) {
                unsigned id=(cursor+step)%task_count;
                struct user_task *t=tasks[id];
                if(t && t->used && !task_in_use_elsewhere(t) &&
                   process_state_of(t->pid)==PROCESS_READY && !process_is_stopped(t->pid)) {
                    run_task(t);wake_waiters();
                    cursor=task_count?(id+1)%task_count:0;ran=true;break;
                }
            }
        }
        if(!ran) {
            smp_kernel_unlock();
            __asm__ volatile("sti; hlt; cli":::"memory");
            smp_kernel_lock();
        }
    }
}
/* The interrupt entry path calls this while holding the kernel lock. */
void ring3_enter_kernel(void) {
    if(current_task)posix_task_activate(current_task->pid);
}
