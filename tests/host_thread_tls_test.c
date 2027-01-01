/* Exercise the real ELF TLS loader and allocator with host memory backends.
 * Build with function sections and --gc-sections to omit hardware paths. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../kernel/arch/amd64/ring3.c"
unsigned smp_cpu_index(void){return 0;}

uint64_t interrupt_ticks(void) {return 0;}
void *kmalloc(size_t n) {return malloc(n);}
bool kfree(void *p) {free(p);return true;}
uint64_t page_alloc(void) {
    void *p=aligned_alloc(PAGE,PAGE);
    if(p)memset(p,0,PAGE);
    return (uintptr_t)p;
}
bool page_free(uint64_t p) {free((void *)(uintptr_t)p);return true;}
void *memory_phys_ptr(uint64_t p) {return (void *)(uintptr_t)p;}
bool vm_space_map(struct vm_space *s,unsigned i,uint64_t p,bool w,bool x) {
    (void)w;(void)x;
    if(i>=VM_IMAGE_PAGES || s->owned[i])return false;
    s->owned[i]=p;return true;
}
/* Host-only ELF loader backend. Frames are reclaimed by each test fixture. */
bool vm_space_load_image(struct vm_space *s,const uint8_t *used,
                         const uint8_t *writable,const uint8_t *executable) {
    for(unsigned i=0;i<VM_IMAGE_PAGES;i++)
        if(used[i] && ((writable[i] && executable[i]) || s->owned[i]))return false;
    for(unsigned i=0;i<VM_IMAGE_PAGES;i++)if(used[i]) {
        uint64_t page=page_alloc();
        if(!page)return false;
        s->owned[i]=page;
    }
    return true;
}

int vfs_exec_read_at(int fd,size_t off,void *buf,size_t count) {
    return (int)pread(fd,buf,count,(off_t)off);
}
/* The dynamic loader is linked into load_elf, but these fixtures are static. */
int64_t vfs_offset(int fd) {return lseek(fd,0,SEEK_CUR);}
int vfs_seek(int fd,size_t offset) {return lseek(fd,(off_t)offset,SEEK_SET)<0?-1:0;}
int vfs_read(int fd,void *buf,size_t size) {return (int)read(fd,buf,size);}
int vfs_open(const char *path,unsigned flags,int create) {(void)path;(void)flags;(void)create;return -1;}
int vfs_fstat(int fd,struct vfs_info *info) {(void)fd;(void)info;return -1;}
int vfs_close(int fd) {return close(fd);}
bool vm_space_copyin(const struct vm_space *s,void *dst,uint64_t src,size_t n) {
    (void)s;memcpy(dst,(const void *)(uintptr_t)src,n);return true;
}
bool vm_space_check_execute(const struct vm_space *s,uint64_t addr,uint64_t n) {
    (void)s;(void)addr;(void)n;return false;
}
uint64_t vm_space_anonymous(struct vm_space *s,unsigned pages) {
    (void)s;
    void *p=aligned_alloc(PAGE,(size_t)pages*PAGE);
    if(p)memset(p,0,(size_t)pages*PAGE);
    return (uintptr_t)p;
}
bool vm_space_copyout(const struct vm_space *s,uint64_t dst,const void *src,size_t n) {
    (void)s;memcpy((void *)(uintptr_t)dst,src,n);return true;
}
bool vm_space_unmap_anonymous(struct vm_space *s,uint64_t addr,unsigned pages) {
    (void)s;(void)pages;free((void *)(uintptr_t)addr);return true;
}
/* The host allocator does not model page permissions. The VM permission
 * transition itself is exercised by host_p0_vm_test. */
bool vm_space_protect_anonymous(struct vm_space *s,uint64_t addr,unsigned pages,bool writable) {
    (void)s;(void)writable;
    return addr!=0 && pages!=0;
}

/* Private futex tests use host pointers, which have no kilons shared VMA. */
bool vm_space_futex_pin(const struct vm_space *s,uint64_t a,unsigned *id,uint64_t *pa) {
    (void)s;(void)a;(void)id;(void)pa;return false;
}
bool vm_shared_cache_release(unsigned id,uint64_t pa) {
    (void)id;(void)pa;return false;
}

