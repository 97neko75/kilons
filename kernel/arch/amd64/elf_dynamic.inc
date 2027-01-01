/* Eager AMD64 ELF linking. Images and all relocation targets are bounded
 * by the private image arena. The dispatcher serializes exec. */
#include "../../../include/elf_relr.h"
#include "../../../include/unwind_abi.h"
#define ELF_OBJECTS 64
#define ELF_PHDRS 32
#define ELF_SYMBOLS 65536U
#define ELF_INIT_MAX 256
struct elf_symbol { uint32_t name; uint8_t info,other; uint16_t section; uint64_t value,size; };
struct elf_rela { uint64_t offset,info; int64_t addend; };
struct elf_dyn { int64_t tag; uint64_t value; };
struct elf_image {
    struct phdr ph[ELF_PHDRS];
    unsigned nph,ndep,ntags;
    bool has_interp;
    unsigned deps[ELF_OBJECTS];
    uint64_t base,entry,strtab,strsz,symtab,symbols,hash,rela,relasz,jmprel,jmpsz;
    uint64_t relr,relrsz,relrent;
    unsigned relr_tags;
    uint64_t init,fini,init_array,init_size,fini_array,fini_size;
    uint64_t versym,verdef,verneed;
    unsigned verdef_count,verneed_count;
    uint64_t tls_addr,tls_filesz,tls_size,tls_align,tls_offset;
    unsigned tls_id;
    uint64_t needed[ELF_OBJECTS];
    char name[256];
};
static struct {
    struct elf_image obj[ELF_OBJECTS];
    unsigned count,order[ELF_OBJECTS],ordered;
    unsigned char visit[ELF_OBJECTS],page_flags[VM_IMAGE_PAGES];
    uint64_t init[ELF_INIT_MAX+1],fini[ELF_INIT_MAX+1];
} elf_stage;
static bool elf_file_read(int fd,uint64_t off,void *buf,size_t size) {
    int64_t saved=vfs_offset(fd);
    if(saved<0 || off>SIZE_MAX || vfs_seek(fd,(size_t)off)<0)return false;
    size_t done=0;
    while(done<size) {
        int n=vfs_read(fd,(unsigned char *)buf+done,size-done);
        if(n<=0)break;
        done+=(size_t)n;
    }
    return vfs_seek(fd,(size_t)saved)>=0 && done==size;
}
static bool elf_range(const struct elf_image *o,uint64_t addr,uint64_t n,unsigned flags) {
    if(n>UINT64_MAX-addr)return false;
    for(unsigned i=0;i<o->nph;i++) {
        const struct phdr *p=&o->ph[i];
        if(p->type!=1 || (p->flags&flags)!=flags || p->vaddr>UINT64_MAX-o->base)continue;
        uint64_t start=o->base+p->vaddr;
        if(addr>=start && addr-start<=p->memsz && n<=p->memsz-(addr-start))return true;
    }
    return false;
}
static bool elf_read(const struct task_memory *m,const struct elf_image *o,uint64_t addr,void *out,size_t n) {
    return elf_range(o,addr,n,4) && vm_space_copyin(&m->space,out,addr,n);
}
static bool elf_address(const struct elf_image *o,uint64_t value,uint64_t *addr) {
    if(value>UINT64_MAX-o->base)return false;
    *addr=o->base+value;return true;
}
static bool elf_string(const struct task_memory *m,const struct elf_image *o,uint64_t off,char out[256]) {
    if(off>=o->strsz || o->strtab>UINT64_MAX-off)return false;
    for(unsigned i=0;i<256 && off+i<o->strsz;i++) {
        if(!elf_read(m,o,o->strtab+off+i,&out[i],1))return false;
        if(!out[i])return true;
    }
    return false;
}
static bool elf_same(const char *a,const char *b) {
    while(*a && *a==*b){a++;b++;}
    return *a==*b;
}
static bool elf_sym(const struct task_memory *m,const struct elf_image *o,uint64_t i,struct elf_symbol *s) {
    return i<o->symbols && i<=UINT64_MAX/sizeof(*s) &&
        o->symtab<=UINT64_MAX-i*sizeof(*s) &&
        elf_read(m,o,o->symtab+i*sizeof(*s),s,sizeof *s);
}
/* GNU hash tables encode the end of the last bucket in its chain. */
static bool elf_symbol_count(struct task_memory *m,struct elf_image *o,uint64_t hash,uint64_t gnu) {
    uint32_t head[4];
    if(hash) {
        if(!elf_read(m,o,hash,head,8) || !head[0] || head[1]>ELF_SYMBOLS)return false;
        if(head[0]>ELF_SYMBOLS || !head[1] ||
           !elf_range(o,hash,8+4ULL*(head[0]+head[1]),4))return false;
        o->hash=hash;o->symbols=head[1];return true;
    }
    if(!gnu || !elf_read(m,o,gnu,head,sizeof head) || !head[0] || !head[2] ||
       head[0]>ELF_SYMBOLS || head[2]>ELF_SYMBOLS || head[1]>ELF_SYMBOLS)return false;
    uint64_t buckets=gnu+16+(uint64_t)head[2]*8;
    uint32_t max=0;
    for(unsigned i=0;i<head[0];i++) {
        uint32_t v;
        if(!elf_read(m,o,buckets+(uint64_t)i*4,&v,4) || v>=ELF_SYMBOLS)return false;
        if(v>max)max=v;
    }
    if(!max){o->symbols=head[1];return true;}
    if(max<head[1])return false;
    uint64_t chain=buckets+(uint64_t)head[0]*4;
    for(unsigned i=max;i<ELF_SYMBOLS;i++) {
        uint32_t v;
        if(!elf_read(m,o,chain+(uint64_t)(i-head[1])*4,&v,4))return false;
        if(v&1U){o->symbols=i+1;return true;}
    }
    return false;
}
static bool elf_dynamic_tags(struct task_memory *m,struct elf_image *o) {
    const struct phdr *dyn=NULL;
    for(unsigned i=0;i<o->nph;i++)if(o->ph[i].type==2) {
        if(dyn)return false;
        dyn=&o->ph[i];
    }
    if(!dyn)return true;
    uint64_t addr,hash=0,gnu=0,soname=UINT64_MAX;
    if(!elf_address(o,dyn->vaddr,&addr) || dyn->memsz>65536 || dyn->memsz%sizeof(struct elf_dyn))return false;
    bool end=false;
    for(uint64_t n=0;n<dyn->memsz;n+=sizeof(struct elf_dyn)) {
        struct elf_dyn d;
        if(!elf_read(m,o,addr+n,&d,sizeof d))return false;
        uint64_t v=d.value,*target=NULL;
        switch(d.tag) {
        case 0:end=true;break;
        case 1:if(o->ndep==ELF_OBJECTS)return false;o->needed[o->ndep++]=v;break;
        case 2:o->jmpsz=v;break;
        case 4:target=&hash;break;
        case 5:target=&o->strtab;break;
        case 6:target=&o->symtab;break;
        case 7:target=&o->rela;break;
        case 8:o->relasz=v;break;
        case 9:if(v!=sizeof(struct elf_rela))return false;break;
        case 10:o->strsz=v;break;
        case 11:if(v!=sizeof(struct elf_symbol))return false;break;
        case 12:target=&o->init;break;
        case 13:target=&o->fini;break;
        case 14:soname=v;break;
        case 17:case 18:case 19:case 22:return false;
        case 35:if(o->relr_tags&1)return false;o->relr_tags|=1;o->relrsz=v;break;
        case 36:if(o->relr_tags&2)return false;o->relr_tags|=2;o->relr=v;break;
        case 37:if(o->relr_tags&4)return false;o->relr_tags|=4;o->relrent=v;break;
        case 20:if(v!=7)return false;break;
        case 23:target=&o->jmprel;break;
        case 25:target=&o->init_array;break;
        case 26:target=&o->fini_array;break;
        case 27:o->init_size=v;break;
        case 28:o->fini_size=v;break;
        case 30:if(v&4U)return false;break;
        case 0x6ffffef5:target=&gnu;break;
        case 0x6ffffff0:target=&o->versym;break;
        case 0x6ffffffc:target=&o->verdef;break;
        case 0x6ffffffd:if(v>256)return false;o->verdef_count=(unsigned)v;break;
        case 0x6ffffffe:target=&o->verneed;break;
        case 0x6fffffff:if(v>256)return false;o->verneed_count=(unsigned)v;break;
        default:break;
        }
        if(end)break;
        if(target && v && !elf_address(o,v,target))return false;
    }
    if(!end || (o->relasz && !o->rela) || (o->jmpsz && !o->jmprel))return false;
    if(o->relr_tags && (o->relr_tags!=7 || o->relrent!=8 ||
       (o->relrsz && !o->relr)))return false;
    if(!!o->verdef!=!!o->verdef_count || !!o->verneed!=!!o->verneed_count ||
       ((o->verdef || o->verneed) && !o->versym))return false;
    if(o->symtab && (!o->strtab || !o->strsz || !elf_symbol_count(m,o,hash,gnu)))return false;
    if(soname!=UINT64_MAX && !elf_string(m,o,soname,o->name))return false;
    return true;
}
static bool elf_map_image(struct task_memory *m,int fd,uint64_t len,bool main,uint64_t *next,struct elf_image *o) {
    struct ehdr h;
    if(len<sizeof h || !elf_file_read(fd,0,&h,sizeof h) ||
       h.ident[0]!=127 || h.ident[1]!='E' || h.ident[2]!='L' || h.ident[3]!='F' ||
       h.ident[4]!=2 || h.ident[5]!=1 || h.ident[6]!=1 || h.machine!=62 ||
       h.version!=1 || h.ehsize!=sizeof h || h.phentsize!=sizeof(struct phdr) ||
       !h.phnum || h.phnum>ELF_PHDRS || h.phoff>len ||
       (uint64_t)h.phnum*sizeof(struct phdr)>len-h.phoff ||
       (h.type!=3 && !(main && h.type==2)))return false;
    o->nph=h.phnum;
    if(!elf_file_read(fd,h.phoff,o->ph,o->nph*sizeof(struct phdr)))return false;
    uint64_t low=UINT64_MAX,high=0,align=PAGE;
    for(unsigned i=0;i<o->nph;i++) {
        struct phdr *p=&o->ph[i];
        if(p->type==3) {
            char interp[64];
            if(!main || o->has_interp || !p->filesz || p->filesz>sizeof interp || p->offset>len ||
               p->filesz>len-p->offset || !elf_file_read(fd,p->offset,interp,p->filesz) ||
               interp[p->filesz-1] || !elf_same(interp,"/lib/ld-kilons.so.1"))return false;
            o->has_interp=true;
        }
        if(p->type!=1 || !p->memsz)continue;
        if(p->filesz>p->memsz || p->offset>len || p->filesz>len-p->offset ||
           p->memsz>VM_IMAGE_PAGES*PAGE || p->vaddr>UINT64_MAX-p->memsz ||
           (p->flags&~7U) || ((p->flags&3U)==3U) ||
           (p->align && ((p->align&(p->align-1)) || p->align>2U*1024U*1024U ||
                         ((p->vaddr-p->offset)&(p->align-1)))))return false;
        if(p->align>align)align=p->align;
        uint64_t a=p->vaddr&~(PAGE-1),b=(p->vaddr+p->memsz+PAGE-1)&~(PAGE-1);
        if(a<low)low=a;
        if(b>high)high=b;
    }
    if(low==UINT64_MAX || high<=low)return false;
    if(h.type==3) {
        if(*next<low || *next-low>UINT64_MAX-(align-1))return false;
        o->base=(*next-low+align-1)&~(align-1);
    }
    if(low>UINT64_MAX-o->base || high>UINT64_MAX-o->base) return false;
    low+=o->base;high+=o->base;
    if(low<VM_USER_BASE || high>VM_USER_BASE+VM_IMAGE_PAGES*PAGE)return false;
    if(!elf_address(o,h.entry,&o->entry))return false;
    if(main && !elf_range(o,o->entry,1,1))return false;
    for(unsigned i=0;i<VM_IMAGE_PAGES;i++)elf_stage.page_flags[i]=0;
    for(unsigned i=0;i<o->nph;i++) {
        struct phdr *p=&o->ph[i];
        if(p->type==7 && p->memsz) {
            uint64_t a=p->align?p->align:1;
            if(o->tls_size || p->filesz>p->memsz || p->memsz>1024U*1024U ||
               a>PAGE || (a&(a-1)) || (p->vaddr&(a-1)) ||
               !elf_address(o,p->vaddr,&o->tls_addr) ||
               (p->filesz && !elf_range(o,o->tls_addr,p->filesz,4)))return false;
            o->tls_size=p->memsz;o->tls_filesz=p->filesz;o->tls_align=a;
        }
        if(p->type!=1 || !p->memsz)continue;
        uint64_t addr=o->base+p->vaddr;
        unsigned first=(unsigned)((addr-VM_USER_BASE)/PAGE);
        unsigned last=(unsigned)((addr-VM_USER_BASE+p->memsz-1)/PAGE);
        unsigned char flags=(unsigned char)(p->flags|8U);
        for(unsigned j=first;j<=last;j++) {
            if(m->space.owned[j] || (elf_stage.page_flags[j] && elf_stage.page_flags[j]!=flags))return false;
            elf_stage.page_flags[j]=flags;
        }
    }
    for(unsigned j=0;j<VM_IMAGE_PAGES;j++)if(elf_stage.page_flags[j]) {
        uint64_t pa=page_alloc();if(!pa)return false;
        unsigned char *dst=memory_phys_ptr(pa);
        if(!dst){(void)page_free(pa);return false;}
        zero_bytes(dst,PAGE);
        if(!vm_space_map(&m->space,j,pa,!!(elf_stage.page_flags[j]&2),!!(elf_stage.page_flags[j]&1))) {
            (void)page_free(pa);return false;
        }
    }
    for(unsigned i=0;i<o->nph;i++) {
        const struct phdr *p=&o->ph[i];
        if(p->type!=1)continue;
        for(uint64_t done=0;done<p->filesz;) {
            uint64_t off=o->base+p->vaddr+done-VM_USER_BASE;
            unsigned page=(unsigned)(off/PAGE),within=(unsigned)(off%PAGE);
            size_t n=PAGE-within;if(n>p->filesz-done)n=(size_t)(p->filesz-done);
            unsigned char *dst=memory_phys_ptr(m->space.owned[page]);
            if(!dst || !elf_file_read(fd,p->offset+done,dst+within,n))return false;
            done+=n;
        }
    }
    *next=high;
    return elf_dynamic_tags(m,o);
}
struct elf_resolution { const struct elf_image *obj;struct elf_symbol sym; };
/* SysV hash lookup avoids a full dynamic-symbol scan per relocation. */
static uint32_t elf_name_hash(const char *name) {
    uint32_t h=0;
    while(*name) {
        h=(h<<4)+(unsigned char)*name++;
        uint32_t g=h&0xf0000000U;
        if(g)h^=g>>24;
        h&=~g;
    }
    return h;
}
static bool elf_hash_word(const struct task_memory *m,const struct elf_image *o,
                          uint64_t index,uint32_t *word) {
    return index<=2ULL*ELF_SYMBOLS+2 && o->hash<=UINT64_MAX-index*4 &&
        elf_read(m,o,o->hash+index*4,word,4);
}
struct elf_verneed { uint16_t version,count;uint32_t file,aux,next; };
struct elf_vernaux { uint32_t hash;uint16_t flags,index;uint32_t name,next; };
struct elf_verdef { uint16_t version,flags,index,count;uint32_t hash,aux,next; };
struct elf_verdaux { uint32_t name,next; };
static bool elf_offset(uint64_t base,uint64_t off,uint64_t *out) {
    if(off>UINT64_MAX-base)return false;
    *out=base+off;return true;
}
/* Return 0 for an unversioned symbol, 1 for a named version and -1 for
 * malformed metadata. Version chains are bounded even for cyclic input. */
