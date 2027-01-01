/* Eager ELF64 AMD64 plugin loader for position-independent DSOs.
 * Runtime TLS and symbol versions are supported. PLT binding is eager.
 * All mappings obey W^X. The kernel loader handles startup modules. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <dlfcn.h>
#include <link.h>
#include <sys/auxv.h>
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
#include "../../../include/elf_relr.h"
#include "../../../include/unwind_abi.h"

/* Limits apply to recursion and untrusted ELF metadata, not to the number
 * of simultaneously open independent libraries. */
#define MAX_DEPTH 256
#define MAX_DEPS 1024
#define MAX_PAGES (VM_LIBRARY_MAX_BYTES / PAGE)
#define VM_LIBRARY_MAX_BYTES (32UL*1024UL*1024UL)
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
    struct object *next;
    unsigned state,refs,global,ndeps;
    struct object **deps;
    char path[256],name[256];
    struct link_map map;
    unsigned char *base,*start;size_t length;
    struct phdr ph[MAX_PHDRS];unsigned nph;
    uint64_t strtab,strsz,symtab,nsym,rela,relasz,plt,pltsz,init,fini,ia,iasz,fa,fasz;
    uint64_t relr,relrsz,relrent;
    unsigned relr_tags;
    uint64_t versym,verdef,verneed;
    unsigned verdef_count,verneed_count;
    uintptr_t tls_id;
    uint64_t tls_va,tls_filesz,tls_size,tls_align;
    int nodelete;
    unsigned char *prot;
};
static struct object *objects;
static struct object *startup;
static unsigned startup_count;
extern void *__tls_get_addr(uintptr_t *);
static uintptr_t next_tls_id=1;
#define DYNAMIC_TLS_BIT ((uintptr_t)1 << (8*sizeof(uintptr_t)-1))
struct thread_tls_entry {
    struct thread_tls_entry *next;
    uintptr_t id;
    size_t size;
    void *data;
};
static __thread struct thread_tls_entry *thread_tls;
static pthread_key_t tls_key;
static pthread_once_t tls_once=PTHREAD_ONCE_INIT;
static int tls_key_ready;
static void lock(void);
static void unlock(void);
static int init_startup(void);
static int contains(const struct object *,uintptr_t);
static void tls_destroy(void *p) {
    struct thread_tls_entry *e=p;
    while(e) {
        struct thread_tls_entry *next=e->next;
        free(e->data);free(e);e=next;
    }
    thread_tls=NULL;
}
static void tls_key_init(void) {tls_key_ready=!pthread_key_create(&tls_key,tls_destroy);}
/* Called by the musl __tls_get_addr adapter. Each thread receives an
 * independent copy. IDs are never reused, including after dlclose. */
