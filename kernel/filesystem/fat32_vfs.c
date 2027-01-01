#include <stddef.h>
#include <stdint.h>
#include <kilons/block.h>
#include <kilons/fat32_vfs.h>
#include <kilons/fs_unicode.h>
#include <kilons/kerrno.h>
#include "../../include/block_identity.h"
#include <stdbool.h>
/* FAT32 with validated VFAT names and ordered writes on flush-capable devices. */
#define SECTOR 512U
#define HANDLES 64U
#define MAX_WALK 700000U
struct fat_volume {
    int device,ready;
    uint64_t total,fat_start,fat_sectors,data_start;
    uint32_t root,clusters,spc,active,fats;
    uint64_t fsinfo[2];
    bool writable,dirty,failed,mirror;
};
static struct fat_volume vol;
struct fat_entry {char name[128];uint32_t cluster,size;uint64_t ino;int is_dir;struct file_times times;};
struct fat_handle {int used;uint32_t first,size;size_t offset;uint64_t ino;struct file_times times;unsigned flags;};
static struct fat_handle handles[HANDLES];
static uint16_t le16(const uint8_t *p){return (uint16_t)(p[0]|((uint16_t)p[1]<<8));}
static uint32_t le32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
/* FAT stores calendar values without a timezone. Interpret them as UTC
 * consistently with the clock used by the rest of the system. */
