/* Eager ELF64 AMD64 plugin loader for private, position-independent DSOs.
 * TLS, symbol versions and lazy PLT binding are not supported. Reject such
 * objects rather than leaving relocations unresolved. All mappings obey W^X. */
#include <dlfcn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sched.h>
#include <pthread.h>

#define MAX_OBJECTS 32
#define MAX_DEPS 16
#define MAX_PAGES 4096
#define MAX_PHDRS 32
#define MAX_SYMBOLS 65536
#define PAGE 4096UL
struct ehdr {
    unsigned char ident[16];uint16_t type,machine;uint32_t version;
    uint64_t entry,phoff,shoff;uint32_t flags;uint16_t ehsize,phsize,phnum,shsize,shnum,shstr;
};
struct phdr {uint32_t type,flags;uint64_t off,va,pa,filesz,memsz,align;};
struct dyn {int64_t tag;uint64_t val;};
struct sym {uint32_t name;uint8_t info,other;uint16_t section;uint64_t value,size;};
struct rela {uint64_t off,info;int64_t add;};
_Static_assert(sizeof(struct ehdr)==64 && sizeof(struct phdr)==56 && sizeof(struct sym)==24,"ELF64 ABI");

struct object {
    unsigned state,refs,global,ndeps;
    struct object *deps[MAX_DEPS];
    char path[256],name[128];
    unsigned char *base,*start;size_t length;
    struct phdr ph[MAX_PHDRS];unsigned nph;
    uint64_t strtab,strsz,symtab,nsym,rela,relasz,plt,pltsz,init,fini,ia,iasz,fa,fasz;
    unsigned char prot[MAX_PAGES];
};
static struct object objects[MAX_OBJECTS];
static uintptr_t lock_owner;
static unsigned lock_depth;
static __thread char error_text[160];
static __thread int error_pending;
static void error(const char *text) {
    size_t n=strlen(text);if(n>=sizeof error_text)n=sizeof error_text-1;
    memcpy(error_text,text,n);error_text[n]=0;error_pending=1;
}
char *dlerror(void) {
    if(!error_pending)return NULL;
    error_pending=0;return error_text;
}
static void lock(void) {
    uintptr_t self=(uintptr_t)pthread_self();
    if(__atomic_load_n(&lock_owner,__ATOMIC_ACQUIRE)==self){lock_depth++;return;}
    for(;;) {
        uintptr_t expected=0;
        if(__atomic_compare_exchange_n(&lock_owner,&expected,self,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))break;
        sched_yield();
    }
    lock_depth=1;
}
static void unlock(void) {
    if(--lock_depth==0)__atomic_store_n(&lock_owner,0,__ATOMIC_RELEASE);
}
/* Lock ordering at fork is loader, exit callbacks, then allocator. */
void k_dl_before_fork(void) {lock();}
void k_dl_after_parent_fork(void) {unlock();}
void k_dl_after_fork(void) {
    __atomic_store_n(&lock_owner,(uintptr_t)pthread_self(),__ATOMIC_RELEASE);
    unlock();
}
static int add_ok(uint64_t a,uint64_t b,uint64_t *sum) {
    if(b>UINT64_MAX-a)return 0;
    *sum=a+b;return 1;
}
static int range(const struct object *o,uint64_t va,uint64_t n,unsigned flags) {
    for(unsigned i=0;i<o->nph;i++) {
        const struct phdr *p=&o->ph[i];
        if(p->type==1 && (p->flags&flags)==flags && va>=p->va &&
           va-p->va<=p->memsz && n<=p->memsz-(va-p->va))return 1;
    }
    return 0;
}
static void *at(const struct object *o,uint64_t va,uint64_t n,unsigned flags) {
    if(!range(o,va,n,flags))return NULL;
    return o->base+va;
}
static int file_read(int fd,uint64_t pos,void *buf,size_t n) {
    if(pos>INT64_MAX || n>(uint64_t)INT64_MAX-pos)return 0;
    size_t done=0;
    while(done<n) {
        ssize_t got=pread(fd,(unsigned char *)buf+done,n-done,(off_t)(pos+done));
        if(got<=0)return 0;
        done+=(size_t)got;
    }
    return 1;
}
static const char *string_at(const struct object *o,uint64_t index) {
    if(index>=o->strsz)return NULL;
    const char *s=at(o,o->strtab+index,o->strsz-index,4);
    if(!s || !memchr(s,0,(size_t)(o->strsz-index)))return NULL;
    return s;
}
static const struct sym *symbol(const struct object *o,uint64_t index) {
    if(index>=o->nsym)return NULL;
    return at(o,o->symtab+index*sizeof(struct sym),sizeof(struct sym),4);
}
static int find_symbol(const struct object *o,const char *name,uintptr_t *value,int *weak) {
    for(uint64_t i=1;i<o->nsym;i++) {
        const struct sym *s=symbol(o,i);
        if(!s)return 0;
        unsigned bind=s->info>>4,visibility=s->other&3U;
        if(!s->section || (bind!=1 && bind!=2) || visibility==1 || visibility==2)continue;
        const char *text=string_at(o,s->name);
        if(!text || strcmp(text,name))continue;
        if(s->section==0xfff1)*value=(uintptr_t)s->value;
        else {
            void *p=at(o,s->value,s->size?s->size:1,0);
            if(!p)continue;
            *value=(uintptr_t)p;
        }
        *weak=bind==2;
        if(!*weak)return 1;
    }
    return *weak;
}
static int search(const struct object *o,const char *name,uintptr_t *value,uint32_t seen) {
    unsigned id=(unsigned)(o-objects);
    if(id>=MAX_OBJECTS || (seen&(1U<<id)))return 0;
    seen|=1U<<id;
    int weak=0;
    if(find_symbol(o,name,value,&weak))return 1;
    for(unsigned i=0;i<o->ndeps;i++)if(search(o->deps[i],name,value,seen))return 1;
    return 0;
}
static int resolve(const struct object *o,uint64_t index,uintptr_t *value) {
    const struct sym *s=symbol(o,index);
    if(!s)return 0;
    if(s->section && ((s->info>>4)==0 || (s->other&3U)!=0)) {
        if(s->section==0xfff1){*value=(uintptr_t)s->value;return 1;}
        void *p=at(o,s->value,s->size?s->size:1,0);
        if(!p)return 0;
        *value=(uintptr_t)p;return 1;
    }
    const char *name=string_at(o,s->name);
    if(!name)return 0;
    for(unsigned i=0;i<MAX_OBJECTS;i++)if(objects[i].state==2 && objects[i].global) {
        int weak=0;
        if(find_symbol(&objects[i],name,value,&weak))return 1;
    }
    if(search(o,name,value,0))return 1;
    if((s->info>>4)==2){*value=0;return 1;}
    return 0;
}
static int relocate(struct object *o,uint64_t address,uint64_t size) {
    if(!size)return 1;
    if(size%sizeof(struct rela) || size/sizeof(struct rela)>MAX_SYMBOLS)return 0;
    const struct rela *r=at(o,address,size,4);
    if(!r)return 0;
    for(size_t i=0;i<size/sizeof *r;i++) {
        unsigned type=(unsigned)r[i].info;uint64_t sym=r[i].info>>32;
        if(!type)continue;
        uint64_t *dst=at(o,r[i].off,8,2);
        if(!dst)return 0;
        uintptr_t v=0;
        if(type==8) {
            if(sym || r[i].add<0 || (uint64_t)r[i].add>o->length)return 0;
            v=(uintptr_t)o->base+(uintptr_t)r[i].add;
        } else if(type==1 || type==6 || type==7) {
            if(!sym || !resolve(o,sym,&v))return 0;
            if(type==1)v+=(uintptr_t)r[i].add;
        } else return 0;
        *dst=v;
    }
    return 1;
}
static int symbol_count(struct object *o,uint64_t hash,uint64_t gnu) {
    if(hash) {
        const uint32_t *h=at(o,hash,8,4);
        if(!h || !h[0] || !h[1] || h[1]>MAX_SYMBOLS)return 0;
        o->nsym=h[1];return 1;
    }
    const uint32_t *h=at(o,gnu,16,4);
    if(!gnu || !h || !h[0] || !h[2] || h[0]>MAX_SYMBOLS || h[1]>MAX_SYMBOLS || h[2]>MAX_SYMBOLS)return 0;
    uint64_t buckets=gnu+16+(uint64_t)h[2]*8;
    const uint32_t *b=at(o,buckets,(uint64_t)h[0]*4,4);
    if(!b)return 0;
    uint32_t max=0;
    for(unsigned i=0;i<h[0];i++)if(b[i]>max)max=b[i];
    if(!max){o->nsym=h[1];return 1;}
    if(max<h[1] || max>=MAX_SYMBOLS)return 0;
    uint64_t chain=buckets+(uint64_t)h[0]*4;
    for(unsigned i=max;i<MAX_SYMBOLS;i++) {
        const uint32_t *v=at(o,chain+(uint64_t)(i-h[1])*4,4,4);
        if(!v)return 0;
        if(*v&1U){o->nsym=i+1;return 1;}
    }
    return 0;
}
static int load_object(struct object *o,const char *path,int flags,unsigned depth);
static void release(struct object *o);
static struct object *open_object(const char *name,int flags,unsigned depth) {
    if(depth>=MAX_OBJECTS || !name || !*name)return NULL;
    char path[256];int len;
    if(strchr(name,'/'))len=snprintf(path,sizeof path,"%s",name);
    else len=snprintf(path,sizeof path,"/lib/%s",name);
    if(len<0 || (size_t)len>=sizeof path)return NULL;
    for(unsigned i=0;i<MAX_OBJECTS;i++)if(objects[i].state &&
        (!strcmp(objects[i].path,path) || (!strchr(name,'/') && !strcmp(objects[i].name,name)))) {
        if(objects[i].state!=2)return NULL; /* reject dependency cycles */
        objects[i].refs++;
        if(flags&RTLD_GLOBAL)objects[i].global=1;
        return &objects[i];
    }
    struct object *o=NULL;
    for(unsigned i=0;i<MAX_OBJECTS;i++)if(!objects[i].state){o=&objects[i];break;}
    if(!o)return NULL;
    memset(o,0,sizeof *o);o->state=1;o->refs=1;o->global=!!(flags&RTLD_GLOBAL);
    strcpy(o->path,path);
    if(!load_object(o,path,flags,depth)) {release(o);return NULL;}
    o->state=2;return o;
}
static int function_valid(struct object *o,uintptr_t p) {
    return p>=(uintptr_t)o->base && range(o,p-(uintptr_t)o->base,1,1);
}
static int call_array(struct object *o,uint64_t va,uint64_t bytes,int reverse,int check) {
    if(!bytes)return 1;
    if(bytes%8 || bytes/8>1024)return 0;
    uintptr_t *v=at(o,va,bytes,4);
    if(!v)return 0;
    for(size_t i=0;i<bytes/8;i++) {
        uintptr_t f=v[reverse?bytes/8-1-i:i];
        if(!f || f==UINTPTR_MAX)continue;
        if(!function_valid(o,f))return 0;
    }
    if(!check)for(size_t i=0;i<bytes/8;i++) {
        uintptr_t f=v[reverse?bytes/8-1-i:i];
        if(f && f!=UINTPTR_MAX)((void (*)(void))f)();
    }
    return 1;
}
static int protect(struct object *o) {
    for(size_t i=0;i<o->length/PAGE;) {
        unsigned char mode=o->prot[i];size_t j=i+1;
        while(j<o->length/PAGE && o->prot[j]==mode)j++;
        int p=PROT_READ;
        if(mode&2)p|=PROT_WRITE;
        if(mode&1)p|=PROT_EXEC;
        if(mprotect(o->start+i*PAGE,(j-i)*PAGE,p)<0)return 0;
        i=j;
    }
    return 1;
}
static int load_object(struct object *o,const char *path,int flags,unsigned depth) {
    int fd=open(path,O_RDONLY);
    if(fd<0)return 0;
    struct stat st;struct ehdr h;
    int ok=0;uint64_t low=UINT64_MAX,high=0;
    if(fstat(fd,&st)<0 || st.st_size<0 || !file_read(fd,0,&h,sizeof h) ||
       memcmp(h.ident,"\177ELF",4) || h.ident[4]!=2 || h.ident[5]!=1 ||
       h.ident[6]!=1 || h.type!=3 || h.machine!=62 || h.version!=1 ||
       h.phsize!=sizeof(struct phdr) || !h.phnum || h.phnum>MAX_PHDRS ||
       h.phoff>(uint64_t)st.st_size || (uint64_t)h.phnum*h.phsize>(uint64_t)st.st_size-h.phoff)
        goto done;
    o->nph=h.phnum;
    if(!file_read(fd,h.phoff,o->ph,o->nph*sizeof(struct phdr)))goto done;
    for(unsigned i=0;i<o->nph;i++) {
        struct phdr *p=&o->ph[i];
        if(p->type==7 && p->memsz)goto done; /* TLS requires a new module ID */
        if(p->type!=1 || !p->memsz)continue;
        uint64_t end;
        if(p->filesz>p->memsz || p->off>(uint64_t)st.st_size ||
           p->filesz>(uint64_t)st.st_size-p->off || (p->flags&3)==3 ||
           (p->flags&~7U) || !add_ok(p->va,p->memsz,&end) || end>UINT64_MAX-(PAGE-1))goto done;
        uint64_t start=p->va&~(PAGE-1);end=(end+PAGE-1)&~(PAGE-1);
        if(start<low)low=start;
        if(end>high)high=end;
    }
    if(low!=0 || high<=low || high-low>MAX_PAGES*PAGE)goto done;
    o->length=(size_t)(high-low);
    o->start=mmap(NULL,o->length,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(o->start==MAP_FAILED){o->start=NULL;goto done;}
    o->base=(unsigned char *)((uintptr_t)o->start-(uintptr_t)low);
    const struct phdr *dynamic=NULL;
    for(unsigned i=0;i<o->nph;i++) {
        const struct phdr *p=&o->ph[i];
        if(p->type==2){if(dynamic)goto done;dynamic=p;}
        if(p->type!=1 || !p->memsz)continue;
        size_t first=(size_t)((p->va-low)/PAGE),last=(size_t)((p->va-low+p->memsz-1)/PAGE);
        for(size_t j=first;j<=last;j++) {
            if(o->prot[j] && o->prot[j]!=p->flags)goto done;
            o->prot[j]=(unsigned char)p->flags;
        }
        if(p->filesz && !file_read(fd,p->off,o->base+p->va,(size_t)p->filesz))goto done;
    }
    if(!dynamic || dynamic->memsz%sizeof(struct dyn) || dynamic->memsz>65536)goto done;
    const struct dyn *d=at(o,dynamic->va,dynamic->memsz,4);
    if(!d)goto done;
    uint64_t hash=0,gnu=0,needed[MAX_DEPS],soname=UINT64_MAX;
    unsigned count=0;int ended=0;
    for(size_t i=0;i<dynamic->memsz/sizeof *d;i++) {
        uint64_t v=d[i].val;
        switch(d[i].tag) {
        case 0:ended=1;break;
        case 1:if(count==MAX_DEPS)goto done;needed[count++]=v;break;
        case 2:o->pltsz=v;break;
        case 4:hash=v;break;
        case 5:o->strtab=v;break;
        case 6:o->symtab=v;break;
        case 7:o->rela=v;break;
        case 8:o->relasz=v;break;
        case 9:if(v!=sizeof(struct rela))goto done;break;
        case 10:o->strsz=v;break;
        case 11:if(v!=sizeof(struct sym))goto done;break;
        case 12:o->init=v;break;
        case 13:o->fini=v;break;
        case 14:soname=v;break;
        case 17:case 18:case 19:case 35:case 36:case 37:
            if(v)goto done;
            break; /* REL and packed RELR unsupported */
        case 22:goto done; /* DT_TEXTREL */
        case 20:if(v!=7)goto done;break; /* PLT must use RELA */
        case 23:o->plt=v;break;
        case 25:o->ia=v;break;
        case 26:o->fa=v;break;
        case 27:o->iasz=v;break;
        case 28:o->fasz=v;break;
        case 0x6ffffef5:gnu=v;break;
        case 0x6ffffff0:case 0x6ffffffc:case 0x6ffffffe:
            if(v)goto done;
            break; /* symbol versioning */
        default:break;
        }
        if(ended)break;
    }
    if(!ended || !o->strtab || !o->strsz || !o->symtab ||
       !at(o,o->strtab,o->strsz,4) || !symbol_count(o,hash,gnu))goto done;
    const char *base=strrchr(path,'/');base=base?base+1:path;
    if(soname!=UINT64_MAX)base=string_at(o,soname);
    if(!base || strlen(base)>=sizeof o->name)goto done;
    strcpy(o->name,base);
    for(unsigned i=0;i<count;i++) {
        const char *name=string_at(o,needed[i]);
        if(!name || !*name || strchr(name,'/'))goto done;
        struct object *dep=open_object(name,flags&RTLD_GLOBAL,depth+1);
        if(!dep)goto done;
        o->deps[o->ndeps++]=dep;
    }
    if(!relocate(o,o->rela,o->relasz) || !relocate(o,o->plt,o->pltsz) ||
       !call_array(o,o->ia,o->iasz,0,1) || !call_array(o,o->fa,o->fasz,1,1) ||
       (o->init && !function_valid(o,(uintptr_t)o->base+o->init)) ||
       (o->fini && !function_valid(o,(uintptr_t)o->base+o->fini)) || !protect(o))goto done;
    if(o->init)((void (*)(void))(o->base+o->init))();
    if(!call_array(o,o->ia,o->iasz,0,0))goto done;
    ok=1;
done:
    close(fd);return ok;
}
static void release(struct object *o) {
    if(!o || !o->state || !o->refs || --o->refs)return;
    if(o->state==2) {
        (void)call_array(o,o->fa,o->fasz,1,0);
        if(o->fini)((void (*)(void))(o->base+o->fini))();
    }
    for(unsigned i=o->ndeps;i>0;i--)release(o->deps[i-1]);
    if(o->start)munmap(o->start,o->length);
    memset(o,0,sizeof *o);
}
static struct object *handle(void *p) {
    for(unsigned i=0;i<MAX_OBJECTS;i++)if(p==&objects[i] && objects[i].state==2)return &objects[i];
    return NULL;
}
void *dlopen(const char *path,int flags) {
    error_pending=0;
    if(!path || (flags&~(RTLD_NOW|RTLD_LAZY|RTLD_GLOBAL)) ||
       ((flags&3)!=RTLD_NOW && (flags&3)!=RTLD_LAZY)) {
        error("invalid dlopen arguments");return NULL;
    }
    lock();struct object *o=open_object(path,flags,0);unlock();
    if(!o)error("cannot load ELF plugin or dependency");
    return o;
}
void *dlsym(void *p,const char *name) {
    error_pending=0;
    if(!name || !*name){error("invalid symbol name");return NULL;}
    lock();uintptr_t value=0;int found=0;
    if(p==RTLD_DEFAULT) {
        for(unsigned i=0;i<MAX_OBJECTS && !found;i++)if(objects[i].state==2 && objects[i].global) {
            int weak=0;found=find_symbol(&objects[i],name,&value,&weak);
        }
    } else {
        struct object *o=handle(p);
        if(o)found=search(o,name,&value,0);
    }
    unlock();
    if(!found)error("symbol or handle not found");
    return found?(void *)value:NULL;
}
int dlclose(void *p) {
    error_pending=0;lock();struct object *o=handle(p);
    if(o)release(o);
    unlock();
    if(!o){error("invalid dlclose handle");return -1;}
    return 0;
}