void *__kilons_dynamic_tls(uintptr_t *index) {
    if(!index || !(index[0]&DYNAMIC_TLS_BIT))return NULL;
    for(struct thread_tls_entry *e=thread_tls;e;e=e->next)
        if(e->id==index[0])return index[1]<e->size?
            (unsigned char *)e->data+index[1]:NULL;
    pthread_once(&tls_once,tls_key_init);
    if(!tls_key_ready)return NULL;
    lock();
    struct object *o=objects;
    while(o && (o->state!=2 || o->tls_id!=index[0]))o=o->next;
    if(!o || index[1]>=o->tls_size) {unlock();return NULL;}
    struct thread_tls_entry *e=calloc(1,sizeof *e);
    if(e) {
        size_t align=o->tls_align<sizeof(void *)?sizeof(void *):(size_t)o->tls_align;
        size_t bytes=((size_t)o->tls_size+align-1)&~(align-1);
        e->data=aligned_alloc(align,bytes);
        if(e->data)memset(e->data,0,bytes);
    }
    if(!e || !e->data) {free(e);unlock();return NULL;}
    if(o->tls_filesz)memcpy(e->data,o->base+o->tls_va,(size_t)o->tls_filesz);
    e->id=index[0];e->size=(size_t)o->tls_size;e->next=thread_tls;
    if(pthread_setspecific(tls_key,e)) {free(e->data);free(e);unlock();return NULL;}
    thread_tls=e;unlock();
    return (unsigned char *)e->data+index[1];
}
static void *plugin_tls_address(uintptr_t *index) {
    return __kilons_dynamic_tls(index);
}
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
    return (void *)((uintptr_t)o->base+va);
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
struct verneed {uint16_t version,count;uint32_t file,aux,next;};
struct vernaux {uint32_t hash;uint16_t flags,index;uint32_t name,next;};
struct verdef {uint16_t version,flags,index,count;uint32_t hash,aux,next;};
struct verdaux {uint32_t name,next;};
/* NULL version means an unversioned symbol. Return -1 for malformed tables. */
static int symbol_version(const struct object *o,uint64_t sym,const char **name,int *version_hidden) {
    *name=NULL;*version_hidden=0;
    if(!o->versym)return 0;
    if(sym>=o->nsym || o->versym>UINT64_MAX-sym*2)return -1;
    const uint16_t *v=at(o,o->versym+sym*2,2,4);
    if(!v)return -1;
    unsigned index=*v&0x7fffU;*version_hidden=!!(*v&0x8000U);
    if(index<2)return 0;
    uint64_t pos=o->verdef;
    for(unsigned i=0;i<o->verdef_count;i++) {
        const struct verdef *d=at(o,pos,sizeof *d,4);
        if(!d || d->version!=1 || !d->count || !d->aux || pos>UINT64_MAX-d->aux)return -1;
        const struct verdaux *a=at(o,pos+d->aux,sizeof *a,4);
        if(!a)return -1;
        if((d->index&0x7fffU)==index) {
            *name=string_at(o,a->name);return *name?1:-1;
        }
        if(i+1<o->verdef_count && (!d->next || pos>UINT64_MAX-d->next))return -1;
        pos+=d->next;
    }
    pos=o->verneed;
    for(unsigned i=0;i<o->verneed_count;i++) {
        const struct verneed *d=at(o,pos,sizeof *d,4);
        if(!d || d->version!=1 || !d->count || d->count>256 || !d->aux ||
           pos>UINT64_MAX-d->aux)return -1;
        uint64_t aux=pos+d->aux;
        for(unsigned j=0;j<d->count;j++) {
            const struct vernaux *a=at(o,aux,sizeof *a,4);
            if(!a)return -1;
            if((a->index&0x7fffU)==index) {
                *name=string_at(o,a->name);return *name?1:-1;
            }
            if(j+1<d->count && (!a->next || aux>UINT64_MAX-a->next))return -1;
            aux+=a->next;
        }
        if(i+1<o->verneed_count && (!d->next || pos>UINT64_MAX-d->next))return -1;
        pos+=d->next;
    }
    return -1;
}
static int find_symbol(const struct object *o,const char *name,const char *version,
                       uintptr_t *value,int *weak,const struct sym **found) {
    for(uint64_t i=1;i<o->nsym;i++) {
        const struct sym *s=symbol(o,i);
        if(!s)return 0;
        unsigned bind=s->info>>4,visibility=s->other&3U;
        if(!s->section || (bind!=1 && bind!=2) || visibility==1 || visibility==2)continue;
        const char *text=string_at(o,s->name);
        if(!text || strcmp(text,name))continue;
        const char *defined;int version_hidden;
        if(symbol_version(o,i,&defined,&version_hidden)<0)continue;
        if(version ? (!defined || strcmp(version,defined)) : version_hidden)continue;
        if((s->info&15U)==6 || s->section==0xfff1)*value=(uintptr_t)s->value;
        else {
            void *p=at(o,s->value,s->size?s->size:1,0);
            if(!p)continue;
            *value=(uintptr_t)p;
        }
        *weak=bind==2;
        if(found)*found=s;
        if(!*weak)return 1;
    }
    return *weak;
}
/* Dependency cycles are rejected while loading, so the published graph is
 * acyclic. Bound traversal depth for hostile input. */