static int64_t fat_timestamp(unsigned date,unsigned clock) {
    unsigned year=1980+(date>>9),month=(date>>5)&15,day=date&31;
    unsigned hour=clock>>11,minute=(clock>>5)&63,second=(clock&31)*2;
    if(!month || month>12 || !day || hour>23 || minute>59 || second>59)return 0;
    static const unsigned lengths[]={31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned days=0;
    for(unsigned y=1970;y<year;y++)days+=365+(y%4==0 && (y%100!=0 || y%400==0));
    for(unsigned m=1;m<month;m++)days+=lengths[m-1]+(m==2 && year%4==0 && year!=2100);
    return ((int64_t)(days+day-1)*24+hour)*3600+minute*60+second;
}
static int read_sector(uint64_t lba,uint8_t dst[SECTOR]) {
    return vol.ready && lba<vol.total && block_read(vol.device,lba,dst);
}
static int valid(uint32_t cluster){return cluster>=2 && cluster<vol.clusters+2;}
static uint32_t next_cluster(uint32_t cluster) {
    if(!valid(cluster))return 0;
    uint64_t offset=(uint64_t)cluster*4U;
    uint64_t fat_lba=vol.fat_start+(uint64_t)vol.active*vol.fat_sectors+offset/SECTOR;
    if(offset/SECTOR>=vol.fat_sectors)return 0;
    uint8_t sector[SECTOR];
    if(!read_sector(fat_lba,sector))return 0;
    uint32_t next=le32(sector+(offset%SECTOR))&0x0fffffffU;
    return valid(next)?next:0;
}
static int letter_eq(char a,char b) {
    if(a>='a' && a<='z')a=(char)(a-'a'+'A');
    if(b>='a' && b<='z')b=(char)(b-'a'+'A');
    return a==b;
}
static int name_eq(const char *a,const char *b) {
    while(*a && *b)if(!letter_eq(*a++,*b++))return 0;
    return *a==*b;
}
static void short_name(const uint8_t *record,char out[13]) {
    unsigned n=0;
    for(unsigned i=0;i<8 && record[i]!=' ';i++) {
        char ch=(char)record[i];
        if(i==0 && (unsigned char)ch==0x05U)ch=(char)0xe5;
        out[n++]=ch;
    }
    if(record[8]!=' ') {
        out[n++]='.';
        for(unsigned i=8;i<11 && record[i]!=' ';i++)out[n++]=(char)record[i];
    }
    out[n]=0;
}
static uint8_t alias_checksum(const uint8_t *d) {
    uint8_t sum=0;
    for(unsigned i=0;i<11;i++)sum=(uint8_t)(((sum>>1)|(sum<<7))+d[i]);
    return sum;
}
struct long_name {
    uint16_t chars[260];
    unsigned expected,total;
    uint8_t checksum;
};
static void lfn_piece(struct long_name *l,const uint8_t *d) {
    unsigned seq=d[0]&31U;
    if((d[0]&0xa0U) || !seq || seq>20 || d[12] || le16(d+26)) {
        l->expected=l->total=0;return;
    }
    if(d[0]&0x40U) {l->total=seq;l->expected=seq;l->checksum=d[13];}
    if(!l->expected || seq!=l->expected || d[13]!=l->checksum) {
        l->expected=l->total=0;return;
    }
    static const unsigned offsets[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};
    for(unsigned j=0;j<13;j++)l->chars[(seq-1)*13+j]=le16(d+offsets[j]);
    l->expected--;
}
static int lfn_finish(struct long_name *l,const uint8_t *alias,char out[128]) {
    if(l->expected || !l->total || l->checksum!=alias_checksum(alias))return 0;
    unsigned n=0,limit=l->total*13;
    while(n<limit && l->chars[n] && l->chars[n]!=0xffff)n++;
    if(!n || n>255 || (n<limit && l->chars[n]!=0))return 0;
    for(unsigned i=n+1;i<limit;i++)if(l->chars[i]!=0xffff)return 0;
    return fs_utf16_to_utf8(l->chars,n,out,128);
}
/* Return 1=entry, 0=end of directory, -1=I/O/corrupt chain. */
static int dir_entry(uint32_t first,unsigned index,const char *match,struct fat_entry *out) {
    uint32_t c=first;unsigned seen=0;
    struct long_name lfn={0};
    uint32_t limit=vol.clusters<MAX_WALK?vol.clusters:MAX_WALK;
    for(uint32_t hop=0;valid(c) && hop<limit;hop++,c=next_cluster(c)) {
        for(unsigned s=0;s<vol.spc;s++) {
            uint64_t lba=(uint64_t)vol.data_start+(uint64_t)(c-2)*vol.spc+s;
            if(lba>=vol.total)return -1;
            uint8_t sector[SECTOR];
            if(!read_sector(lba,sector))return -1;
            for(unsigned j=0;j<SECTOR;j+=32) {
                const uint8_t *d=sector+j;
                if(d[0]==0)return 0;
                if(d[0]==0xe5){lfn=(struct long_name){0};continue;}
                if(d[11]==0x0f){lfn_piece(&lfn,d);continue;}
                if(d[11]&0x08){lfn=(struct long_name){0};continue;}
                char name[128];
                if(!lfn_finish(&lfn,d,name))short_name(d,name);
                lfn=(struct long_name){0};
                if((name[0]=='.' && !name[1]) || (name[0]=='.' && name[1]=='.' && !name[2]))continue;
                if(match) {
                    char alias[13];short_name(d,alias);
                    if(!name_eq(name,match) && !name_eq(alias,match))continue;
                } else if(seen++!=index)continue;
                unsigned k=0;while(name[k]){out->name[k]=name[k];k++;}out->name[k]=0;
                out->cluster=((uint32_t)le16(d+20)<<16)|le16(d+26);
                out->times.access=fat_timestamp(le16(d+18),0);
                out->times.modify=fat_timestamp(le16(d+24),le16(d+22));
                out->times.change=out->times.modify;
                out->size=le32(d+28);out->is_dir=!!(d[11]&0x10);
                out->ino=((uint64_t)lba<<5)|(j/32U);
                return 1;
            }
        }
        if(!next_cluster(c))return 0;
    }
    return -1;
}
/* Backend paths have no leading '/' and use canonical components. */
static int lookup(const char *path,struct fat_entry *out) {
    if(!vol.ready || !path || !out)return -1;
    if(!*path){*out=(struct fat_entry){{0},vol.root,0,1,1,{0}};return 0;}
    uint32_t parent=vol.root;
    const char *p=path;
    while(*p) {
        char part[128];unsigned n=0;
        while(*p && *p!='/') {
            if(n+1>=sizeof(part))return -1;
            part[n++]=*p++;
        }
        part[n]=0;
        if(*p=='/')p++;
        if(dir_entry(parent,0,part,out)!=1)return -1;
        if(*p) {
            if(!out->is_dir || !valid(out->cluster))return -1;
            parent=out->cluster;
        }
    }
    return 0;
}
int fat32_vfs_attach(int device) {
    uint64_t sectors=0;bool writable=false;uint8_t b[SECTOR];
    vol.ready=0;
    if(!block_info(device,&sectors,&writable) || !sectors || !block_read(device,0,b))return -1;
    unsigned bytes=le16(b+11);
    if(b[510]!=0x55 || b[511]!=0xaa ||
       (bytes!=512 && bytes!=1024 && bytes!=2048 && bytes!=4096) || le16(b+17)!=0)return -1;
    unsigned ratio=bytes/SECTOR;
    uint32_t reserved=le16(b+14),fat=le32(b+36),root=le32(b+44);
    uint64_t total=(uint64_t)(le16(b+19)?le16(b+19):le32(b+32))*ratio;
    uint8_t spc=b[13],fats=b[16];
    if(!reserved || !fat || !fats || fats>4 || !spc || spc>128 || (spc&(spc-1)) ||
        !total || total>sectors)return -1;
    uint64_t overhead=((uint64_t)reserved+(uint64_t)fats*fat)*ratio;
    if(overhead>=total)return -1;
    uint64_t cluster_count=(total-overhead)/(spc*ratio);
    if(cluster_count>0x0ffffff5U)return -1;
    uint32_t clusters=(uint32_t)cluster_count;
    if(clusters<65525 || clusters>0x0ffffff5U || root<2 || root>=clusters+2 ||
       (uint64_t)fat*bytes/4<clusters+2)return -1;
    struct block_identity identity;
    writable=writable && block_identity(device,&identity) && (identity.flags&BLOCK_ID_FLUSH);
    unsigned ext=le16(b+40),active=(ext&0x80U)?ext&15U:0;
    if(active>=fats)return -1;
    vol=(struct fat_volume){.device=device,.ready=1,.total=total,
        .fat_start=(uint64_t)reserved*ratio,.fat_sectors=(uint64_t)fat*ratio,
        .data_start=overhead,.root=root,.clusters=clusters,.spc=spc*ratio,
        .active=active,.fats=fats,.writable=writable,.mirror=!(ext&0x80U)};
    unsigned info=le16(b+48),backup=le16(b+50);
    if(info && info<reserved) {
        vol.fsinfo[0]=(uint64_t)info*ratio;
        if(backup && backup<reserved && info<reserved-backup)
            vol.fsinfo[1]=(uint64_t)(backup+info)*ratio;
    }
    uint8_t status[SECTOR];
    if(!read_sector(vol.fat_start+(uint64_t)active*vol.fat_sectors,status)) {
        vol.ready=0;return -1;
    }
    /* A dirty or hard-error volume needs an external consistency check. */
    if((le32(status+4)&0x0c000000U)!=0x0c000000U)vol.writable=false;
    for(unsigned i=0;i<HANDLES;i++)handles[i].used=0;
    return 0;
}
static void info_from_entry(const struct fat_entry *entry,struct ramfs_info *out) {
    out->is_dir=entry->is_dir;out->size=entry->is_dir?0:entry->size;
    out->mode=entry->is_dir?(vol.writable?0777U:0555U):(vol.writable?0666U:0444U);out->uid=0;out->gid=0;out->ino=entry->ino;out->links=1;out->times=entry->times;out->blocks=((uint64_t)out->size+511)/512;
}
int fat32_vfs_stat(const char *path,struct ramfs_info *out) {
    struct fat_entry e;if(!out || lookup(path,&e)<0)return -1;
    info_from_entry(&e,out);return 0;
}
int fat32_vfs_readdir(const char *path,unsigned index,struct ramfs_dirent *out) {
    struct fat_entry dir,e;
    if(!out || lookup(path,&dir)<0 || !dir.is_dir || !valid(dir.cluster))return -1;
    int rc=dir_entry(dir.cluster,index,0,&e);
    if(rc==1){unsigned i=0;while(e.name[i]){out->name[i]=e.name[i];i++;}out->name[i]=0;out->is_dir=e.is_dir;}
    return rc;
}
static int create_entry(const char *,bool);
static int update_entry(uint64_t,uint32_t,uint32_t);
static int resize_handle(struct fat_handle *,size_t);
int fat32_vfs_open(const char *path,unsigned flags,int create) {
    if(!flags || (flags&~3U) || ((flags&2U) && (!vol.writable || vol.failed)))return -K_EROFS;
    struct fat_entry e;
    if(lookup(path,&e)<0) {
        if(!create || !vol.writable || vol.failed)return -K_ENOENT;
        int rc=create_entry(path,false);if(rc<0)return rc;
        if(lookup(path,&e)<0)return -K_EIO;
    }
    if(e.is_dir)return -K_EISDIR;
    if(e.size && !valid(e.cluster))return -K_EIO;
    for(unsigned i=0;i<HANDLES;i++)if(!handles[i].used) {
        handles[i]=(struct fat_handle){1,e.cluster,e.size,0,e.ino,e.times,flags};return (int)i;
    }
    return -K_ENOSPC;
}
int fat32_vfs_close(int fd) {
    if(fd<0 || fd>=(int)HANDLES || !handles[fd].used)return -1;
    handles[fd].used=0;return 0;
}
int fat32_vfs_seek(int fd,size_t off) {
    if(fd<0 || fd>=(int)HANDLES || !handles[fd].used)return -1;
    handles[fd].offset=off;return 0;
}
int fat32_vfs_read(int fd,void *dst,size_t count) {
    if(fd<0 || fd>=(int)HANDLES || !handles[fd].used || (!dst && count))return -1;
    struct fat_handle *h=&handles[fd];
    if(h->offset>=h->size)return 0;
    size_t remain=h->size-h->offset;
    if(remain>count)remain=count;
    if(remain>2147483647U)remain=2147483647U;
    if(!remain)return 0;
    uint64_t cluster_bytes=(uint64_t)vol.spc*SECTOR;
    uint64_t skip=h->offset/cluster_bytes;
    if(skip>vol.clusters)return -1;
    uint32_t c=h->first;
    for(uint64_t i=0;i<skip;i++){c=next_cluster(c);if(!c)return -1;}
    size_t copied=0;
    while(copied<remain && valid(c)) {
        size_t within=(h->offset+copied)%cluster_bytes;
        uint64_t lba=(uint64_t)vol.data_start+(uint64_t)(c-2)*vol.spc+within/SECTOR;
        if(lba>=vol.total)return -1;
        uint8_t sector[SECTOR];if(!read_sector(lba,sector))return -1;
        size_t pos=within%SECTOR,n=SECTOR-pos;
        if(n>remain-copied)n=remain-copied;
        for(size_t i=0;i<n;i++)((uint8_t *)dst)[copied+i]=sector[pos+i];
        copied+=n;
        if(copied<remain && (h->offset+copied)%cluster_bytes==0)c=next_cluster(c);
    }
    if(copied!=remain)return -1;
    h->offset+=copied;return (int)copied;
}
int fat32_vfs_fstat(int fd,struct ramfs_info *out) {
    if(!out || fd<0 || fd>=(int)HANDLES || !handles[fd].used)return -1;
    struct fat_handle *h=&handles[fd];
    *out=(struct ramfs_info){0,h->size,vol.writable?0666U:0444U,0,0,h->ino,1,h->times,((uint64_t)h->size+511)/512};return 0;
}

/* Metadata updates are ordered and flushed. A failed write quarantines this
 * mount; the dirty flag remains set until a successful clean unmount. */
static void put16(uint8_t *p,uint32_t n){p[0]=(uint8_t)n;p[1]=(uint8_t)(n>>8);}
static void put32(uint8_t *p,uint32_t n){put16(p,n);put16(p+2,n>>16);}
static int io_fail(void){vol.failed=true;return -K_EIO;}
static int write_sector(uint64_t lba,const uint8_t *b) {
    if(!vol.writable || vol.failed)return -K_EROFS;
    if(lba>=vol.total || !block_write(vol.device,lba,b))return io_fail();
    return 0;
}
static int flush_disk(void){return block_flush(vol.device)?0:io_fail();}
static int fat_store_raw(uint32_t c,uint32_t value) {
    uint64_t offset=(uint64_t)c*4;
    if(offset/SECTOR>=vol.fat_sectors)return io_fail();
    for(unsigned i=0;i<vol.fats;i++) {
        if(!vol.mirror && i!=vol.active)continue;
        uint64_t lba=vol.fat_start+(uint64_t)i*vol.fat_sectors+offset/SECTOR;
        uint8_t b[SECTOR];if(!read_sector(lba,b))return io_fail();
        unsigned off=(unsigned)(offset%SECTOR);
        put32(b+off,(le32(b+off)&0xf0000000U)|(value&0x0fffffffU));
        if(write_sector(lba,b)<0)return -K_EIO;
    }
    return 0;
}
static bool fat_value(uint32_t c,uint32_t *out) {
    uint64_t off=(uint64_t)c*4;uint8_t b[SECTOR];
    if(off/SECTOR>=vol.fat_sectors ||
       !read_sector(vol.fat_start+(uint64_t)vol.active*vol.fat_sectors+off/SECTOR,b))return false;
    *out=le32(b+off%SECTOR)&0x0fffffffU;return true;
}
/* FSInfo counts are hints. Invalidate them before changing the allocation
 * table so other implementations can reconstruct them after a crash. */
static int invalidate_fsinfo(void) {
    for(unsigned i=0;i<2;i++)if(vol.fsinfo[i]) {
        uint8_t b[SECTOR];if(!read_sector(vol.fsinfo[i],b))return io_fail();
        if(le32(b)!=0x41615252U || le32(b+484)!=0x61417272U ||
           le32(b+508)!=0xaa550000U)continue;
        put32(b+488,0xffffffffU);put32(b+492,0xffffffffU);
        if(write_sector(vol.fsinfo[i],b)<0)return -K_EIO;
    }
    return flush_disk();
}
static int begin_write(void) {
    if(!vol.writable || vol.failed)return -K_EROFS;
    if(vol.dirty)return 0;
    uint32_t v;if(!fat_value(1,&v))return io_fail();
    if(fat_store_raw(1,v&~0x08000000U)<0 || flush_disk()<0)return -K_EIO;
    vol.dirty=true;return invalidate_fsinfo();
}
bool fat32_vfs_writable(void){return vol.ready && vol.writable && !vol.failed;}
int fat32_vfs_sync(void){return !vol.ready || !vol.writable?0:vol.failed?-K_EIO:flush_disk();}
int fat32_vfs_detach(void) {
    if(vol.ready && vol.failed)return -K_EIO;
    if(vol.ready && vol.dirty) {
        uint32_t v;
        if(flush_disk()<0 || !fat_value(1,&v) ||
           fat_store_raw(1,v|0x08000000U)<0 || flush_disk()<0)return -K_EIO;
    }
    vol.ready=0;return 0;
}
static int clear_cluster(uint32_t c) {
    uint8_t zero[SECTOR]={0};
    uint64_t start=vol.data_start+(uint64_t)(c-2)*vol.spc;
    for(unsigned i=0;i<vol.spc;i++)if(write_sector(start+i,zero)<0)return -K_EIO;
    return 0;
}
static int allocate_cluster(uint32_t *out) {
    for(uint32_t c=2;c<vol.clusters+2;c++) {
        uint32_t v;if(!fat_value(c,&v))return io_fail();
        if(v)continue;
        /* Clear old data before exposing the cluster to any file. */
        if(clear_cluster(c)<0 || flush_disk()<0 || fat_store_raw(c,0x0fffffffU)<0 ||
           flush_disk()<0)return -K_EIO;
        *out=c;return 0;
    }
    return -K_ENOSPC;
}
static int free_chain(uint32_t c) {
    for(uint32_t n=0;valid(c) && n<vol.clusters;n++) {
        uint32_t next=next_cluster(c);
        if(fat_store_raw(c,0)<0)return -K_EIO;
        c=next;
    }
    return flush_disk();
}
static int update_entry(uint64_t ino,uint32_t first,uint32_t size) {
    uint64_t lba=ino>>5;unsigned off=(unsigned)(ino&31U)*32;
    uint8_t b[SECTOR];if(!read_sector(lba,b) || !b[off] || b[off]==0xe5 || b[off+11]==15)return io_fail();
    put16(b+off+20,first>>16);put16(b+off+26,first);put32(b+off+28,size);
    return write_sector(lba,b)<0 || flush_disk()<0?-K_EIO:0;
}
static void publish(uint64_t ino,uint32_t first,uint32_t size) {
    for(unsigned i=0;i<HANDLES;i++)if(handles[i].used && handles[i].ino==ino) {
        handles[i].first=first;handles[i].size=size;
    }
}
static uint32_t cluster_at(uint32_t first,uint64_t index) {
    if(index>=vol.clusters)return 0;
    uint32_t c=first;
    while(index-- && valid(c))c=next_cluster(c);
    return valid(c)?c:0;
}
static int resize_handle(struct fat_handle *h,size_t size) {
    if(size>UINT32_MAX)return -K_EINVAL;
    if(size==h->size)return 0;
    if(begin_write()<0)return -K_EROFS;
    uint64_t cb=(uint64_t)vol.spc*SECTOR;
    uint64_t oldn=(h->size+cb-1)/cb,newn=(size+cb-1)/cb;
    uint32_t first=h->first;
    if(newn>oldn) {
        uint32_t tail=oldn?cluster_at(first,oldn-1):0;
        if(oldn && !tail)return io_fail();
        uint32_t added=0,last=0;
        for(uint64_t i=oldn;i<newn;i++) {
            uint32_t c;int rc=allocate_cluster(&c);
            if(rc<0) {
                if(added && !vol.failed)(void)free_chain(added);
                return rc;
            }
            if(last) {
                if(fat_store_raw(last,c)<0 || flush_disk()<0)return -K_EIO;
            } else added=c;
            last=c;
        }
        if(tail) {
            if(fat_store_raw(tail,added)<0 || flush_disk()<0)return -K_EIO;
        } else first=added;
    } else if(newn<oldn) {
        uint32_t keep=newn?cluster_at(first,newn-1):0;
        uint32_t release=newn?next_cluster(keep):first;
        if(newn && (!keep || !release))return io_fail();
        if(update_entry(h->ino,newn?first:0,(uint32_t)size)<0)return -K_EIO;
        publish(h->ino,newn?first:0,(uint32_t)size);
        if(newn && (fat_store_raw(keep,0x0fffffffU)<0 || flush_disk()<0))return -K_EIO;
        if(free_chain(release)<0)return -K_EIO;
        return 0;
    }
    /* Zero the exposed part of a previously allocated last cluster. */
    if(size>h->size && h->size%cb) {
        uint32_t c=cluster_at(first,h->size/cb);if(!c)return io_fail();
        uint64_t pos=h->size,end=(h->size/cb+1)*cb;if(end>size)end=size;
        while(pos<end) {
            uint64_t lba=vol.data_start+(uint64_t)(c-2)*vol.spc+(pos%cb)/SECTOR;
            uint8_t b[SECTOR];if(!read_sector(lba,b))return io_fail();
            unsigned off=(unsigned)(pos%SECTOR);
            size_t n=SECTOR-off;if(n>end-pos)n=(size_t)(end-pos);
            for(size_t i=0;i<n;i++)b[off+i]=0;
            if(write_sector(lba,b)<0)return -K_EIO;
            pos+=n;
        }
        if(flush_disk()<0)return -K_EIO;
    }
    if(update_entry(h->ino,first,(uint32_t)size)<0)return -K_EIO;
    publish(h->ino,first,(uint32_t)size);return 0;
}
int fat32_vfs_ftruncate(int fd,size_t size) {
    if(fd<0 || fd>=(int)HANDLES || !handles[fd].used || !(handles[fd].flags&2))return -K_EINVAL;
    return resize_handle(&handles[fd],size);
}
int fat32_vfs_truncate(const char *path,size_t size) {
    int fd=fat32_vfs_open(path,2,0);if(fd<0)return fd;
    int rc=fat32_vfs_ftruncate(fd,size);(void)fat32_vfs_close(fd);return rc;
}
int fat32_vfs_write(int fd,const void *src,size_t count) {
    if(fd<0 || fd>=(int)HANDLES || !handles[fd].used || !(handles[fd].flags&2) || (!src && count))return -K_EINVAL;
    struct fat_handle *h=&handles[fd];
    if(count>INT32_MAX || h->offset>UINT32_MAX || count>UINT32_MAX-h->offset)return -K_EINVAL;
    if(!count)return 0;
    if(begin_write()<0)return -K_EROFS;
    /* Allocate and zero holes before writing. A failed allocation never grows
     * the visible file size. Allocated tail clusters remain owned by it. */
    size_t end=h->offset+count;
    if(end>h->size) {int rc=resize_handle(h,end);if(rc<0)return rc;}
    uint64_t cb=(uint64_t)vol.spc*SECTOR;
    uint32_t c=cluster_at(h->first,h->offset/cb);if(!c)return io_fail();
    size_t done=0;
    while(done<count) {
        uint64_t pos=h->offset+done;
        unsigned off=(unsigned)(pos%SECTOR);
        uint64_t lba=vol.data_start+(uint64_t)(c-2)*vol.spc+(pos%cb)/SECTOR;
        uint8_t b[SECTOR];size_t n=SECTOR-off;if(n>count-done)n=count-done;
        if((off || n!=SECTOR) && !read_sector(lba,b))break;
        for(size_t i=0;i<n;i++)b[off+i]=((const uint8_t *)src)[done+i];
        if(write_sector(lba,b)<0)break;
        done+=n;
        if(done<count && (h->offset+done)%cb==0)c=next_cluster(c);
        if(!valid(c))break;
    }
    h->offset+=done;
    return done?(int)done:-K_EIO;
}

static bool slot_at(uint32_t dir,uint64_t index,uint64_t *lba,unsigned *off) {
    uint64_t per=(uint64_t)vol.spc*16;
    uint32_t c=cluster_at(dir,index/per);if(!c)return false;
    *lba=vol.data_start+(uint64_t)(c-2)*vol.spc+(index%per)/16;
    *off=(unsigned)(index%16)*32;return true;
}
static int slot_read(uint32_t dir,uint64_t index,uint8_t *entry) {
    uint64_t lba;unsigned off;uint8_t b[SECTOR];
    if(!slot_at(dir,index,&lba,&off))return -1;
    if(!read_sector(lba,b))return io_fail();
    for(unsigned i=0;i<32;i++)entry[i]=b[off+i];
    return 0;
}
static int slot_write(uint32_t dir,uint64_t index,const uint8_t *entry) {
    uint64_t lba;unsigned off;uint8_t b[SECTOR];
    if(!slot_at(dir,index,&lba,&off) || !read_sector(lba,b))return io_fail();
    for(unsigned i=0;i<32;i++)b[off+i]=entry[i];
    return write_sector(lba,b);
}
static int parent_name(const char *path,uint32_t *dir,const char **name) {
    if(!path || !*path)return -K_EINVAL;
    const char *last=path;for(const char *p=path;*p;p++)if(*p=='/')last=p+1;
    if(!*last)return -K_EINVAL;
    *name=last;*dir=vol.root;
    if(last!=path) {
        char parent[128];size_t n=(size_t)(last-path-1);
        if(!n || n>=sizeof parent)return -K_EINVAL;
        for(size_t i=0;i<n;i++)parent[i]=path[i];
        parent[n]=0;
        struct fat_entry e;if(lookup(parent,&e)<0 || !e.is_dir)return -K_ENOENT;
        *dir=e.cluster;
    }
    return 0;
}
static bool alias_used(uint32_t dir,const uint8_t *alias) {
    uint8_t e[32];
    for(uint64_t i=0;i<(uint64_t)vol.clusters*vol.spc*16;i++) {
        if(slot_read(dir,i,e)<0 || !e[0])return false;
        if(e[0]==0xe5 || e[11]==15)continue;
        unsigned j=0;while(j<11 && e[j]==alias[j])j++;
        if(j==11)return true;
    }
    return true;
}
static uint8_t dos_char(uint16_t c) {
    if(c>='a' && c<='z')c-=32;
    if((c>='A' && c<='Z') || (c>='0' && c<='9') ||
       c=='_' || c=='-' || c=='$' || c=='~' || c=='!')return (uint8_t)c;
    return '_';
}
static bool make_alias(uint32_t dir,const uint16_t *name,size_t n,uint8_t a[11],bool *lfn) {
    size_t dot=n;for(size_t i=0;i<n;i++)if(name[i]=='.')dot=i;
    size_t base=dot,ext=dot<n?n-dot-1:0;
    if(!base)return false;
    bool simple=base<=8 && ext<=3;
    for(size_t i=0;i<n;i++)if(i!=dot &&
        (name[i]>127 || dos_char(name[i])!=(uint8_t)name[i]))simple=false;
    for(unsigned attempt=0;attempt<1000000;attempt++) {
        for(unsigned i=0;i<11;i++)a[i]=' ';
        if(simple && attempt==0) {
            for(size_t i=0;i<base;i++)a[i]=dos_char(name[i]);
        } else {
            unsigned v=attempt?attempt:1,digits=1;for(unsigned x=v;x>=10;x/=10)digits++;
            unsigned chars=7-digits;if(chars>base)chars=(unsigned)base;
            for(unsigned i=0;i<chars;i++)a[i]=dos_char(name[i]);
            a[chars]='~';for(unsigned i=0;i<digits;i++){a[chars+digits-i]=(uint8_t)('0'+v%10);v/=10;}
        }
        for(size_t i=0;i<ext && i<3;i++)a[8+i]=dos_char(name[dot+1+i]);
        if(!alias_used(dir,a)){*lfn=!(simple && attempt==0);return true;}
    }
    return false;
}
static int insert_entry(uint32_t dir,const char *name,const uint8_t template[32],uint64_t *ino) {
    uint16_t units[255];size_t n=0;
    if(!fs_utf8_to_utf16(name,units,255,&n) || !n ||
       (n==1 && units[0]=='.') || (n==2 && units[0]=='.' && units[1]=='.'))return -K_EINVAL;
    for(size_t i=0;i<n;i++)if(units[i]<32 || units[i]=='"' || units[i]=='*' ||
       units[i]==':' || units[i]=='<' || units[i]=='>' || units[i]=='?' || units[i]=='\\' || units[i]=='|')return -K_EINVAL;
    if(units[n-1]==' ' || units[n-1]=='.')return -K_EINVAL;
    uint8_t alias[11];bool lfn;
    if(!make_alias(dir,units,n,alias,&lfn))return -K_ENOSPC;
    unsigned pieces=lfn?(unsigned)((n+12)/13):0,need=pieces+1,run=0;
    uint64_t start=0,index=0,limit=(uint64_t)vol.clusters*vol.spc*16;
    bool past_end=false;
    uint8_t e[32];
    for(;index<limit;index++) {
        int rc=slot_read(dir,index,e);
        if(rc<0) {
            uint64_t per=(uint64_t)vol.spc*16;
            uint32_t tail=cluster_at(dir,index/per-1),c;
            if(!tail)return -K_EIO;
            rc=allocate_cluster(&c);if(rc<0)return rc;
            if(fat_store_raw(tail,c)<0 || flush_disk()<0)return -K_EIO;
            for(unsigned j=0;j<32;j++)e[j]=0;
        }
        if(!e[0])past_end=true;
        if(past_end || e[0]==0xe5) {
            if(!run)start=index;
            if(++run==need)break;
        } else run=0;
    }
    if(run!=need)return -K_ENOSPC;
    if(past_end) {
        uint64_t next_lba;unsigned next_off;
        if(slot_at(dir,start+need,&next_lba,&next_off)) {
            for(unsigned i=0;i<32;i++)e[i]=0;
            if(slot_write(dir,start+need,e)<0 || flush_disk()<0)return -K_EIO;
        }
    }
    uint8_t checksum=alias_checksum(alias);
    static const unsigned offsets[13]={1,3,5,7,9,14,16,18,20,22,24,28,30};
    for(unsigned j=0;j<pieces;j++) {
        for(unsigned k=0;k<32;k++)e[k]=0;
        unsigned seq=pieces-j;e[0]=(uint8_t)(seq|(j==0?0x40:0));e[11]=15;e[13]=checksum;
        for(unsigned k=0;k<13;k++) {
            size_t at=(seq-1)*13+k;
            put16(e+offsets[k],at<n?units[at]:at==n?0:0xffff);
        }
        if(slot_write(dir,start+j,e)<0)return -K_EIO;
    }
    /* Publish the short entry only after its long-name records. */
    if(pieces && flush_disk()<0)return -K_EIO;
    for(unsigned i=0;i<32;i++)e[i]=template[i];
    for(unsigned i=0;i<11;i++)e[i]=alias[i];
    uint64_t lba;unsigned off;
    if(!slot_at(dir,start+pieces,&lba,&off) || slot_write(dir,start+pieces,e)<0 ||
       flush_disk()<0)return -K_EIO;
    if(ino)*ino=(lba<<5)|(off/32);
    return 0;
}
static int create_entry(const char *path,bool directory) {
    if(begin_write()<0)return -K_EROFS;
    uint32_t dir;const char *name;int rc=parent_name(path,&dir,&name);if(rc<0)return rc;
    struct fat_entry exists;if(dir_entry(dir,0,name,&exists)==1)return -K_EEXIST;
    uint8_t entry[32]={0};entry[11]=directory?0x10:0x20;
    uint32_t c=0;
    if(directory) {
        rc=allocate_cluster(&c);if(rc<0)return rc;
        put16(entry+20,c>>16);put16(entry+26,c);
        uint8_t dot[32]={0};dot[0]='.';for(unsigned i=1;i<11;i++)dot[i]=' ';
        dot[11]=0x10;put16(dot+20,c>>16);put16(dot+26,c);
        if(slot_write(c,0,dot)<0)return -K_EIO;
        dot[1]='.';uint32_t parent=dir==vol.root?0:dir;
        put16(dot+20,parent>>16);put16(dot+26,parent);
        if(slot_write(c,1,dot)<0 || flush_disk()<0)return -K_EIO;
    }
    rc=insert_entry(dir,name,entry,NULL);
    if(rc<0 && c && !vol.failed)(void)free_chain(c);
    return rc;
}
static int remove_record(uint32_t dir,uint64_t ino) {
    uint64_t target_lba=ino>>5;unsigned target_off=(unsigned)(ino&31)*32;
    uint8_t e[32];uint64_t index=0;
    for(;index<(uint64_t)vol.clusters*vol.spc*16;index++) {
        uint64_t lba;unsigned off;if(!slot_at(dir,index,&lba,&off))return -K_EIO;
        if(lba==target_lba && off==target_off)break;
    }
    if(slot_read(dir,index,e)<0)return -K_EIO;
    uint8_t sum=alias_checksum(e);e[0]=0xe5;
    if(slot_write(dir,index,e)<0 || flush_disk()<0)return -K_EIO;
    unsigned seq=1;
    while(index && seq<=20) {
        if(slot_read(dir,--index,e)<0)return -K_EIO;
        if(e[11]!=15 || (e[0]&31U)!=seq || e[13]!=sum)break;
        bool last=(e[0]&0x40)!=0;e[0]=0xe5;
        if(slot_write(dir,index,e)<0)return -K_EIO;
        if(last)break;
        seq++;
    }
    return flush_disk();
}
static int remove_path(const char *path,bool directory) {
    if(begin_write()<0)return -K_EROFS;
    uint32_t parent;const char *name;int rc=parent_name(path,&parent,&name);if(rc<0)return rc;
    struct fat_entry e;if(dir_entry(parent,0,name,&e)!=1)return -K_ENOENT;
    if(!!e.is_dir!=directory)return directory?-K_ENOTDIR:-K_EISDIR;
    for(unsigned i=0;i<HANDLES;i++)if(handles[i].used && handles[i].ino==e.ino)return -K_EBUSY;
    if(directory) {
        struct fat_entry child;rc=dir_entry(e.cluster,0,NULL,&child);
        if(rc!=0)return rc<0?-K_EIO:-K_ENOTEMPTY;
    }
    if(remove_record(parent,e.ino)<0)return -K_EIO;
    return valid(e.cluster)?free_chain(e.cluster):0;
}
int fat32_vfs_mkdir(const char *p,unsigned mode){(void)mode;return create_entry(p,true);}
int fat32_vfs_unlink(const char *p){return remove_path(p,false);}
int fat32_vfs_rmdir(const char *p){return remove_path(p,true);}
int fat32_vfs_rename(const char *old,const char *newpath) {
    if(begin_write()<0)return -K_EROFS;
    uint32_t a,b;const char *an,*bn;
    if(parent_name(old,&a,&an)<0 || parent_name(newpath,&b,&bn)<0)return -K_EINVAL;
    struct fat_entry e,d;if(dir_entry(a,0,an,&e)!=1)return -K_ENOENT;
    if(dir_entry(b,0,bn,&d)==1)return d.ino==e.ino?0:-K_EEXIST;
    /* Directory moves need ancestry and dot-dot updates. */
    if(e.is_dir && a!=b)return -K_ENOTSUP;
    uint8_t buf[SECTOR],entry[32];uint64_t lba=e.ino>>5;unsigned off=(e.ino&31)*32;
    if(!read_sector(lba,buf))return io_fail();
    for(unsigned i=0;i<32;i++)entry[i]=buf[off+i];
    uint64_t ino;int rc=insert_entry(b,bn,entry,&ino);if(rc<0)return rc;
    if(remove_record(a,e.ino)<0)return -K_EIO;
    for(unsigned i=0;i<HANDLES;i++)if(handles[i].used && handles[i].ino==e.ino)handles[i].ino=ino;
    return 0;
}
