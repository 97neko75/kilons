#include <kilons/exfat_vfs.h>
#include <kilons/block.h>
#include <kilons/fs_unicode.h>
#include <kilons/kerrno.h>
#include "../../include/block_identity.h"
#include <stdbool.h>
#include <stdint.h>
#define EX_HANDLES 64
#define EX_NAME_UNITS 255
#define EX_DIR_LIMIT (1U<<20)
struct volume {
    int disk,ready;
    uint32_t fat,heap,clusters,root;
    unsigned ratio,spc,active;
    uint64_t sectors;
    unsigned boot_ratio;
    bool writable,dirty,failed;
};
static struct volume v;
struct stream {
    uint32_t first,cluster,anchor,power,steps;
    uint64_t size,valid,index;
    bool contiguous,allocated;
};
struct entry {char name[128];struct stream data,parent;uint64_t ino,index;bool dir;};
struct handle {bool used;struct entry e;size_t pos;unsigned flags;};
static struct handle handles[EX_HANDLES];
static uint16_t upper[65536];
static struct stream bitmap;
static bool bitmap_ready;
static uint16_t u16(const uint8_t *p){return (uint16_t)(p[0]|(uint16_t)p[1]<<8);}
static uint32_t u32(const uint8_t *p){return (uint32_t)u16(p)|(uint32_t)u16(p+2)<<16;}
static uint64_t u64(const uint8_t *p){return (uint64_t)u32(p)|(uint64_t)u32(p+4)<<32;}
static uint32_t rotate32(uint32_t n,uint8_t b){return ((n>>1)|(n<<31))+b;}
static uint16_t rotate16(uint16_t n,uint8_t b){return (uint16_t)(((n>>1)|(n<<15))+b);}
static bool disk_bytes(uint64_t pos,void *dst,size_t n) {
    uint8_t *out=dst,buf[512];
    if(pos>v.sectors*512 || n>v.sectors*512-pos)return false;
    while(n) {
        if(!block_read(v.disk,pos/512,buf))return false;
        unsigned off=(unsigned)(pos%512);size_t take=512-off;if(take>n)take=n;
        for(size_t i=0;i<take;i++)out[i]=buf[off+i];
        pos+=take;out+=take;n-=take;
    }
    return true;
}
static bool cluster_ok(uint32_t c){return c>=2 && (uint64_t)c-2<v.clusters;}
static uint64_t cluster_bytes(void){return (uint64_t)v.spc*v.ratio*512;}
static struct stream stream_make(uint32_t first,uint64_t size,uint64_t valid,bool contiguous,bool allocated) {
    return (struct stream){.first=first,.cluster=first,.anchor=first,.power=1,
        .size=size,.valid=valid,.contiguous=contiguous,.allocated=allocated};
}
static bool fat_next(uint32_t c,uint32_t *next) {
    uint8_t b[4];if(!cluster_ok(c))return false;
    if(!disk_bytes((uint64_t)v.fat*512+(uint64_t)c*4,b,4))return false;
    *next=u32(b);
    return *next>=0xfffffff8U || cluster_ok(*next);
}
static bool stream_read(struct stream *,uint64_t,void *,size_t);
static bool seek_cluster(struct stream *s,uint64_t index,uint32_t *out);
static bool allocated(uint32_t c) {
    if(!bitmap_ready)return true;
    uint8_t b;uint64_t bit=(uint64_t)c-2;
    /* The bitmap stream itself is read without allocation checks. */
    return stream_read(&bitmap,bit/8,&b,1) && (b&(1u<<(bit%8)));
}
static bool seek_cluster(struct stream *s,uint64_t index,uint32_t *out) {
    if(index>=v.clusters || !cluster_ok(s->first))return false;
    if(s->contiguous) {
        uint64_t c=(uint64_t)s->first+index;
        if(c>UINT32_MAX || !cluster_ok((uint32_t)c) || (s->allocated && !allocated((uint32_t)c)))return false;
        *out=(uint32_t)c;return true;
    }
    if(index<s->index) {
        s->cluster=s->anchor=s->first;s->index=0;s->power=1;s->steps=0;
    }
    while(s->index<index) {
        uint32_t next;
        if(!fat_next(s->cluster,&next) || !cluster_ok(next) || next==s->anchor)return false;
        s->cluster=next;s->index++;s->steps++;
        if(s->steps==s->power) {
            s->anchor=s->cluster;s->steps=0;
            if(s->power<=UINT32_MAX/2)s->power*=2;
        }
    }
    if(s->allocated && !allocated(s->cluster))return false;
    *out=s->cluster;return true;
}
static bool stream_read(struct stream *s,uint64_t pos,void *dst,size_t n) {
    if(pos>s->size || n>s->size-pos)return false;
    uint8_t *out=dst;uint64_t cb=cluster_bytes();
    while(n) {
        size_t take=n;uint64_t in=pos%cb;
        if(take>cb-in)take=(size_t)(cb-in);
        size_t valid=pos<s->valid?(size_t)((s->valid-pos)<take?s->valid-pos:take):0;
        if(valid) {
            uint32_t c;if(!seek_cluster(s,pos/cb,&c))return false;
            uint64_t base=((uint64_t)v.heap+(uint64_t)(c-2)*v.spc*v.ratio)*512;
            if(!disk_bytes(base+in,out,valid))return false;
        }
        for(size_t i=valid;i<take;i++)out[i]=0;
        out+=take;pos+=take;n-=take;
    }
    return true;
}
static bool record(struct stream *s,uint64_t index,uint8_t b[32]) {
    if(index>=EX_DIR_LIMIT)return false;
    return stream_read(s,index*32,b,32);
}
static uint16_t set_sum(const uint8_t *p,unsigned n) {
    uint16_t sum=0;
    for(unsigned i=0;i<n*32;i++)if(i!=2 && i!=3)sum=rotate16(sum,p[i]);
    return sum;
}
static uint16_t name_hash(const uint16_t *name,unsigned n) {
    uint16_t sum=0;
    for(unsigned i=0;i<n;i++){uint16_t c=upper[name[i]];sum=rotate16(sum,(uint8_t)c);sum=rotate16(sum,(uint8_t)(c>>8));}
    return sum;
}
static bool same_name(const char *a,const char *b) {
    uint16_t x[255],y[255];size_t nx,ny;
    if(!fs_utf8_to_utf16(a,x,255,&nx) || !fs_utf8_to_utf16(b,y,255,&ny) || nx!=ny)return false;
    for(size_t i=0;i<nx;i++)if(upper[x[i]]!=upper[y[i]])return false;
    return true;
}
static int next_entry(struct stream dir,unsigned wanted,const char *match,struct entry *out) {
    unsigned seen=0;
    for(uint64_t i=0;i<EX_DIR_LIMIT;i++) {
        uint8_t set[19*32];
        if(dir.size!=UINT64_MAX && i>=dir.size/32)return 0;
        if(!record(&dir,i,set))return -1;
        if(!set[0])return 0;
        if(set[0]!=0x85)continue;
        unsigned count=set[1]+1;
        if(count<3 || count>19)return -1;
        for(unsigned j=1;j<count;j++)if(!record(&dir,i+j,set+j*32))return -1;
        uint64_t entry_index=i;i+=count-1;
        if(set_sum(set,count)!=u16(set+2) || set[32]!=0xc0)return -1;
        unsigned len=set[35],names=(len+14)/15;
        if(!len || names!=count-2)return -1;
        uint16_t name[255];unsigned k=0;
        for(unsigned j=0;j<names;j++) {
            uint8_t *r=set+(j+2)*32;
            if(r[0]!=0xc1)return -1;
            for(unsigned t=0;t<15 && k<len;t++)name[k++]=u16(r+2+2*t);
        }
        if(name_hash(name,len)!=u16(set+36))return -1;
        uint64_t size=u64(set+56),valid=u64(set+40);
        uint32_t first=u32(set+52);
        bool is_dir=(u16(set+4)&0x10)!=0,contig=(set[33]&2)!=0;
        if(valid>size || size>(uint64_t)v.clusters*cluster_bytes() ||
           (size && !cluster_ok(first)) || (!size && first) ||
           (contig && size && (size-1)/cluster_bytes()>(uint64_t)v.clusters+1-first))return -1;
        char utf[128];
        /* VFS names have a 127-byte limit. Reject instead of truncating. */
        if(!fs_utf16_to_utf8(name,len,utf,sizeof utf))continue;
        if(match){if(!same_name(utf,match))continue;}
        else if(seen++!=wanted)continue;
        for(unsigned j=0;;j++){out->name[j]=utf[j];if(!utf[j])break;}
        out->data=stream_make(first,size,valid,contig,true);
        out->dir=is_dir;out->ino=entry_index+2+(uint64_t)dir.first*EX_DIR_LIMIT;
        out->parent=dir;out->index=entry_index;
        return 1;
    }
    return -1;
}
static struct entry root_entry(void) {
    return (struct entry){.data=stream_make(v.root,UINT64_MAX,UINT64_MAX,false,true),.ino=1,.dir=true};
}
static int lookup(const char *path,struct entry *out) {
    if(!v.ready || !path || !out)return -1;
    *out=root_entry();
    while(*path) {
        char part[128];unsigned n=0;
        while(*path && *path!='/'){if(n+1>=sizeof part)return -1;part[n++]=*path++;}
        part[n]=0;if(*path=='/')path++;
        if(!n || !out->dir)return -1;
        if(next_entry(out->data,0,part,out)!=1)return -1;
    }
    return 0;
}
static bool boot_region(uint64_t start,unsigned ratio,uint8_t first[512]) {
    uint32_t sum=0;uint8_t b[512];
    for(unsigned i=0;i<11*ratio;i++) {
        if(!block_read(v.disk,start+i,b))return false;
        if(!i)for(unsigned j=0;j<512;j++)first[j]=b[j];
        for(unsigned j=0;j<512;j++)if(i || (j!=106 && j!=107 && j!=112))sum=rotate32(sum,b[j]);
    }
    for(unsigned i=0;i<ratio;i++) {
        if(!block_read(v.disk,start+11*ratio+i,b))return false;
        for(unsigned j=0;j<512;j+=4)if(u32(b+j)!=sum)return false;
    }
    return true;
}
int exfat_vfs_attach(int disk) {
    uint64_t capacity;bool writable;uint8_t a[512],b[512];
    v=(struct volume){.disk=disk};bitmap_ready=false;
    if(!block_info(disk,&capacity,&writable) || !block_read(disk,0,a))return -1;
    unsigned shift=a[108];
    if(shift<9 || shift>12 || a[109]>25-shift)return -1;
    unsigned ratio=1U<<(shift-9);
    bool main_ok=boot_region(0,ratio,a),backup_ok=boot_region(12*ratio,ratio,b);
    if(!main_ok && !backup_ok)return -1;
    const uint8_t *p=main_ok?a:b;
    if(main_ok && backup_ok) {
        for(unsigned i=64;i<106;i++)if(a[i]!=b[i])return -1;
        if(a[108]!=b[108] || a[109]!=b[109] || a[110]!=b[110])return -1;
    }
    if(p[0]!=0xeb || p[1]!=0x76 || p[2]!=0x90 ||
       p[3]!='E'||p[4]!='X'||p[5]!='F'||p[6]!='A'||p[7]!='T'||
       p[510]!=0x55 || p[511]!=0xaa || u16(p+104)!=0x100)return -1;
    uint64_t sectors=u64(p+72);
    uint32_t fat=u32(p+80),fatlen=u32(p+84),heap=u32(p+88),clusters=u32(p+92),root=u32(p+96);
    unsigned fats=p[110],active=u16(p+106)&1,spc=1U<<p[109];
    if((fats!=1 && fats!=2) || active>=fats || !sectors || sectors>capacity/ratio || sectors>UINT64_MAX/512/ratio ||
       !clusters || clusters>0xfffffff5U || root<2 || (uint64_t)root-2>=clusters ||
       fat<24 || !fatlen ||
       (uint64_t)fatlen*(512U*ratio)/4<(uint64_t)clusters+2 ||
       (uint64_t)fat+(uint64_t)fatlen*fats>heap ||
       (uint64_t)heap+(uint64_t)clusters*spc>sectors ||
       (uint64_t)(fat+((uint64_t)fatlen*active))*ratio>UINT32_MAX ||
       (uint64_t)heap*ratio>UINT32_MAX)return -1;
    struct block_identity identity;
    writable=writable && block_identity(disk,&identity) && (identity.flags&BLOCK_ID_FLUSH) &&
        main_ok && backup_ok && !(u16(a+106)&6U) && !(u16(b+106)&6U) && fats==1;
    v=(struct volume){.disk=disk,.fat=(fat+fatlen*active)*ratio,.heap=heap*ratio,
        .clusters=clusters,.root=root,.ratio=ratio,.spc=spc*ratio,.active=active,
        .sectors=sectors*ratio,.boot_ratio=ratio,.writable=writable};
    /* v.spc is in 512-byte units after conversion. */
    v.spc=spc*ratio;
    v.ratio=1;
    struct stream root_stream=stream_make(root,UINT64_MAX,UINT64_MAX,false,false);
    struct stream up={0};uint32_t checksum=0;bool have_up=false,have_bitmap=false;
    for(unsigned i=0;i<EX_DIR_LIMIT;i++) {
        uint8_t e[32];if(!record(&root_stream,i,e))return -1;
        if(!e[0])break;
        if(e[0]==0x81 && (e[1]&1)==active) {
            if(have_bitmap)return -1;
            bitmap=stream_make(u32(e+20),u64(e+24),u64(e+24),false,false);
            have_bitmap=true;
        }
        if(e[0]==0x82) {
            if(have_up)return -1;
            checksum=u32(e+4);up=stream_make(u32(e+20),u64(e+24),u64(e+24),false,false);
            have_up=true;
        }
    }
    if(!have_up || !have_bitmap || bitmap.size<(clusters+7ULL)/8 ||
       !cluster_ok(bitmap.first) || !cluster_ok(up.first) || !up.size || up.size>131072 || (up.size&1))return -1;
    uint32_t sum=0;unsigned code=0;bool run_pending=false;
    for(uint64_t pos=0;pos<up.size;) {
        uint8_t chunk[512];size_t n=(size_t)(up.size-pos);
        if(n>sizeof chunk)n=sizeof chunk;
        if(!stream_read(&up,pos,chunk,n))return -1;
        for(size_t j=0;j<n;j+=2) {
            sum=rotate32(rotate32(sum,chunk[j]),chunk[j+1]);
            uint16_t ch=u16(chunk+j);
            if(run_pending) {
                if(!ch || ch>65536U-code)return -1;
                for(unsigned k=0;k<ch;k++,code++)upper[code]=(uint16_t)code;
                run_pending=false;
            } else if(ch==0xffff && code<65535)run_pending=true;
            else {
                if(code>=65536)return -1;
                upper[code++]=ch;
            }
        }
        pos+=n;
    }
    if(sum!=checksum || run_pending)return -1;
    if(code!=65536)return -1;
    bitmap_ready=true;
    if(!allocated(root) || !allocated(up.first) || !allocated(bitmap.first)){bitmap_ready=false;return -1;}
    for(unsigned i=0;i<EX_HANDLES;i++)handles[i].used=false;
    v.ready=1;return 0;
}
int exfat_vfs_detach(void){
    if(v.ready && v.failed)return -K_EIO;
    if(v.ready && v.dirty) {
        extern int exfat_finish_clean(void);
        if(exfat_finish_clean()<0)return -K_EIO;
    }
    v.ready=0;bitmap_ready=false;
    for(unsigned i=0;i<EX_HANDLES;i++)handles[i].used=false;
    return 0;
}
static void info(const struct entry *e,struct ramfs_info *out) {
    *out=(struct ramfs_info){.is_dir=e->dir,.size=e->dir?0:(size_t)e->data.size,
        .mode=e->dir?(v.writable?0777:0555):(v.writable?0666:0444),.ino=e->ino,.links=1,.blocks=(unsigned)((e->data.size==UINT64_MAX?0:e->data.size+511)/512)};
}
int exfat_vfs_stat(const char *p,struct ramfs_info *out){struct entry e;if(!out || lookup(p,&e))return -1;info(&e,out);return 0;}
int exfat_vfs_readdir(const char *p,unsigned i,struct ramfs_dirent *out) {
    struct entry e;if(!out || lookup(p,&e) || !e.dir)return -1;
    int rc=next_entry(e.data,i,0,&e);
    if(rc==1){for(unsigned j=0;;j++){out->name[j]=e.name[j];if(!e.name[j])break;}out->is_dir=e.dir;}
    return rc;
}
static int create_file(const char *,bool);
int exfat_vfs_open(const char *p,unsigned f,int create) {
    if(!f || (f&~3U) || ((f&2) && (!v.writable || v.failed)))return -K_EROFS;
    struct entry e;
    if(lookup(p,&e)) {
        if(!create || !v.writable)return -K_ENOENT;
        int rc=create_file(p,false);if(rc<0)return rc;
        if(lookup(p,&e))return -K_EIO;
    }
    if(e.dir)return -K_EISDIR;
    for(unsigned i=0;i<EX_HANDLES;i++)if(!handles[i].used){
        handles[i]=(struct handle){true,e,0,f};return (int)i;
    }
    return -K_ENOSPC;
}
int exfat_vfs_close(int fd){if(fd<0 || fd>=EX_HANDLES || !handles[fd].used)return -1;handles[fd].used=false;return 0;}
int exfat_vfs_seek(int fd,size_t pos){if(fd<0 || fd>=EX_HANDLES || !handles[fd].used)return -1;handles[fd].pos=pos;return 0;}
int exfat_vfs_read(int fd,void *out,size_t n) {
    if(fd<0 || fd>=EX_HANDLES || !handles[fd].used || (!out && n))return -1;
    struct handle *h=&handles[fd];if(h->pos>=h->e.data.size)return 0;
    uint64_t left=h->e.data.size-h->pos;if(n>left)n=(size_t)left;if(n>INT32_MAX)n=INT32_MAX;
    if(!stream_read(&h->e.data,h->pos,out,n))return -1;
    h->pos+=n;return (int)n;
}
int exfat_vfs_fstat(int fd,struct ramfs_info *out) {
    if(!out || fd<0 || fd>=EX_HANDLES || !handles[fd].used)return -1;
    info(&handles[fd].e,out);return 0;
}