static int search(const struct object *o,const char *name,const char *version,uintptr_t *value,unsigned depth) {
    if(depth>=MAX_DEPTH)return 0;
    int weak=0;
    if(find_symbol(o,name,version,value,&weak,NULL))return 1;
    for(unsigned i=0;i<o->ndeps;i++)if(search(o->deps[i],name,version,value,depth+1))return 1;
    return 0;
}
static int lookup_public(const struct object *o,const char *name,uintptr_t *value,unsigned depth) {
    if(depth>=MAX_DEPTH)return 0;
    int weak=0;const struct sym *s=NULL;
    if(find_symbol(o,name,NULL,value,&weak,&s)) {
        if((s->info&15U)==6) {
            uintptr_t index[2]={o->tls_id,s->value};
            if(!index[0])return 0;
            void *p=(index[0]&DYNAMIC_TLS_BIT)?__kilons_dynamic_tls(index):__tls_get_addr(index);
            if(!p)return 0;
            *value=(uintptr_t)p;
        }
        return 1;
    }
    for(unsigned i=0;i<o->ndeps;i++)
        if(lookup_public(o->deps[i],name,value,depth+1))return 1;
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
    /* Compiler-generated general-dynamic TLS calls this runtime entry. */
    if(!strcmp(name,"__tls_get_addr")) {
        *value=(uintptr_t)plugin_tls_address;return 1;
    }
    const char *version;int version_hidden;
    if(symbol_version(o,index,&version,&version_hidden)<0)return 0;
    if(init_startup())for(unsigned i=0;i<startup_count;i++) {
        int weak=0;
        if(find_symbol(&startup[i],name,version,value,&weak,NULL))return 1;
    }
    for(struct object *obj=objects;obj;obj=obj->next)if(obj->state==2 && obj->global) {
        int weak=0;
        if(find_symbol(obj,name,version,value,&weak,NULL))return 1;
    }
    if(search(o,name,version,value,0))return 1;
    if((s->info>>4)==2){*value=0;return 1;}
    return 0;
}
static int relr_read(void *ctx,uint64_t va,uint64_t *word) {
    struct object *o=ctx;const void *p=at(o,va,8,4);
    if(!p)return 0;
    memcpy(word,p,8);return 1;
}
static int relr_apply(void *ctx,uint64_t va) {
    struct object *o=ctx;void *p=at(o,va,8,2);uint64_t value;
    if(!p)return 0;
    memcpy(&value,p,8);value+=(uintptr_t)o->base;memcpy(p,&value,8);
    return 1;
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
        } else if(type==16 || type==17) {
            const struct sym *s=sym?symbol(o,sym):NULL;
            struct object *owner=o;
            if(s && !s->section) {
                const char *name=string_at(o,s->name),*version;int version_hidden;
                if(!name || symbol_version(o,sym,&version,&version_hidden)<0)return 0;
                owner=NULL;
                for(struct object *p=objects;p;p=p->next) {
                    int weak=0;uintptr_t found;
                    const struct sym *candidate=NULL;
                    if(p->state==2 && find_symbol(p,name,version,&found,&weak,&candidate)) {
                        owner=p;s=candidate;break;
                    }
                }
                if(!owner)return 0;
            }
            if(!owner->tls_id || (sym && (!s || (s->info&15U)!=6)))return 0;
            v=type==16?owner->tls_id:(s?s->value:0)+(uintptr_t)r[i].add;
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
/* The kernel publishes the validated startup ELF headers. Keep a separate
 * lifetime for these objects, which remain mapped until process exit. */
static int init_startup(void) {
    if(startup)return 1;
    const struct kilons_elf_catalog *c=(void *)getauxval(KILONS_AT_ELF_IMAGES);
    if(!c || !c->count || c->count>64)return 0;
    struct object *v=calloc((size_t)c->count,sizeof *v);
    if(!v)return 0;
    for(unsigned i=0;i<c->count;i++) {
        const struct kilons_elf_image *im=&c->images[i];
        struct object *o=&v[i];
        if(!im->phdr || !im->phnum || im->phnum>MAX_PHDRS ||
           !memchr(im->name,0,sizeof im->name))goto fail;
        o->base=(void *)(uintptr_t)im->base;o->nph=(unsigned)im->phnum;
        o->tls_id=im->tls_id;o->state=2;o->global=o->nodelete=o->refs=1;
        memcpy(o->ph,(void *)(uintptr_t)im->phdr,o->nph*sizeof(struct phdr));
        if(i && !strchr(im->name,'/')) {
            int n=snprintf(o->path,sizeof o->path,"/lib/%s",im->name);
            if(n<0 || (size_t)n>=sizeof o->path)goto fail;
        } else strcpy(o->path,im->name);
        const char *name=strrchr(im->name,'/');name=name?name+1:im->name;
        if(strlen(name)>=sizeof o->name)goto fail;
        strcpy(o->name,name);
        uint64_t hash=0,gnu=0;
        for(unsigned j=0;j<o->nph;j++)if(o->ph[j].type==2) {
            const struct phdr *p=&o->ph[j];
            if(p->memsz%sizeof(struct dyn) || p->memsz>65536)goto fail;
            const struct dyn *d=at(o,p->va,p->memsz,4);
            if(!d)goto fail;
            for(size_t k=0;k<p->memsz/sizeof *d && d[k].tag;k++) {
                uint64_t x=d[k].val;
                switch(d[k].tag) {
                case 4:hash=x;break;
                case 5:o->strtab=x;break;
                case 6:o->symtab=x;break;
                case 10:o->strsz=x;break;
                case 0x6ffffef5:gnu=x;break;
                case 0x6ffffff0:o->versym=x;break;
                case 0x6ffffffc:o->verdef=x;break;
                case 0x6ffffffd:if(x>256)goto fail;o->verdef_count=x;break;
                case 0x6ffffffe:o->verneed=x;break;
                case 0x6fffffff:if(x>256)goto fail;o->verneed_count=x;break;
                default:break;
                }
            }
        }
        if(o->symtab && (!o->strtab || !o->strsz || !symbol_count(o,hash,gnu)))goto fail;
    }
    startup=v;startup_count=(unsigned)c->count;return 1;
fail:
    free(v);return 0;
}
static int load_object(struct object *o,const char *path,int flags,unsigned depth);
static void release(struct object *o);
static struct object *open_object(const char *name,int flags,unsigned depth) {
    if(depth>=MAX_DEPTH || !name || !*name)return NULL;
    char path[256];int len;
    if(strchr(name,'/'))len=snprintf(path,sizeof path,"%s",name);
    else len=snprintf(path,sizeof path,"/lib/%s",name);
    if(len<0 || (size_t)len>=sizeof path)return NULL;
    for(struct object *obj=objects;obj;obj=obj->next)if(obj->state &&
        (!strcmp(obj->path,path) || (!strchr(name,'/') && !strcmp(obj->name,name)))) {
        if(obj->state!=2 || obj->refs==UINT32_MAX)return NULL;
        obj->refs++;
        if(flags&RTLD_GLOBAL)obj->global=1;
        return obj;
    }
    struct object *o=calloc(1,sizeof *o);
    if(!o)return NULL;
    o->state=1;o->refs=1;o->global=!!(flags&RTLD_GLOBAL);
    /* Preserve insertion order for global symbol lookup. */
    struct object **tail=&objects;while(*tail)tail=&(*tail)->next;
    *tail=o;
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
    uint64_t *needed=NULL;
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
        if(p->type==7 && p->memsz) {
            if(o->tls_size || p->filesz>p->memsz || p->memsz>1024U*1024U ||
               p->off>(uint64_t)st.st_size || p->filesz>(uint64_t)st.st_size-p->off ||
               (p->align && ((p->align&(p->align-1)) || p->align>PAGE)))goto done;
            if(!next_tls_id || next_tls_id>=DYNAMIC_TLS_BIT)goto done;
            o->tls_id=DYNAMIC_TLS_BIT|next_tls_id++;
            o->tls_va=p->va;o->tls_filesz=p->filesz;o->tls_size=p->memsz;
            o->tls_align=p->align?p->align:1;
        }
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
    o->prot=calloc(o->length/PAGE,1);
    if(!o->prot)goto done;
    o->start=mmap(NULL,o->length,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(o->start==MAP_FAILED){o->start=NULL;goto done;}
    o->base=(unsigned char *)((uintptr_t)o->start-(uintptr_t)low);
    if(o->tls_filesz && !range(o,o->tls_va,o->tls_filesz,4))goto done;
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
    uint64_t hash=0,gnu=0,soname=UINT64_MAX;
    unsigned count=0;int ended=0;
    for(size_t i=0;i<dynamic->memsz/sizeof *d;i++) {
        uint64_t v=d[i].val;
        switch(d[i].tag) {
        case 0:ended=1;break;
        case 1:
            if(count==MAX_DEPS)goto done;
            if(!needed && !(needed=calloc(MAX_DEPS,sizeof *needed)))goto done;
            needed[count++]=v;break;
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
        case 17:case 18:case 19:
            if(v)goto done;
            break; /* REL is unsupported */
        case 35:if(o->relr_tags&1)goto done;o->relr_tags|=1;o->relrsz=v;break;
        case 36:if(o->relr_tags&2)goto done;o->relr_tags|=2;o->relr=v;break;
        case 37:if(o->relr_tags&4)goto done;o->relr_tags|=4;o->relrent=v;break;
        case 22:goto done; /* DT_TEXTREL */
        case 20:if(v!=7)goto done;break; /* PLT must use RELA */
        case 23:o->plt=v;break;
        case 25:o->ia=v;break;
        case 26:o->fa=v;break;
        case 27:o->iasz=v;break;
        case 28:o->fasz=v;break;
        case 0x6ffffef5:gnu=v;break;
        case 0x6ffffff0:o->versym=v;break;
        case 0x6ffffffc:o->verdef=v;break;
        case 0x6ffffffd:if(v>256)goto done;o->verdef_count=(unsigned)v;break;
        case 0x6ffffffe:o->verneed=v;break;
        case 0x6fffffff:if(v>256)goto done;o->verneed_count=(unsigned)v;break;
        default:break;
        }
        if(ended)break;
    }
    if(o->relr_tags && (o->relr_tags!=7 || o->relrent!=8 ||
       (o->relrsz && !o->relr)))goto done;
    if(!ended || !o->strtab || !o->strsz || !o->symtab ||
       !at(o,o->strtab,o->strsz,4) || !symbol_count(o,hash,gnu))goto done;
    if(!!o->verdef!=!!o->verdef_count || !!o->verneed!=!!o->verneed_count ||
       ((o->verdef || o->verneed) && !o->versym))goto done;
    if(count && !(o->deps=calloc(count,sizeof *o->deps)))goto done;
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
    if((o->relrsz && !elf_relr_walk(o,o->relr,o->relrsz,relr_read,relr_apply)) ||
       !relocate(o,o->rela,o->relasz) || !relocate(o,o->plt,o->pltsz) ||
       !call_array(o,o->ia,o->iasz,0,1) || !call_array(o,o->fa,o->fasz,1,1) ||
       (o->init && !function_valid(o,(uintptr_t)o->base+o->init)) ||
       (o->fini && !function_valid(o,(uintptr_t)o->base+o->fini)) || !protect(o))goto done;
    o->state=2; /* TLS access from constructors is now valid. */
    if(o->init)((void (*)(void))(o->base+o->init))();
    if(!call_array(o,o->ia,o->iasz,0,0))goto done;
    ok=1;
done:
    free(needed);close(fd);return ok;
}
static void release(struct object *o) {
    if(!o || !o->state || !o->refs || --o->refs)return;
    if(o->nodelete){o->refs=1;return;}
    if(o->state==2) {
        (void)call_array(o,o->fa,o->fasz,1,0);
        if(o->fini)((void (*)(void))(o->base+o->fini))();
    }
    for(unsigned i=o->ndeps;i>0;i--)release(o->deps[i-1]);
    if(o->start)munmap(o->start,o->length);
    struct object **link=&objects;
    while(*link && *link!=o)link=&(*link)->next;
    if(*link)*link=o->next;
    free(o->deps);free(o->prot);free(o);
}
static struct object *handle(void *p) {
    if(init_startup())for(unsigned i=0;i<startup_count;i++)if(p==&startup[i])return &startup[i];
    for(struct object *o=objects;o;o=o->next)if(p==o && o->state==2)return o;
    return NULL;
}
void *dlopen(const char *path,int flags) {
    error_pending=0;
    if((flags&~(RTLD_NOW|RTLD_LAZY|RTLD_GLOBAL|RTLD_NOLOAD|RTLD_NODELETE)) ||
       ((flags&3)!=RTLD_NOW && (flags&3)!=RTLD_LAZY)) {
        error("invalid dlopen arguments");return NULL;
    }
    lock();struct object *o=NULL;
    if(init_startup()) {
        for(unsigned i=0;i<startup_count;i++)if(!path ||
            !strcmp(path,startup[i].path) || !strcmp(path,startup[i].name)) {o=&startup[i];break;}
    }
    if(!path) {
        if(!o)error("main executable metadata unavailable");
    } else if(o) {
        /* Startup objects cannot be unloaded. */
    } else if(flags&RTLD_NOLOAD) {
        for(struct object *p=objects;p;p=p->next)
            if(p->state==2 && (!strcmp(p->path,path) || (!strchr(path,'/') && !strcmp(p->name,path))) &&
               p->refs<UINT32_MAX) {o=p;p->refs++;break;}
    } else o=open_object(path,flags,0);
    if(o) {
        if(flags&RTLD_GLOBAL)o->global=1;
        if(flags&RTLD_NODELETE)o->nodelete=1;
    }
    unlock();
    if(!o)error("cannot load ELF plugin or dependency");
    return o;
}
void *dlsym(void *p,const char *name) {
    uintptr_t caller=(uintptr_t)__builtin_return_address(0);
    error_pending=0;
    if(!name || !*name){error("invalid symbol name");return NULL;}
    lock();uintptr_t value=0;int found=0;
    if(p==RTLD_NEXT) {
        int passed=0;
        if(init_startup())for(unsigned i=0;i<startup_count && !found;i++) {
            struct object *o=&startup[i];
            if(passed) {int weak=0;found=find_symbol(o,name,NULL,&value,&weak,NULL);}
            else if(contains(o,caller))passed=1;
        }
        for(struct object *o=objects;o && !found;o=o->next)if(o->state==2) {
            if(passed && o->global){int weak=0;found=find_symbol(o,name,NULL,&value,&weak,NULL);}
            else if(contains(o,caller))passed=1;
        }
    } else if(p==RTLD_DEFAULT) {
        if(init_startup())for(unsigned i=0;i<startup_count && !found;i++)
            found=lookup_public(&startup[i],name,&value,0);
        for(struct object *o=objects;o && !found;o=o->next)if(o->state==2 && o->global) {
            found=lookup_public(o,name,&value,0);
        }
    } else {
        struct object *o=handle(p);
        if(o && startup && o==&startup[0]) {
            for(unsigned i=0;i<startup_count && !found;i++)
                found=lookup_public(&startup[i],name,&value,0);
            for(struct object *q=objects;q && !found;q=q->next)
                if(q->state==2 && q->global)found=lookup_public(q,name,&value,0);
        } else if(o)found=lookup_public(o,name,&value,0);
    }
    unlock();
    if(!found)error("symbol or handle not found");
    return found?(void *)value:NULL;
}
int dlclose(void *p) {
    error_pending=0;lock();struct object *o=handle(p);
    int is_startup=startup && (uintptr_t)o>=(uintptr_t)startup &&
        (uintptr_t)o<(uintptr_t)(startup+startup_count);
    if(o && !is_startup)release(o);
    unlock();
    if(!o){error("invalid dlclose handle");return -1;}
    return 0;
}

static int contains(const struct object *o,uintptr_t address) {
    uintptr_t base=(uintptr_t)o->base;
    return address>=base && range(o,address-base,1,0);
}
static void fill_link_map(struct object *o) {
    o->map=(struct link_map){.l_addr=(uintptr_t)o->base,.l_name=o->path};
    for(unsigned i=0;i<o->nph;i++)if(o->ph[i].type==2) {
        o->map.l_ld=(ElfW(Dyn) *)at(o,o->ph[i].va,o->ph[i].memsz,4);
        break;
    }
}
int dlinfo(void *p,int request,void *arg) {
    error_pending=0;lock();
    struct object *target=handle(p),*previous=NULL;
    if(!target || !arg || request!=RTLD_DI_LINKMAP) {
        unlock();error("invalid dlinfo request");return -1;
    }
    if(init_startup())for(unsigned i=0;i<startup_count;i++) {
        struct object *o=&startup[i];fill_link_map(o);
        if(previous){previous->map.l_next=&o->map;o->map.l_prev=&previous->map;}
        previous=o;
    }
    for(struct object *o=objects;o;o=o->next)if(o->state==2) {
        fill_link_map(o);
        if(previous){previous->map.l_next=&o->map;o->map.l_prev=&previous->map;}
        previous=o;
    }
    *(struct link_map **)arg=&target->map;
    unlock();return 0;
}
int __kilons_dladdr(const void *address,Dl_info *info) {
    if(!info)return 0;
    uintptr_t pc=(uintptr_t)address;
    lock();struct object *o=NULL;
    if(init_startup())for(unsigned i=0;i<startup_count;i++)
        if(contains(&startup[i],pc)){o=&startup[i];break;}
    for(struct object *p=objects;!o && p;p=p->next)
        if(p->state==2 && contains(p,pc))o=p;
    if(o) {
        uintptr_t low=UINTPTR_MAX,best=0;const struct sym *selected=NULL;
        for(unsigned i=0;i<o->nph;i++)if(o->ph[i].type==1 && o->ph[i].memsz) {
            uintptr_t a=(uintptr_t)o->base+o->ph[i].va;if(a<low)low=a;
        }
        for(uint64_t i=1;i<o->nsym;i++) {
            const struct sym *s=symbol(o,i);
            if(!s || !s->section || (s->info&15U)==6 || (s->info&15U)>2)continue;
            uintptr_t a=(uintptr_t)o->base+s->value;
            if(a<=pc && a>=best && (!s->size || pc-a<s->size) && string_at(o,s->name))
                {best=a;selected=s;}
        }
        *info=(Dl_info){.dli_fname=o->path,.dli_fbase=(void *)low,
            .dli_sname=selected?string_at(o,selected->name):NULL,
            .dli_saddr=selected?(void *)best:NULL};
    }
    unlock();return o!=NULL;
}
int __kilons_dl_iterate_phdr(int (*callback)(struct dl_phdr_info *,size_t,void *),void *data) {
    if(!callback)return 0;
    lock();int rc=0;
    if(init_startup())for(unsigned i=0;i<startup_count && !rc;i++) {
        struct object *o=&startup[i];
        struct dl_phdr_info info={.dlpi_addr=(uintptr_t)o->base,.dlpi_name=o->path,
            .dlpi_phdr=(const ElfW(Phdr) *)o->ph,.dlpi_phnum=o->nph,
            .dlpi_tls_modid=o->tls_id};
        if(o->tls_id) {uintptr_t index[2]={o->tls_id,0};info.dlpi_tls_data=__tls_get_addr(index);}
        rc=callback(&info,sizeof info,data);
    }
    for(struct object *o=objects;o && !rc;o=o->next)if(o->state==2) {
        struct dl_phdr_info info={.dlpi_addr=(uintptr_t)o->base,.dlpi_name=o->path,
            .dlpi_phdr=(const ElfW(Phdr) *)o->ph,.dlpi_phnum=o->nph,.dlpi_tls_modid=o->tls_id};
        for(struct thread_tls_entry *t=thread_tls;t;t=t->next)
            if(t->id==o->tls_id){info.dlpi_tls_data=t->data;break;}
        rc=callback(&info,sizeof info,data);
    }
    unlock();return rc;
}
#ifndef KILONS_LOADER_HOST_TEST
int dladdr(const void *address,Dl_info *info) {return __kilons_dladdr(address,info);}
int dl_iterate_phdr(int (*callback)(struct dl_phdr_info *,size_t,void *),void *data) {
    return __kilons_dl_iterate_phdr(callback,data);
}
#endif

/* Locate unwind tables in dlopen'd objects while holding the loader lock. */
#include "unwind_internal.h"
int __kilons_find_object(void *address,struct kilons_find_object *result) {
    uintptr_t pc=(uintptr_t)address;
    int found=-1;
    lock();
    for(struct object *o=objects;o && found<0;o=o->next) {
        uintptr_t low=UINTPTR_MAX,high=0,eh=0;
        for(unsigned i=0;i<o->nph;i++) {
            const struct phdr *p=&o->ph[i];
            uintptr_t va=(uintptr_t)o->base+p->va;
            if(p->type==1 && (p->flags&1) && p->memsz && p->memsz<=UINTPTR_MAX-va) {
                if(va<low)low=va;
                if(va+p->memsz>high)high=va+p->memsz;
            }
            if(p->type==0x6474e550U && p->memsz && range(o,p->va,p->memsz,4))eh=va;
        }
        if(eh && pc>=low && pc<high) {
            *result=(struct kilons_find_object){.start=(void *)low,.end=(void *)high,.eh_frame=(void *)eh};
            found=0;
        }
    }
    unlock();
    return found;
}