static struct task_memory memory;
static void check_futex(void) {
    static struct user_task a,b;
    struct user_task *list[]={&a,&b};
    uint32_t word=2;
    assert(process_create_child(100,0) && process_start(100));
    assert(process_create_thread(101,100) && process_start(101));
    a.pid=100;a.used=true;a.memory=&memory;
    b.pid=101;b.used=true;b.memory=&memory;
    tasks=list;task_count=2;current_task=&a;
    struct user_context ctx={.rax=KILONS_SYS_FUTEX_WAIT,.rdi=(uintptr_t)&word,.rsi=1};
    assert(dispatch_futex(&ctx)==0 && (int64_t)ctx.rax==-11);
    ctx=(struct user_context){.rax=KILONS_SYS_FUTEX_WAIT,.rdi=(uintptr_t)&word+1,.rsi=2};
    assert(dispatch_futex(&ctx)==0 && (int64_t)ctx.rax==-14);
    ctx=(struct user_context){.rax=KILONS_SYS_FUTEX_WAIT,.rdi=(uintptr_t)&word,.rsi=2};
    assert(dispatch_futex(&ctx)==1 && a.reason==WAIT_FUTEX);
    assert(process_block(100));
    current_task=&b;
    ctx=(struct user_context){.rax=KILONS_SYS_FUTEX_WAKE,.rdi=(uintptr_t)&word,.rsi=1};
    assert(dispatch_futex(&ctx)==0 && ctx.rax==1);
    assert(process_state_of(100)==PROCESS_READY && a.regs.rax==0);
    ctx.rax=KILONS_SYS_FUTEX_WAKE;
    assert(dispatch_futex(&ctx)==0 && ctx.rax==0);
    current_task=NULL;tasks=NULL;task_count=0;
    puts("futex mismatch / alignment / wait / wake PASS");
}
static void check_image(const char *path,int bss_only,int valid) {
    FILE *file=fopen(path,"rb");
    assert(file && fseek(file,0,SEEK_END)==0);
    long length=ftell(file);
    assert(length>0);
    int fd=fileno(file);
    memset(&memory,0,sizeof memory);memory.tls_align=16;
    uint64_t entry=0;
    assert(load_elf(&memory,fd,(size_t)length,&entry)==(bool)valid);
    if(valid) {
        assert(entry==VM_USER_BASE && memory.tls_size && memory.tls_count==1);
        assert(bss_only?memory.tls_filesz==0:memory.tls_filesz>0);
        uint64_t base1,pages1,fs1,base2,pages2,fs2;
        assert(thread_tls_allocate(&memory,&base1,&pages1,&fs1));
        assert(thread_tls_allocate(&memory,&base2,&pages2,&fs2));
        assert(fs1!=fs2 && !(fs1%16) && !(fs2%16));
        assert(*(uint64_t *)(uintptr_t)fs1==fs1 && *(uint64_t *)(uintptr_t)fs2==fs2);
        unsigned char *a=(void *)(uintptr_t)(fs1-memory.tls_offsets[0]);
        unsigned char *b=(void *)(uintptr_t)(fs2-memory.tls_offsets[0]);
        if(memory.tls_filesz)assert(!memcmp(a,memory.tls_image,(size_t)memory.tls_filesz));
        for(size_t i=memory.tls_filesz;i<memory.tls_size;i++)assert(a[i]==0);
        a[0]^=0xff;
        assert(a[0]!=b[0]);
        assert(vm_space_unmap_anonymous(&memory.space,base1,(unsigned)pages1));
        assert(vm_space_unmap_anonymous(&memory.space,base2,(unsigned)pages2));
    }
    for(unsigned i=0;i<VM_IMAGE_PAGES;i++)if(memory.space.owned[i])page_free(memory.space.owned[i]);
    free(memory.tls_image);fclose(file);
}
int main(int argc,char **argv) {
    assert(argc>=4);
    check_image(argv[1],1,1);
    check_image(argv[2],0,1);
    for(int i=3;i<argc;i++)check_image(argv[i],0,0);
    puts("ELF TLS template / zero-fill / alignment / thread isolation / rejection PASS");
    check_futex();
    return 0;
}
