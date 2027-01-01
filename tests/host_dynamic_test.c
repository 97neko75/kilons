/* Load real GNU-generated AMD64 ELF objects using the kernel's ELF loader.
 * The fixture implements only physical memory and file access on the host. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

#include <sys/stat.h>
#include "../kernel/arch/amd64/ring3.c"
unsigned smp_cpu_index(void){return 0;}
extern int open(const char *,int,...);
#define O_RDONLY 0
static const char *library_dir;
void *kmalloc(size_t n){return malloc(n);}
bool kfree(void *p){free(p);return true;}
uint64_t page_alloc(void){void *p=aligned_alloc(PAGE,PAGE);if(p)memset(p,0,PAGE);return (uintptr_t)p;}
bool page_free(uint64_t p){free((void *)(uintptr_t)p);return true;}
void *memory_phys_ptr(uint64_t p){return (void *)(uintptr_t)p;}
bool vm_space_map(struct vm_space *s,unsigned i,uint64_t p,bool w,bool x) {
    (void)w;(void)x;if(i>=VM_USER_PAGES || s->owned[i])return false;s->owned[i]=p;return true;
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

static bool copy(const struct vm_space *s,uint64_t addr,void *buf,size_t n,bool to) {
    if(addr<VM_USER_BASE || addr-VM_USER_BASE>VM_USER_PAGES*PAGE ||
       n>VM_USER_PAGES*PAGE-(addr-VM_USER_BASE))return false;
    unsigned char *p=buf;
    while(n) {
        uint64_t off=addr-VM_USER_BASE;unsigned i=off/PAGE,within=off%PAGE;
        if(!s->owned[i])return false;
        size_t amount=PAGE-within;if(amount>n)amount=n;
        unsigned char *frame=(void *)(uintptr_t)s->owned[i];
        if(to)memcpy(frame+within,p,amount);else memcpy(p,frame+within,amount);
        p+=amount;addr+=amount;n-=amount;
    }
    return true;
}
bool vm_space_copyin(const struct vm_space *s,void *p,uint64_t a,size_t n){return copy(s,a,p,n,false);}
bool vm_space_copyout(const struct vm_space *s,uint64_t a,const void *p,size_t n){return copy(s,a,(void *)p,n,true);}
bool vm_space_check_execute(const struct vm_space *s,uint64_t a,uint64_t n) {
    (void)s;
    for(unsigned i=0;i<elf_stage.count;i++)if(elf_range(&elf_stage.obj[i],a,n,1))return true;
    return false;
}
uint64_t vm_space_anonymous(struct vm_space *s,unsigned pages) {
    for(unsigned i=VM_ANON_FIRST;i+pages<VM_STACK_FIRST;i++) {
        unsigned j=0;for(;j<pages && !s->owned[i+j];j++){}
        if(j!=pages)continue;
        for(j=0;j<pages;j++){uint64_t p=page_alloc();assert(p);s->owned[i+j]=p;}
        return VM_USER_BASE+(uint64_t)i*PAGE;
    }
    return 0;
}
bool vm_space_protect_anonymous(struct vm_space *s,uint64_t addr,unsigned pages,bool writable) {
    (void)s;(void)writable;
    return addr!=0 && pages!=0;
}
int64_t vfs_offset(int fd){return lseek(fd,0,SEEK_CUR);}
int vfs_seek(int fd,size_t n){return lseek(fd,(off_t)n,SEEK_SET)<0?-1:0;}
int vfs_read(int fd,void *p,size_t n){return (int)read(fd,p,n);}
int vfs_open(const char *path,unsigned flags,int create) {
    (void)flags;(void)create;
    if(strncmp(path,"/lib/",5) || strchr(path+5,'/'))return -1;
    char full[1024];if(snprintf(full,sizeof full,"%s/%s",library_dir,path+5)>=(int)sizeof full)return -1;
    return open(full,O_RDONLY);
}
int vfs_fstat(int fd,struct vfs_info *info) {
    struct stat st;if(fstat(fd,&st))return -1;*info=(struct vfs_info){.size=(size_t)st.st_size};return 0;
}
int vfs_close(int fd){return close(fd);}
int vfs_exec_read_at(int fd,size_t off,void *p,size_t n){return (int)pread(fd,p,n,(off_t)off);}
int main(int argc,char **argv) {
    assert(argc==3);library_dir=argv[1];int fd=open(argv[2],O_RDONLY);assert(fd>=0);
    struct stat st;assert(!fstat(fd,&st));struct task_memory m={0};uint64_t entry=0;
    assert(load_elf(&m,fd,(size_t)st.st_size,&entry));
    assert(elf_stage.count==3 && m.tls_count==2 && m.tls_image && m.init_list);
    assert(m.interp_base && entry==elf_stage.obj[2].entry);
    assert(elf_stage.obj[0].has_interp && !elf_stage.obj[2].has_interp);
    assert(entry>=VM_USER_BASE && vm_space_check_execute(&m.space,entry,1));
    assert(elf_stage.obj[0].rela && elf_stage.obj[1].symtab);
    unsigned packed=0;
    for(unsigned i=0;i<elf_stage.count;i++) {
        struct elf_image *o=&elf_stage.obj[i];
        if(!o->relrsz)continue;
        packed++;
        for(uint64_t j=1;j<o->symbols;j++) {
            struct elf_symbol sym;char name[256];
            assert(elf_sym(&m,o,j,&sym));
            if(!elf_string(&m,o,sym.name,name) ||
               (strcmp(name,"relr_pointer") && strcmp(name,"main_relr_pointer")))continue;
            uint64_t addr,value;int content;
            assert(elf_address(o,sym.value,&addr) && elf_read(&m,o,addr,&value,8));
            assert(elf_read(&m,o,value,&content,sizeof content));
            assert(content==(i?1234:5678));
        }
    }
    if(getenv("REQUIRE_RELR"))assert(packed==2);
    unsigned total=0;
    for(unsigned i=0;i<elf_stage.count;i++) {
        struct elf_image *o=&elf_stage.obj[i];
        total+=(unsigned)((o->relasz+o->jmpsz)/sizeof(struct elf_rela));
    }
    assert(total>0);
    for(unsigned i=0;i<VM_USER_PAGES;i++)if(m.space.owned[i])page_free(m.space.owned[i]);
    free(m.tls_image);close(fd);puts("ELF shared dependency, relocations, TLS and constructors PASS");
}