/* The allocation bitmap is authoritative. A volume stays dirty from the
 * first mutation until a successful sync and detach. Do not continue writing
 * after an I/O error. */
static void p16(uint8_t *p,uint16_t x){p[0]=(uint8_t)x;p[1]=(uint8_t)(x>>8);}
static void p32(uint8_t *p,uint32_t x){p16(p,(uint16_t)x);p16(p+2,(uint16_t)(x>>16));}
static void p64(uint8_t *p,uint64_t x){p32(p,(uint32_t)x);p32(p+4,(uint32_t)(x>>32));}
static int ex_error(void){v.failed=true;return -K_EIO;}
static int ex_flush(void){return block_flush(v.disk)?0:ex_error();}
static int put_bytes(uint64_t pos,const void *src,size_t n) {
    const uint8_t *p=src;uint8_t b[512];
    if(!v.writable || v.failed || pos>v.sectors*512 || n>v.sectors*512-pos)return ex_error();
    while(n) {
        unsigned off=(unsigned)(pos%512);size_t take=512-off;if(take>n)take=n;
        if((off || take!=512) && !block_read(v.disk,pos/512,b))return ex_error();
        for(size_t i=0;i<take;i++)b[off+i]=p[i];
        if(!block_write(v.disk,pos/512,b))return ex_error();
        pos+=take;p+=take;n-=take;
    }
    return 0;
}
static int stream_write(struct stream *s,uint64_t pos,const void *src,size_t n) {
    const uint8_t *p=src;uint64_t cb=cluster_bytes();
    if(pos>s->size || n>s->size-pos)return -K_EINVAL;
    while(n) {
        uint32_t c;if(!seek_cluster(s,pos/cb,&c))return ex_error();
        uint64_t in=pos%cb;size_t take=n;if(take>cb-in)take=(size_t)(cb-in);
        uint64_t base=((uint64_t)v.heap+(uint64_t)(c-2)*v.spc)*512;
        if(put_bytes(base+in,p,take)<0)return -K_EIO;
        pos+=take;p+=take;n-=take;
    }
    return 0;
}
static int set_dirty(bool dirty) {
    for(unsigned k=0;k<2;k++) {
        uint64_t pos=(uint64_t)k*12*v.boot_ratio*512+106;
        uint8_t f[2];if(!disk_bytes(pos,f,2))return ex_error();
        uint16_t flags=u16(f);flags=dirty?(flags|2U):(flags&~2U);
        p16(f,flags);if(put_bytes(pos,f,2)<0)return -K_EIO;
        /* PercentInUse is an optional hint, excluded from the boot checksum.
         * Mark it unknown before changing the allocation bitmap. */
        if(dirty) {
            uint8_t unknown=0xff;
            if(put_bytes((uint64_t)k*12*v.boot_ratio*512+112,&unknown,1)<0)return -K_EIO;
        }
    }
    return ex_flush();
}
int exfat_finish_clean(void){return ex_flush()<0?-K_EIO:set_dirty(false);}
static int ex_begin(void) {
    if(!v.writable || v.failed)return -K_EROFS;
    if(v.dirty)return 0;
    if(set_dirty(true)<0)return -K_EIO;
    v.dirty=true;return 0;
}
bool exfat_vfs_writable(void){return v.ready && v.writable && !v.failed;}
int exfat_vfs_sync(void){return !v.ready || !v.writable?0:v.failed?-K_EIO:ex_flush();}
static int bitmap_set(uint32_t c,bool used) {
    if(!cluster_ok(c))return ex_error();
    uint64_t bit=(uint64_t)c-2,pos=bit/8;uint8_t b;
    if(!stream_read(&bitmap,pos,&b,1))return ex_error();
    if(used)b|=(uint8_t)(1U<<(bit%8));else b&=(uint8_t)~(1U<<(bit%8));
    return stream_write(&bitmap,pos,&b,1);
}
static int fat_set(uint32_t c,uint32_t next) {
    if(!cluster_ok(c))return ex_error();
    uint8_t b[4];p32(b,next);
    return put_bytes((uint64_t)v.fat*512+(uint64_t)c*4,b,4);
}
static int ex_alloc(uint32_t *out) {
    for(uint32_t c=2;(uint64_t)c-2<v.clusters;c++) {
        uint64_t bit=(uint64_t)c-2;uint8_t byte;
        if(!stream_read(&bitmap,bit/8,&byte,1))return ex_error();
        if(byte&(1U<<(bit%8)))continue;
        /* Clear contents before publishing allocation. */
        uint8_t zero[512]={0};
        uint64_t pos=((uint64_t)v.heap+(uint64_t)(c-2)*v.spc)*512;
        for(unsigned i=0;i<v.spc;i++)if(put_bytes(pos+(uint64_t)i*512,zero,512)<0)return -K_EIO;
        if(ex_flush()<0 || bitmap_set(c,true)<0 || fat_set(c,0xffffffffU)<0 || ex_flush()<0)return -K_EIO;
        *out=c;return 0;
    }
    return -K_ENOSPC;
}
static uint32_t chain_next(uint32_t c){uint32_t next;return fat_next(c,&next) && cluster_ok(next)?next:0;}
static int ex_free(uint32_t c,bool contiguous,uint64_t count) {
    for(uint64_t i=0;i<count && cluster_ok(c);i++) {
        uint32_t next=contiguous?c+1:chain_next(c);
        if(bitmap_set(c,false)<0 || fat_set(c,0)<0)return -K_EIO;
        c=next;
    }
    return ex_flush();
}
static int read_set(struct entry *e,uint8_t set[19*32],unsigned *count) {
    if(!record(&e->parent,e->index,set) || set[0]!=0x85)return ex_error();
    *count=(unsigned)set[1]+1;
    if(*count<3 || *count>19)return ex_error();
    for(unsigned i=1;i<*count;i++)if(!record(&e->parent,e->index+i,set+32*i))return ex_error();
    if(set_sum(set,*count)!=u16(set+2))return ex_error();
    return 0;
}
static int save_set(struct entry *e,uint8_t *set,unsigned count) {
    p16(set+2,set_sum(set,count));
    if(stream_write(&e->parent,e->index*32,set,count*32)<0 || ex_flush()<0)return -K_EIO;
    return 0;
}
static int publish_stream(struct entry *e) {
    uint8_t set[19*32];unsigned count;
    if(read_set(e,set,&count)<0)return -K_EIO;
    set[33]=(uint8_t)(1U|(e->data.contiguous?2U:0U));
    p64(set+40,e->data.valid);p32(set+52,e->data.first);p64(set+56,e->data.size);
    if(save_set(e,set,count)<0)return -K_EIO;
    for(unsigned i=0;i<EX_HANDLES;i++)if(handles[i].used && handles[i].e.ino==e->ino)
        handles[i].e.data=e->data;
    return 0;
}
static int resize_entry(struct entry *e,uint64_t size) {
    if(size==e->data.size)return 0;
    uint64_t cb=cluster_bytes(),oldn=(e->data.size+cb-1)/cb,newn=size/cb+(size%cb!=0);
    if(newn>v.clusters)return -K_ENOSPC;
    if(ex_begin()<0)return -K_EROFS;
    struct stream s=e->data;
    if(newn>oldn) {
        uint32_t tail=0,first=s.first,added=0,last=0;
        if(oldn && !seek_cluster(&s,oldn-1,&tail))return ex_error();
        if(s.contiguous && oldn) {
            for(uint64_t i=0;i<oldn;i++)
                if(fat_set(first+(uint32_t)i,i+1==oldn?0xffffffffU:first+(uint32_t)i+1)<0)return -K_EIO;
            if(ex_flush()<0)return -K_EIO;
        }
        for(uint64_t i=oldn;i<newn;i++) {
            uint32_t c;int rc=ex_alloc(&c);
            if(rc<0) {
                if(added && !v.failed)(void)ex_free(added,false,i-oldn);
                return rc;
            }
            if(last && fat_set(last,c)<0)return -K_EIO;
            if(!added)added=c;
            last=c;
        }
        if(tail) {if(fat_set(tail,added)<0 || ex_flush()<0)return -K_EIO;}
        else first=added;
        s=stream_make(first,size,s.valid,false,true);
    } else if(newn<oldn) {
        uint32_t keep=0,release=s.first;
        if(newn) {
            if(!seek_cluster(&s,newn-1,&keep))return ex_error();
            release=s.contiguous?keep+1:chain_next(keep);
            if(!release)return ex_error();
        }
        bool contig=s.contiguous;
        s=stream_make(newn?s.first:0,size,s.valid<size?s.valid:size,contig && newn,true);
        e->data=s;
        if(publish_stream(e)<0)return -K_EIO;
        if(newn && !contig && (fat_set(keep,0xffffffffU)<0 || ex_flush()<0))return -K_EIO;
        return ex_free(release,contig,oldn-newn);
    } else s.size=size;
    if(size<s.valid)s.valid=size;
    /* Uninitialized data is returned as zero by the valid-data length. */
    e->data=s;return publish_stream(e);
}
int exfat_vfs_ftruncate(int fd,size_t size) {
    if(fd<0 || fd>=EX_HANDLES || !handles[fd].used || !(handles[fd].flags&2))return -K_EINVAL;
    return resize_entry(&handles[fd].e,size);
}
int exfat_vfs_truncate(const char *path,size_t size) {
    int fd=exfat_vfs_open(path,2,0);if(fd<0)return fd;
    int rc=exfat_vfs_ftruncate(fd,size);(void)exfat_vfs_close(fd);return rc;
}
int exfat_vfs_write(int fd,const void *src,size_t n) {
    if(fd<0 || fd>=EX_HANDLES || !handles[fd].used || !(handles[fd].flags&2) || (!src && n))return -K_EINVAL;
    struct handle *h=&handles[fd];if(n>INT32_MAX || n>SIZE_MAX-h->pos)return -K_EINVAL;
    if(!n)return 0;
    if(ex_begin()<0)return -K_EROFS;
    uint64_t end=h->pos+n;
    if(end>h->e.data.size) {int rc=resize_entry(&h->e,end);if(rc<0)return rc;}
    struct stream *s=&h->e.data;
    /* Filling a hole must not expose stale bytes below ValidDataLength. */
    if(h->pos>s->valid) {
        uint8_t zero[512]={0};
        for(uint64_t pos=s->valid;pos<h->pos;) {
            size_t k=h->pos-pos>512?512:(size_t)(h->pos-pos);
            if(stream_write(s,pos,zero,k)<0)return -K_EIO;
            pos+=k;
        }
    }
    if(stream_write(s,h->pos,src,n)<0 || ex_flush()<0)return -K_EIO;
    h->pos+=n;
    if(h->pos>s->valid) {
        s->valid=h->pos;
        if(publish_stream(&h->e)<0)return -K_EIO;
    }
    return (int)n;
}

