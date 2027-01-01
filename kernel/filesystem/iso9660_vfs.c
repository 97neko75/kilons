#include <kilons/iso9660_vfs.h>
#include <kilons/block.h>
#include <kilons/fs_unicode.h>
#include <stdbool.h>
/* ISO 9660 primary and Joliet volumes. Rock Ridge NM names are read from
 * in-record SUSP fields. Multi-extent files and SUSP continuation areas are
 * rejected rather than exposed as truncated files. */
#define ISO_BLOCK 2048U
#define ISO_HANDLES 64
#define ISO_DIR_LIMIT (1U<<20)
struct iso_entry {uint32_t block,size;uint64_t ino;bool dir;char name[128];};
struct iso_handle {bool used;struct iso_entry e;size_t pos;};
static struct iso_handle handles[ISO_HANDLES];
static int device=-1;
static uint32_t blocks;
static bool joliet,rock;
static struct iso_entry root;
static uint16_t le16(const uint8_t *p){return p[0]|(uint16_t)p[1]<<8;}
static uint16_t be16(const uint8_t *p){return (uint16_t)p[0]<<8|p[1];}
static uint32_t le32(const uint8_t *p){return le16(p)|(uint32_t)le16(p+2)<<16;}
static uint32_t be32(const uint8_t *p){return (uint32_t)be16(p)<<16|be16(p+2);}
static bool dual16(const uint8_t *p,uint16_t *out){*out=le16(p);return *out==be16(p+2);}
static bool dual32(const uint8_t *p,uint32_t *out){*out=le32(p);return *out==be32(p+4);}
static bool bytes(uint64_t pos,void *dst,size_t n,uint32_t limit) {
    uint8_t *out=dst,b[512];
    if(pos>(uint64_t)limit*ISO_BLOCK || n>(uint64_t)limit*ISO_BLOCK-pos)return false;
    while(n) {
        if(!block_read(device,pos/512,b))return false;
        unsigned off=(unsigned)(pos%512);size_t take=512-off;if(take>n)take=n;
        for(size_t i=0;i<take;i++)out[i]=b[off+i];
        pos+=take;out+=take;n-=take;
    }
    return true;
}
static bool signature(const uint8_t *p) {
    return p[1]=='C' && p[2]=='D' && p[3]=='0' && p[4]=='0' && p[5]=='1' && p[6]==1;
}
static bool parse_record(const uint8_t *p,unsigned n,bool use_joliet,bool use_rock,
                         uint32_t limit,struct iso_entry *out) {
    uint32_t block,size;uint16_t seq;
    if(n<34 || p[0]!=n || p[1] || p[26] || p[27] || (p[25]&0x80) ||
       !dual32(p+2,&block) || !dual32(p+10,&size) || !dual16(p+28,&seq) || !seq ||
       block>=limit || (uint64_t)size>(uint64_t)(limit-block)*ISO_BLOCK)return false;
    unsigned len=p[32],end=33+len;
    if(!len || end>n)return false;
    *out=(struct iso_entry){.block=block,.size=size,.ino=(uint64_t)block+2,.dir=(p[25]&2)!=0};
    if(len==1 && p[33]<2){out->name[0]=0;return true;}
    if(use_rock) {
        unsigned off=(end+1)&~1U,used=0;bool found=false,continued=false;
        while(off+4<=n) {
            const uint8_t *r=p+off;unsigned sz=r[2];
            if(sz<4 || sz>n-off || r[3]!=1)return false;
            if(r[0]=='C' && r[1]=='E')return false;
            if(r[0]=='N' && r[1]=='M') {
                if(sz<5 || (r[4]&~1U) || (found && !continued))return false;
                found=true;continued=(r[4]&1)!=0;
                if(sz-5>sizeof(out->name)-1-used)return false;
                for(unsigned j=5;j<sz;j++){
                    if(!r[j] || r[j]=='/')return false;
                    out->name[used++]=(char)r[j];
                }
            }
            if(r[0]=='S' && r[1]=='T')break;
            off+=sz;
        }
        if(found) {if(continued || !used)return false;out->name[used]=0;return true;}
    }
    if(use_joliet) {
        if(len&1)return false;
        uint16_t units[127];unsigned count=len/2;
        if(count>127)return false;
        for(unsigned i=0;i<count;i++)units[i]=be16(p+33+2*i);
        while(count && units[count-1]>='0' && units[count-1]<='9') {
            unsigned j=count;while(j && units[j-1]>='0' && units[j-1]<='9')j--;
            if(j && units[j-1]==';')count=j-1;
            break;
        }
        if(count && units[count-1]=='.')count--;
        return count && fs_utf16_to_utf8(units,count,out->name,sizeof out->name);
    }
    unsigned used=0;
    while(used<len && p[33+used]!=';') {
        unsigned c=p[33+used];
        if(!c || c=='/' || c>127 || used>=sizeof(out->name)-1)return false;
        out->name[used++]=(char)c;
    }
    if(used && out->name[used-1]=='.')used--;
    out->name[used]=0;return used!=0;
}
static bool volume_desc(const uint8_t *p,uint32_t *limit,struct iso_entry *entry,bool j) {
    uint16_t size,seq;uint32_t total;
    if(!dual16(p+128,&size) || size!=ISO_BLOCK || !dual16(p+124,&seq) || !seq ||
       !dual32(p+80,&total) || !total)return false;
    if(!parse_record(p+156,p[156],j,false,total,entry) || !entry->dir)return false;
    *limit=total;entry->ino=1;return true;
}
int iso9660_vfs_attach(int disk) {
    uint64_t sectors;bool writable;uint8_t p[ISO_BLOCK];
    device=-1;blocks=0;joliet=rock=false;
    if(!block_info(disk,&sectors,&writable) || sectors<68)return -1;
    device=disk;
    uint32_t limit=sectors/4>UINT32_MAX?UINT32_MAX:(uint32_t)(sectors/4);
    struct iso_entry primary={0},supp={0};uint32_t primary_n=0,supp_n=0;
    bool found=false,term=false,have_j=false;
    for(unsigned i=16;i<80;i++) {
        if(!bytes((uint64_t)i*ISO_BLOCK,p,sizeof p,limit) || !signature(p))goto fail;
        if(p[0]==255){term=true;break;}
        if(p[0]==1) {
            if(found || !volume_desc(p,&primary_n,&primary,false))goto fail;
            found=true;
        } else if(p[0]==2 && p[88]=='%' && p[89]=='/' && (p[90]=='@' || p[90]=='C' || p[90]=='E')) {
            if(!volume_desc(p,&supp_n,&supp,true))goto fail;
            have_j=true;
        }
    }
    if(!found || !term || primary_n>sectors/4 || (have_j && supp_n>sectors/4))goto fail;
    root=have_j?supp:primary;blocks=have_j?supp_n:primary_n;joliet=have_j;
    if(!joliet) {
        uint8_t dot[256];uint64_t pos=(uint64_t)root.block*ISO_BLOCK;
        if(!bytes(pos,dot,1,blocks) || dot[0]<34 || !bytes(pos,dot,dot[0],blocks))goto fail;
        unsigned off=(33+dot[32]+1)&~1U;
        if(off+7<=dot[0] && dot[off]=='S' && dot[off+1]=='P' && dot[off+2]==7 &&
           dot[off+3]==1 && dot[off+4]==0xbe && dot[off+5]==0xef && dot[off+6]==0)rock=true;
    }
    for(unsigned i=0;i<ISO_HANDLES;i++)handles[i].used=false;
    return 0;
fail:
    device=-1;return -1;
}
void iso9660_vfs_detach(void){device=-1;for(unsigned i=0;i<ISO_HANDLES;i++)handles[i].used=false;}
static bool equal(const char *,const char *);
static int entry_at(const struct iso_entry *dir,unsigned index,const char *match,struct iso_entry *out) {
    uint64_t base=(uint64_t)dir->block*ISO_BLOCK;uint32_t pos=0;unsigned seen=0,steps=0;
    while(pos<dir->size && steps++<ISO_DIR_LIMIT) {
        uint8_t p[256];if(!bytes(base+pos,p,1,blocks))return -1;
        unsigned n=p[0],remain=ISO_BLOCK-(pos%ISO_BLOCK);
        if(!n){if(remain>dir->size-pos)return 0;pos+=remain;continue;}
        if(n>remain || n>dir->size-pos || !bytes(base+pos,p,n,blocks))return -1;
        struct iso_entry e;
        if(!parse_record(p,n,joliet,rock,blocks,&e))return -1;
        e.ino=(uint64_t)dir->block*ISO_BLOCK+pos+2;
        pos+=n;
        if(!e.name[0])continue;
        if(match ? equal(e.name,match) : seen++==index){*out=e;return 1;}
    }
    return pos>=dir->size?0:-1;
}
static bool equal(const char *a,const char *b){while(*a && *a==*b){a++;b++;}return *a==*b;}
static int lookup(const char *path,struct iso_entry *e) {
    if(device<0 || !path || !e)return -1;
    *e=root;
    while(*path) {
        char part[128];unsigned n=0;
        while(*path && *path!='/'){if(n+1>=sizeof part)return -1;part[n++]=*path++;}
        part[n]=0;if(*path=='/')path++;
        if(!n || !e->dir)return -1;
        struct iso_entry dir=*e;
        if(entry_at(&dir,0,part,e)!=1)return -1;
    }
    return 0;
}
static void info(const struct iso_entry *e,struct ramfs_info *out) {
    *out=(struct ramfs_info){.is_dir=e->dir,.size=e->dir?0:e->size,.mode=e->dir?0555:0444,
        .ino=e->ino,.links=1,.blocks=(e->size+511ULL)/512};
}
int iso9660_vfs_stat(const char *p,struct ramfs_info *out) {
    struct iso_entry e;if(!out || lookup(p,&e))return -1;
    info(&e,out);return 0;
}
int iso9660_vfs_readdir(const char *p,unsigned i,struct ramfs_dirent *out) {
    struct iso_entry e;if(!out || lookup(p,&e) || !e.dir)return -1;
    int rc=entry_at(&e,i,0,&e);
    if(rc==1){for(unsigned j=0;;j++){out->name[j]=e.name[j];if(!e.name[j])break;}out->is_dir=e.dir;}
    return rc;
}
int iso9660_vfs_open(const char *p,unsigned f,int create) {
    struct iso_entry e;if(f!=1 || create || lookup(p,&e) || e.dir)return -1;
    for(unsigned i=0;i<ISO_HANDLES;i++)if(!handles[i].used){handles[i]=(struct iso_handle){true,e,0};return (int)i;}
    return -1;
}
int iso9660_vfs_close(int fd){if(fd<0 || fd>=ISO_HANDLES || !handles[fd].used)return -1;handles[fd].used=false;return 0;}
int iso9660_vfs_seek(int fd,size_t pos){if(fd<0 || fd>=ISO_HANDLES || !handles[fd].used)return -1;handles[fd].pos=pos;return 0;}
int iso9660_vfs_read(int fd,void *out,size_t n) {
    if(fd<0 || fd>=ISO_HANDLES || !handles[fd].used || (!out && n))return -1;
    struct iso_handle *h=&handles[fd];if(h->pos>=h->e.size)return 0;
    if(n>h->e.size-h->pos)n=h->e.size-h->pos;
    if(n>INT32_MAX)n=INT32_MAX;
    if(!bytes((uint64_t)h->e.block*ISO_BLOCK+h->pos,out,n,blocks))return -1;
    h->pos+=n;return (int)n;
}
int iso9660_vfs_fstat(int fd,struct ramfs_info *out) {
    if(!out || fd<0 || fd>=ISO_HANDLES || !handles[fd].used)return -1;
    info(&handles[fd].e,out);return 0;
}