static int elf_version(struct task_memory *m,const struct elf_image *o,uint64_t sym,
                       char name[256],bool *hidden) {
    *hidden=false;name[0]=0;
    if(!o->versym)return 0;
    uint64_t addr;
    uint16_t raw;
    if(sym>=o->symbols || !elf_offset(o->versym,sym*2,&addr) ||
       !elf_read(m,o,addr,&raw,2))return -1;
    *hidden=!!(raw&0x8000U);
    unsigned index=raw&0x7fffU;
    if(index<2)return 0;
    uint64_t cur=o->verdef;
    for(unsigned i=0;i<o->verdef_count;i++) {
        struct elf_verdef d;struct elf_verdaux a;
        if(!cur || !elf_read(m,o,cur,&d,sizeof d) || d.version!=1 ||
           !d.count || !d.aux || !elf_offset(cur,d.aux,&addr) ||
           !elf_read(m,o,addr,&a,sizeof a))return -1;
        if((d.index&0x7fffU)==index)return elf_string(m,o,a.name,name)?1:-1;
        if(i+1<o->verdef_count && (!d.next || !elf_offset(cur,d.next,&cur)))return -1;
    }
    cur=o->verneed;
    for(unsigned i=0;i<o->verneed_count;i++) {
        struct elf_verneed d;
        if(!cur || !elf_read(m,o,cur,&d,sizeof d) || d.version!=1 ||
           !d.count || d.count>256 || !d.aux || !elf_offset(cur,d.aux,&addr))return -1;
        for(unsigned j=0;j<d.count;j++) {
            struct elf_vernaux a;
            if(!elf_read(m,o,addr,&a,sizeof a))return -1;
            if((a.index&0x7fffU)==index)return elf_string(m,o,a.name,name)?1:-1;
            if(j+1<d.count && (!a.next || !elf_offset(addr,a.next,&addr)))return -1;
        }
        if(i+1<o->verneed_count && (!d.next || !elf_offset(cur,d.next,&cur)))return -1;
    }
    return -1;
}
static bool elf_resolve(struct task_memory *m,const struct elf_image *from,uint64_t index,
                        bool skip_main,struct elf_resolution *out) {
    struct elf_symbol s;
    if(!elf_sym(m,from,index,&s))return false;
    if(s.section && ((s.info>>4)==0 || (s.other&3U))) {
        *out=(struct elf_resolution){from,s};return true;
    }
    char name[256],version[256];bool hidden;
    if(!elf_string(m,from,s.name,name))return false;
    int required=elf_version(m,from,index,version,&hidden);
    if(required<0)return false;
    uint32_t hash=elf_name_hash(name);
    struct elf_resolution weak={0};
    for(unsigned i=skip_main?1:0;i<elf_stage.count;i++) {
        struct elf_image *o=&elf_stage.obj[i];
        uint32_t buckets=0,chain=0;
        if(o->hash && (!elf_hash_word(m,o,0,&buckets) || !buckets ||
           !elf_hash_word(m,o,2+hash%buckets,&chain)))return false;
        for(uint64_t j=o->hash?chain:1, steps=0;j && j<o->symbols && steps<o->symbols;steps++) {
            struct elf_symbol candidate;
            if(!elf_sym(m,o,j,&candidate))return false;
            unsigned bind=candidate.info>>4;
            bool match=candidate.section && (bind==1 || bind==2) && (candidate.other&3U)!=2;
            char other[256];
            if(match) {
                if(!elf_string(m,o,candidate.name,other))return false;
                match=elf_same(name,other);
            }
            if(match) {
                char candidate_version[256];bool candidate_hidden;
                int defined=elf_version(m,o,j,candidate_version,&candidate_hidden);
                if(defined<0)return false;
                if(required ? (defined && elf_same(version,candidate_version)) : !candidate_hidden) {
                    if(bind==1){*out=(struct elf_resolution){o,candidate};return true;}
                    if(!weak.obj)weak=(struct elf_resolution){o,candidate};
                }
            }
            if(o->hash) {
                uint32_t next;
                if(!elf_hash_word(m,o,2+(uint64_t)buckets+j,&next) || next>=o->symbols)return false;
                j=next;
            } else j++;
        }
    }
    if(weak.obj){*out=weak;return true;}
    if((s.info>>4)==2){*out=(struct elf_resolution){0};return true;}
    return false;
}
struct elf_relr_context { struct task_memory *memory; struct elf_image *image; };
static int elf_relr_read(void *ctx,uint64_t va,uint64_t *word) {
    struct elf_relr_context *c=ctx;uint64_t addr;
    return elf_address(c->image,va,&addr) && elf_read(c->memory,c->image,addr,word,8);
}
static int elf_relr_apply(void *ctx,uint64_t va) {
    struct elf_relr_context *c=ctx;uint64_t addr,value;
    if(!elf_address(c->image,va,&addr) || !elf_range(c->image,addr,8,2) ||
       !vm_space_copyin(&c->memory->space,&value,addr,8))return 0;
    value+=c->image->base;
    return vm_space_copyout(&c->memory->space,addr,&value,8);
}
static bool elf_relocate_relr(struct task_memory *m,struct elf_image *o) {
    struct elf_relr_context c={m,o};
    return !o->relrsz || elf_relr_walk(&c,o->relr,o->relrsz,elf_relr_read,elf_relr_apply);
}
static bool elf_relocate(struct task_memory *m,struct elf_image *o,uint64_t addr,uint64_t size) {
    if(size%sizeof(struct elf_rela) || size/sizeof(struct elf_rela)>65536)return false;
    for(uint64_t pos=0;pos<size;pos+=sizeof(struct elf_rela)) {
        struct elf_rela r;
        if(!elf_read(m,o,addr+pos,&r,sizeof r))return false;
        unsigned type=(unsigned)r.info;uint64_t sym=r.info>>32,target,value=0;
        if(!type)continue;
        if(!elf_address(o,r.offset,&target))return false;
        if(type==8) { /* RELATIVE */
            value=o->base+(uint64_t)r.addend;
        } else {
            struct elf_resolution res={0};
            if(sym && !elf_resolve(m,o,sym,type==5,&res))return false;
            if(!sym)res.obj=o;
            if(type==5) { /* COPY */
                struct elf_symbol dst;
                if(!res.obj || !elf_sym(m,o,sym,&dst) || res.sym.size<dst.size ||
                   !elf_range(o,target,dst.size,2))return false;
                uint64_t src;
                if(!elf_address(res.obj,res.sym.value,&src) || !elf_range(res.obj,src,dst.size,4))return false;
                unsigned char buf[256];
                for(uint64_t n=0;n<dst.size;) {
                    size_t part=dst.size-n<sizeof buf?(size_t)(dst.size-n):sizeof buf;
                    if(!elf_read(m,res.obj,src+n,buf,part) ||
                       !vm_space_copyout(&m->space,target+n,buf,part))return false;
                    n+=part;
                }
                continue;
            }
            if(type==16 || type==17 || type==18) {
                if(!res.obj || !res.obj->tls_id || (sym && (res.sym.info&15U)!=6))return false;
                if(type==16)value=res.obj->tls_id;
                else if(type==17)value=res.sym.value+(uint64_t)r.addend;
                else value=res.sym.value-res.obj->tls_offset+(uint64_t)r.addend;
            } else {
                if(res.obj && (res.sym.info&15U)==10)return false; /* IFUNC */
                if(res.obj) {
                    if(res.sym.section==0xfff1)value=res.sym.value;
                    else if(!elf_address(res.obj,res.sym.value,&value))return false;
                }
                value+=(uint64_t)r.addend;
                if(type==2) { /* PC32 */
                    int64_t delta=(int64_t)(value-target);
                    if(delta<INT32_MIN || delta>INT32_MAX || !elf_range(o,target,4,2))return false;
                    int32_t v=(int32_t)delta;
                    if(!vm_space_copyout(&m->space,target,&v,4))return false;
                    continue;
                }
                if(type!=1 && type!=6 && type!=7)return false;
            }
        }
        if(!elf_range(o,target,8,2) || !vm_space_copyout(&m->space,target,&value,8))return false;
    }
    return true;
}
static bool elf_order(unsigned id) {
    if(elf_stage.visit[id])return true;
    elf_stage.visit[id]=1;
    struct elf_image *o=&elf_stage.obj[id];
    for(unsigned i=0;i<o->ndep;i++)if(!elf_order(o->deps[i]))return false;
    if(elf_stage.ordered>=ELF_OBJECTS)return false;
    elf_stage.order[elf_stage.ordered++]=id;
    return true;
}
static bool elf_add_function(struct task_memory *m,uint64_t fn,uint64_t *list,unsigned *count) {
    if(!fn || fn==UINT64_MAX)return true;
    if(*count>=ELF_INIT_MAX || !vm_space_check_execute(&m->space,fn,1))return false;
    list[(*count)++]=fn;return true;
}
static bool elf_functions(struct task_memory *m) {
    if(!elf_order(0))return false;
    unsigned ni=0,nf=0;
    for(unsigned i=0;i<elf_stage.ordered;i++) {
        struct elf_image *o=&elf_stage.obj[elf_stage.order[i]];
        if(o->init && !elf_add_function(m,o->init,elf_stage.init,&ni))return false;
        if(o->init_size%8 || o->init_size/8>ELF_INIT_MAX)return false;
        for(uint64_t j=0;j<o->init_size;j+=8) {
            uint64_t fn;
            if(!elf_read(m,o,o->init_array+j,&fn,8) || !elf_add_function(m,fn,elf_stage.init,&ni))return false;
        }
    }
    for(unsigned i=elf_stage.ordered;i>0;i--) {
        struct elf_image *o=&elf_stage.obj[elf_stage.order[i-1]];
        if(o->fini_size%8 || o->fini_size/8>ELF_INIT_MAX)return false;
        for(uint64_t j=o->fini_size;j;j-=8) {
            uint64_t fn;
            if(!elf_read(m,o,o->fini_array+j-8,&fn,8) || !elf_add_function(m,fn,elf_stage.fini,&nf))return false;
        }
        if(o->fini && !elf_add_function(m,o->fini,elf_stage.fini,&nf))return false;
    }
    if(ni) {
        m->init_list=vm_space_anonymous(&m->space,(unsigned)(((ni+1)*8+PAGE-1)/PAGE));
        if(!m->init_list || !vm_space_copyout(&m->space,m->init_list,elf_stage.init,(ni+1)*8))return false;
    }
    if(nf) {
        m->fini_list=vm_space_anonymous(&m->space,(unsigned)(((nf+1)*8+PAGE-1)/PAGE));
        if(!m->fini_list || !vm_space_copyout(&m->space,m->fini_list,elf_stage.fini,(nf+1)*8))return false;
    }
    return true;
}
static bool elf_load_dynamic(struct task_memory *m,int fd,uint64_t len,uint64_t *entry) {
    zero_bytes(&elf_stage,sizeof elf_stage);
    uint64_t next=VM_USER_BASE;
    elf_stage.count=1;
    if(!elf_map_image(m,fd,len,true,&next,&elf_stage.obj[0]))return false;
    for(unsigned i=0;i<elf_stage.count;i++) {
        struct elf_image *o=&elf_stage.obj[i];
        unsigned ndep=o->ndep;o->ndep=0;
        for(unsigned j=0;j<ndep;j++) {
            char name[256],path[272];
            if(!elf_string(m,o,o->needed[j],name) || !*name)return false;
            unsigned id=0;
            for(;id<elf_stage.count;id++)if(elf_same(elf_stage.obj[id].name,name))break;
            if(id==elf_stage.count) {
                if(id==ELF_OBJECTS)return false;
                unsigned k=0;
                if(name[0]=='/') {
                    if(!((name[1]=='l' && name[2]=='i' && name[3]=='b' && name[4]=='/') ||
                         (name[1]=='u' && name[2]=='s' && name[3]=='r' && name[4]=='/' &&
                          name[5]=='l' && name[6]=='i' && name[7]=='b' && name[8]=='/')))return false;
                    while(name[k]){path[k]=name[k];k++;}path[k]=0;
                } else {
                    const char prefix[]="/lib/";
                    for(;prefix[k];k++)path[k]=prefix[k];
                    unsigned a=0;
                    while(name[a]) {
                        if(name[a]=='/')return false;
                        path[k++]=name[a++];
                    }
                    path[k]=0;
                }
                int lib=vfs_open(path,VFS_READ,0);
                if(lib<0)return false;
                struct vfs_info info;
                struct elf_image *libo=&elf_stage.obj[id];
                for(unsigned a=0;a<256;a++)libo->name[a]=name[a];
                bool ok=vfs_fstat(lib,&info)>=0 && elf_map_image(m,lib,info.size,false,&next,libo);
                (void)vfs_close(lib);
                if(!ok)return false;
                elf_stage.count++;
            }
            o->deps[o->ndep++]=id;
        }
    }
    /* The interpreter is a separate, dependency-free entry stub. The kernel
     * resolves the graph eagerly and passes AT_ENTRY and AT_BASE to it. */
    if(elf_stage.obj[0].has_interp) {
        if(elf_stage.count==ELF_OBJECTS)return false;
        int interp=vfs_open("/lib/ld-kilons.so.1",VFS_READ,0);
        if(interp<0)return false;
        struct vfs_info info;
        struct elf_image *o=&elf_stage.obj[elf_stage.count];
        bool ok=vfs_fstat(interp,&info)>=0 && elf_map_image(m,interp,info.size,false,&next,o);
        (void)vfs_close(interp);
        if(!ok || !elf_range(o,o->entry,1,1) || o->ndep || o->tls_size ||
           o->relasz || o->jmpsz || o->relrsz || o->init || o->init_size ||
           o->fini || o->fini_size)return false;
        m->interp_base=o->base;
        elf_stage.count++;
    }
    uint64_t total=0,align=16;
    for(unsigned i=0;i<elf_stage.count;i++) {
        struct elf_image *o=&elf_stage.obj[i];
        if(!o->tls_size)continue;
        if(m->tls_count==KILONS_TLS_MODULES)return false;
        if(o->tls_align>align)align=o->tls_align;
        total=(total+o->tls_size+o->tls_align-1)&~(o->tls_align-1);
        if(total>1024U*1024U)return false;
        o->tls_offset=total;o->tls_id=++m->tls_count;
        m->tls_offsets[o->tls_id-1]=total;
    }
    for(unsigned i=0;i<elf_stage.count;i++) {
        struct elf_image *o=&elf_stage.obj[i];
        if(!elf_relocate_relr(m,o) || !elf_relocate(m,o,o->rela,o->relasz) ||
           !elf_relocate(m,o,o->jmprel,o->jmpsz))return false;
    }
    if(total) {
        total=(total+align-1)&~(align-1);
        m->tls_image=kmalloc((size_t)total);
        if(!m->tls_image)return false;
        zero_bytes(m->tls_image,(size_t)total);
        m->tls_size=m->tls_filesz=total;m->tls_align=align;
        for(unsigned i=0;i<elf_stage.count;i++) {
            struct elf_image *o=&elf_stage.obj[i];
            if(o->tls_filesz && !elf_read(m,o,o->tls_addr,m->tls_image+total-o->tls_offset,
                                          (size_t)o->tls_filesz))return false;
        }
    }
    if(!elf_functions(m))return false;
    /* Program headers need not be in a PT_LOAD. Publish validated copies and
     * a read-only catalog for dl_iterate_phdr, dlopen(NULL) and unwinding. */
    struct elf_image *main_image=&elf_stage.obj[0];
    size_t phbytes=0;
    for(unsigned i=0;i<elf_stage.count;i++)phbytes+=elf_stage.obj[i].nph*sizeof(struct phdr);
    size_t catalog_bytes=sizeof(struct kilons_elf_catalog)+elf_stage.count*sizeof(struct kilons_elf_image);
    size_t bytes=phbytes+catalog_bytes+elf_stage.count*sizeof(struct kilons_unwind_image);
    unsigned pages=(unsigned)((bytes+PAGE-1)/PAGE);
    uint64_t meta=vm_space_anonymous(&m->space,pages);
    if(!meta)return false;
    uint64_t catalog=meta+phbytes,unwind=catalog+catalog_bytes;
    uint64_t image_count=elf_stage.count;
    if(!vm_space_copyout(&m->space,catalog,&image_count,sizeof image_count))return false;
    size_t phoff=0;
    struct kilons_unwind_image images[ELF_OBJECTS];
    unsigned count=0;
    for(unsigned i=0;i<elf_stage.count;i++) {
        struct elf_image *o=&elf_stage.obj[i];
        size_t size=o->nph*sizeof(struct phdr);
        struct kilons_elf_image info={.base=o->base,.phdr=meta+phoff,.phnum=o->nph,.tls_id=o->tls_id};
        const char *name=i?o->name:"/proc/self/exe";
        for(unsigned j=0;j<sizeof info.name-1 && name[j];j++)info.name[j]=name[j];
        if(!vm_space_copyout(&m->space,meta+phoff,o->ph,size) ||
           !vm_space_copyout(&m->space,catalog+sizeof image_count+i*sizeof info,&info,sizeof info))return false;
        phoff+=size;
        uint64_t low=UINT64_MAX,high=0,eh=0;
        for(unsigned j=0;j<o->nph;j++) {
            struct phdr *p=&o->ph[j];
            uint64_t va;
            if(p->type==1 && (p->flags&1) && p->memsz && elf_address(o,p->vaddr,&va)) {
                if(va<low)low=va;
                if(p->memsz<=UINT64_MAX-va && va+p->memsz>high)high=va+p->memsz;
            }
            if(p->type==0x6474e550U && p->memsz && elf_address(o,p->vaddr,&va) &&
               elf_range(o,va,p->memsz,4))eh=va;
        }
        if(eh && low<high)images[count++]=(struct kilons_unwind_image){low,high,eh};
    }
    if(count && !vm_space_copyout(&m->space,unwind,images,count*sizeof images[0]))return false;
    if(!vm_space_protect_anonymous(&m->space,meta,pages,false))return false;
    m->phdr=meta;m->phnum=main_image->nph;m->entry=main_image->entry;
    m->elf_images=catalog;
    if(count){m->unwind=unwind;m->unwind_count=count;}
    *entry=m->interp_base?elf_stage.obj[elf_stage.count-1].entry:elf_stage.obj[0].entry;
    return true;
}
#undef ELF_OBJECTS
#undef ELF_PHDRS
#undef ELF_SYMBOLS
#undef ELF_INIT_MAX