/* Find space for a directory entry set. The root is a FAT chain with no
 * stream extension; subdirectories carry their length in their parent set. */
static int ex_parent(const char *path,struct entry *parent,const char **name) {
    if(!path || !*path)return -K_EINVAL;
    const char *last=path;for(const char *p=path;*p;p++)if(*p=='/')last=p+1;
    if(!*last)return -K_EINVAL;
    *name=last;*parent=root_entry();
    if(last!=path) {
        char buf[128];size_t n=(size_t)(last-path-1);
        if(!n || n>=sizeof buf)return -K_EINVAL;
        for(size_t i=0;i<n;i++)buf[i]=path[i];
        buf[n]=0;if(lookup(buf,parent) || !parent->dir)return -K_ENOENT;
    }
    return 0;
}
static int extend_dir(struct entry *dir,uint64_t required) {
    struct stream *s=&dir->data;uint64_t cb=cluster_bytes();
    if(dir->ino!=1) {
        if(resize_entry(dir,required)<0)return -K_ENOSPC;
        dir->data.valid=dir->data.size;
        return publish_stream(dir);
    }
    uint32_t c=s->first,next;
    for(uint32_t i=0;i<v.clusters;i++) {
        if(!fat_next(c,&next))return ex_error();
        if(next>=0xfffffff8U) {
            uint32_t added;int rc=ex_alloc(&added);if(rc<0)return rc;
            if(fat_set(c,added)<0 || ex_flush()<0)return -K_EIO;
            (void)cb;return 0;
        }
        c=next;
    }
    return ex_error();
}
static int find_slots(struct entry *dir,unsigned needed,uint64_t *out) {
    unsigned run=0;uint64_t start=0;bool past_end=false;
    for(uint64_t i=0;i<EX_DIR_LIMIT;i++) {
        uint8_t b[32];
        if(!record(&dir->data,i,b)) {
            uint64_t need=(i+needed)*32;
            int rc=extend_dir(dir,need);
            if(rc<0)return rc;
            if(!record(&dir->data,i,b))return ex_error();
        }
        if(!b[0])past_end=true;
        if(past_end || !(b[0]&0x80U)) {
            if(!run)start=i;
            if(++run==needed){*out=start;return 0;}
        } else run=0;
    }
    return -K_ENOSPC;
}
static int insert_set(struct entry *parent,const char *name,const struct entry *source,
                      bool directory,uint64_t *ino) {
    uint16_t units[255];size_t n;
    if(!fs_utf8_to_utf16(name,units,255,&n) || !n ||
       (n==1 && units[0]=='.') || (n==2 && units[0]=='.' && units[1]=='.'))return -K_EINVAL;
    for(size_t i=0;i<n;i++)if(units[i]<32 || units[i]=='"' || units[i]=='*' ||
        units[i]==':' || units[i]=='<' || units[i]=='>' || units[i]=='?' ||
        units[i]=='\\' || units[i]=='|')return -K_EINVAL;
    if(units[n-1]==' ' || units[n-1]=='.')return -K_EINVAL;
    unsigned names=(unsigned)(n+14)/15,count=names+2;
    uint64_t index=0;int rc=find_slots(parent,count,&index);if(rc<0)return rc;
    /* Keep an end marker after a set that consumes the old end marker.
     * Bytes following it may contain stale, formerly deleted entries. */
    bool consumes_end=false;
    for(unsigned i=0;i<count;i++) {
        uint8_t b[32];if(!record(&parent->data,index+i,b))return ex_error();
        if(!b[0])consumes_end=true;
    }
    uint8_t next[32],zero[32]={0};
    if(consumes_end && record(&parent->data,index+count,next) &&
       (stream_write(&parent->data,(index+count)*32,zero,32)<0 || ex_flush()<0))return -K_EIO;
    uint8_t set[19*32]={0};set[0]=0x85;set[1]=(uint8_t)(count-1);
    p16(set+4,directory?0x10:0x20);
    /* 1980-01-01, 00:00 is a valid baseline timestamp. */
    p16(set+10,0x21);p16(set+14,0x21);p16(set+18,0x21);
    set[32]=0xc0;set[33]=1;set[35]=(uint8_t)n;
    p16(set+36,name_hash(units,(unsigned)n));
    if(source) {
        set[33]=(uint8_t)(1U|(source->data.contiguous?2U:0U));
        p64(set+40,source->data.valid);p32(set+52,source->data.first);p64(set+56,source->data.size);
    }
    for(unsigned i=0;i<names;i++) {
        uint8_t *q=set+64+32*i;q[0]=0xc1;
        for(unsigned j=0;j<15;j++)if(i*15+j<n)p16(q+2+2*j,units[i*15+j]);
    }
    p16(set+2,set_sum(set,count));
    /* Publish secondary entries first, then the primary entry. */
    if(stream_write(&parent->data,(index+1)*32,set+32,(count-1)*32)<0 ||
       ex_flush()<0 || stream_write(&parent->data,index*32,set,32)<0 || ex_flush()<0)return -K_EIO;
    if(ino)*ino=index+2+(uint64_t)parent->data.first*EX_DIR_LIMIT;
    return 0;
}
static int create_file(const char *path,bool directory) {
    if(ex_begin()<0)return -K_EROFS;
    struct entry parent,e={0};const char *name;int rc=ex_parent(path,&parent,&name);
    if(rc<0)return rc;
    if(next_entry(parent.data,0,name,&e)==1)return -K_EEXIST;
    e=(struct entry){0};uint32_t c=0;
    if(directory) {
        rc=ex_alloc(&c);if(rc<0)return rc;
        e.data=stream_make(c,cluster_bytes(),cluster_bytes(),true,true);
    } else e.data=stream_make(0,0,0,false,true);
    rc=insert_set(&parent,name,&e,directory,NULL);
    if(rc<0 && c && !v.failed)(void)ex_free(c,true,1);
    return rc;
}
static int delete_set(struct entry *e) {
    uint8_t set[19*32];unsigned count;
    if(read_set(e,set,&count)<0)return -K_EIO;
    set[0]&=0x7f;
    if(stream_write(&e->parent,e->index*32,set,32)<0 || ex_flush()<0)return -K_EIO;
    for(unsigned i=1;i<count;i++)set[32*i]&=0x7f;
    if(stream_write(&e->parent,(e->index+1)*32,set+32,(count-1)*32)<0)return -K_EIO;
    return ex_flush();
}
static int remove_entry(const char *path,bool directory) {
    if(ex_begin()<0)return -K_EROFS;
    struct entry e;if(lookup(path,&e) || e.ino==1)return -K_ENOENT;
    if(e.dir!=directory)return directory?-K_ENOTDIR:-K_EISDIR;
    for(unsigned i=0;i<EX_HANDLES;i++)if(handles[i].used && handles[i].e.ino==e.ino)return -K_EBUSY;
    if(directory) {
        struct entry child;int rc=next_entry(e.data,0,NULL,&child);
        if(rc!=0)return rc<0?-K_EIO:-K_ENOTEMPTY;
    }
    if(delete_set(&e)<0)return -K_EIO;
    uint64_t cb=cluster_bytes(),count=e.data.size/cb+(e.data.size%cb!=0);
    return count?ex_free(e.data.first,e.data.contiguous,count):0;
}
int exfat_vfs_mkdir(const char *p,unsigned mode){(void)mode;return create_file(p,true);}
int exfat_vfs_unlink(const char *p){return remove_entry(p,false);}
int exfat_vfs_rmdir(const char *p){return remove_entry(p,true);}
int exfat_vfs_rename(const char *old,const char *newpath) {
    if(ex_begin()<0)return -K_EROFS;
    struct entry e,parent,d;const char *name;
    if(lookup(old,&e) || e.ino==1)return -K_ENOENT;
    int rc=ex_parent(newpath,&parent,&name);if(rc<0)return rc;
    if(next_entry(parent.data,0,name,&d)==1)return d.ino==e.ino?0:-K_EEXIST;
    if(e.dir && parent.data.first!=e.parent.first)return -K_ENOTSUP;
    uint64_t ino;rc=insert_set(&parent,name,&e,e.dir,&ino);if(rc<0)return rc;
    if(delete_set(&e)<0)return -K_EIO;
    for(unsigned i=0;i<EX_HANDLES;i++)if(handles[i].used && handles[i].e.ino==e.ino) {
        handles[i].e.ino=ino;handles[i].e.parent=parent.data;
        handles[i].e.index=ino-2-(uint64_t)parent.data.first*EX_DIR_LIMIT;
    }
    return 0;
}
