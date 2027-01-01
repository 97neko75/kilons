#include <kilons/block.h>
/* All bounds are enforced at the common layer. Never send writes to a
 * read-only disk. No implicit hardware probing in normal boot. */
#define DEVICES 64
#define RAM_SECTORS 512
static struct block_device devices[DEVICES];
static unsigned count;
static unsigned native_sizes[DEVICES];
#define NATIVE_DEVICES 16
struct native_adapter {
    struct block_native_device dev;
    unsigned busy;
    _Alignas(16) uint8_t scratch[BLOCK_MAX_NATIVE_SIZE];
};
static struct native_adapter native_devices[NATIVE_DEVICES];
static unsigned native_count;
static struct block_identity identities[DEVICES];
static int test_disk=-1;
static block_flush_fn flush_ops[DEVICES];
static void *flush_contexts[DEVICES];
static bool ram_flush(void *ctx){(void)ctx;return true;}
struct partition {int disk,id;unsigned number;uint64_t first,sectors;};
static struct partition parts[48];
static unsigned part_count;
static uint32_t rd32(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static bool partition_write(void *ctx,uint64_t lba,const uint8_t in[BLOCK_SECTOR_SIZE]) {
    struct partition *p=(struct partition *)ctx;
    return lba<p->sectors && block_write(p->disk,p->first+lba,in);
}
static bool partition_flush(void *ctx){struct partition *p=ctx;return block_flush(p->disk);}
static bool partition_read(void *ctx,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]) {
    struct partition *p=(struct partition *)ctx;
    return lba<p->sectors && block_read(p->disk,p->first+lba,out);
}

static uint8_t ram_sectors[RAM_SECTORS][BLOCK_SECTOR_SIZE];
static bool ram_read(void *ctx,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]) {
    (void)ctx;
    for(unsigned i=0;i<BLOCK_SECTOR_SIZE;i++)out[i]=ram_sectors[lba][i];
    return true;
}
static bool ram_write(void *ctx,uint64_t lba,const uint8_t in[BLOCK_SECTOR_SIZE]) {
    (void)ctx;
    for(unsigned i=0;i<BLOCK_SECTOR_SIZE;i++)ram_sectors[lba][i]=in[i];
    return true;
}
void block_init(void) {
    count=0;part_count=0;native_count=0;test_disk=-1;
    for(unsigned i=0;i<DEVICES;i++)identities[i]=(struct block_identity){0};
    for(unsigned i=0;i<DEVICES;i++){flush_ops[i]=0;flush_contexts[i]=0;}
}

/* Only diagnostic callers allocate this backing store. A generic device
 * registered first must never acquire RAM-disk privileges by its number. */
int block_register_test_ramdisk(void) {
    if(test_disk>=0)return test_disk;
    struct block_device ram={RAM_SECTORS,ram_read,ram_write,0};
    test_disk=block_register(&ram);
    if(test_disk>=0)(void)block_set_flush(test_disk,ram_flush,0);
    return test_disk;
}
bool block_is_test_ramdisk(int id) {
    return id>=0 && id==test_disk;
}
int block_register(const struct block_device *dev) {
    if(!dev || !dev->sectors || !dev->read || count==DEVICES)return -1;
    devices[count]=*dev;native_sizes[count]=BLOCK_SECTOR_SIZE;flush_ops[count]=0;flush_contexts[count]=0;
    identities[count]=(struct block_identity){.sectors=dev->sectors,.parent=UINT32_MAX};
    return (int)count++;
}
static bool native_read(void *ctx,uint64_t lba,uint8_t *out) {
    struct native_adapter *a=ctx;
    unsigned ratio=a->dev.sector_size/BLOCK_SECTOR_SIZE;
    if(__atomic_exchange_n(&a->busy,1,__ATOMIC_ACQUIRE))return false;
    bool ok=lba/ratio<a->dev.sectors && a->dev.read(a->dev.ctx,lba/ratio,a->scratch);
    if(ok)for(unsigned i=0;i<BLOCK_SECTOR_SIZE;i++)out[i]=a->scratch[(lba%ratio)*BLOCK_SECTOR_SIZE+i];
    __atomic_store_n(&a->busy,0,__ATOMIC_RELEASE);
    return ok;
}
static bool native_write(void *ctx,uint64_t lba,const uint8_t *in) {
    struct native_adapter *a=ctx;
    unsigned ratio=a->dev.sector_size/BLOCK_SECTOR_SIZE;
    if(!a->dev.write || __atomic_exchange_n(&a->busy,1,__ATOMIC_ACQUIRE))return false;
    bool ok=false;
    if(ratio==1)ok=lba<a->dev.sectors && a->dev.write(a->dev.ctx,lba,in);
    else ok=lba/ratio<a->dev.sectors && a->dev.read(a->dev.ctx,lba/ratio,a->scratch);
    if(ok && ratio!=1) {
        for(unsigned i=0;i<BLOCK_SECTOR_SIZE;i++)a->scratch[(lba%ratio)*BLOCK_SECTOR_SIZE+i]=in[i];
        ok=a->dev.write(a->dev.ctx,lba/ratio,a->scratch);
    }
    __atomic_store_n(&a->busy,0,__ATOMIC_RELEASE);
    return ok;
}
int block_register_native(const struct block_native_device *dev) {
    if(!dev || !dev->read || !dev->sectors || native_count>=NATIVE_DEVICES ||
       (dev->sector_size!=512 && dev->sector_size!=4096))return -1;
    unsigned ratio=dev->sector_size/BLOCK_SECTOR_SIZE;
    if(dev->sectors>UINT64_MAX/ratio)return -1;
    struct native_adapter *a=&native_devices[native_count];
    a->dev=*dev;a->busy=0;
    struct block_device b={dev->sectors*ratio,native_read,dev->write?native_write:0,a};
    int id=block_register(&b);
    if(id>=0){native_sizes[id]=dev->sector_size;native_count++;}
    return id;
}
unsigned block_native_sector_size(int id) {
    return id>=0 && (unsigned)id<count?native_sizes[id]:0;
}
bool block_read(int id,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]) {
    if(id<0 || (unsigned)id>=count || (identities[id].flags&BLOCK_ID_OFFLINE) ||
       lba>=devices[id].sectors || !out)return false;
    return devices[id].read(devices[id].ctx,lba,out);
}
bool block_write(int id,uint64_t lba,const uint8_t in[BLOCK_SECTOR_SIZE]) {
    if(id<0 || (unsigned)id>=count || (identities[id].flags&BLOCK_ID_OFFLINE) ||
       lba>=devices[id].sectors || !in || !devices[id].write)return false;
    return devices[id].write(devices[id].ctx,lba,in);
}
bool block_set_flush(int id,block_flush_fn flush,void *ctx){
    if(id<0||(unsigned)id>=count||!flush)return false;
    flush_ops[id]=flush;flush_contexts[id]=ctx;return true;
}
bool block_flush(int id){
    if(id<0||(unsigned)id>=count||(identities[id].flags&BLOCK_ID_OFFLINE)||!flush_ops[id])return false;
    return flush_ops[id](flush_contexts[id]);
}
bool block_set_offline(int id) {
    if(id<0 || (unsigned)id>=count || identities[id].parent!=UINT32_MAX)return false;
    identities[id].flags|=BLOCK_ID_OFFLINE;
    for(unsigned i=0;i<count;i++)
        if(identities[i].parent==(uint32_t)id)identities[i].flags|=BLOCK_ID_OFFLINE;
    return true;
}
unsigned block_sector_size(int id){return id>=0&&(unsigned)id<count?BLOCK_SECTOR_SIZE:0;}
unsigned block_count(void){return count;}
bool block_info(int id,uint64_t *sectors,bool *writable) {
    if(id<0 || (unsigned)id>=count || (identities[id].flags&BLOCK_ID_OFFLINE) ||
       !sectors || !writable)return false;
    *sectors=devices[id].sectors;*writable=devices[id].write!=0;return true;
}
bool block_selftest(void) {
    int id=test_disk;
    if(id<0)return false;
    uint8_t original[BLOCK_SECTOR_SIZE],test[BLOCK_SECTOR_SIZE],readback[BLOCK_SECTOR_SIZE];
    uint64_t sectors=0;bool writable=false;
    if(!block_info(id,&sectors,&writable) || sectors!=RAM_SECTORS || !writable ||
       !block_read(id,0,original))return false;
    for(unsigned i=0;i<BLOCK_SECTOR_SIZE;i++)test[i]=(uint8_t)(i^0xa5);
    bool ok=block_write(id,0,test) && block_read(id,0,readback);
    for(unsigned i=0;i<BLOCK_SECTOR_SIZE;i++)if(readback[i]!=test[i])ok=false;
    if(block_read(id,sectors,readback) || block_write(id,sectors,test))ok=false;
    if(!block_write(id,0,original))ok=false;
    return ok;
}

static int add_partition(int disk,uint64_t start,uint64_t size,unsigned number);
static void copy_bytes(uint8_t *dst,const uint8_t *src,unsigned n);
int block_register_mbr_partition(int disk,unsigned primary_index) {
    if(primary_index>=4 || part_count>=48)return -1;
    uint64_t capacity=0;bool writable=false;uint8_t sector[BLOCK_SECTOR_SIZE];
    if(!block_info(disk,&capacity,&writable) || !block_read(disk,0,sector))return -1;
    if(sector[510]!=0x55 || sector[511]!=0xaa)return -1;
    /* Never expose a hybrid MBR entry alongside the GPT mapping. */
    for(unsigned i=0;i<4;i++)if(sector[446+16*i+4]==0xee)return -1;
    unsigned ratio=block_native_sector_size(disk)/BLOCK_SECTOR_SIZE;
    if(capacity>2*ratio) {
        uint8_t probe[BLOCK_SECTOR_SIZE];
        const uint8_t sig[8]={'E','F','I',' ','P','A','R','T'};
        if(block_read(disk,ratio,probe)) {
            unsigned i=0;while(i<8 && probe[i]==sig[i])i++;
            if(i==8)return -1;
        }
        if(block_read(disk,capacity-ratio,probe)) {
            unsigned i=0;while(i<8 && probe[i]==sig[i])i++;
            if(i==8)return -1;
        }
    }
    const uint8_t *e=sector+446+16*primary_index;
    if(e[0]!=0 && e[0]!=0x80)return -1;
    /* 0xEE is a protective GPT MBR, not a mountable primary partition. */
    if(e[4]==0 || e[4]==0xee || e[4]==0x05 || e[4]==0x0f)return -1;
    uint64_t start=rd32(e+8),size=rd32(e+12);
    if(!start || !size || start>UINT64_MAX/ratio || size>UINT64_MAX/ratio)return -1;
    start*=ratio;size*=ratio;
    if(start>=capacity || size>capacity-start)return -1;
    int id=add_partition(disk,start,size,primary_index+1);
    if(id>=0) {
        identities[disk].table=BLOCK_TABLE_MBR;
        copy_bytes(identities[disk].disk_uuid,sector+440,4);
        identities[id].table=BLOCK_TABLE_MBR;
        copy_bytes(identities[id].disk_uuid,identities[disk].disk_uuid,16);
    }
    return id;
}

static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p)|((uint64_t)rd32(p+4)<<32);
}
static uint32_t crc_update(uint32_t crc,const uint8_t *p,unsigned n) {
    for(unsigned i=0;i<n;i++) {
        crc^=p[i];
        for(unsigned b=0;b<8;b++)crc=(crc>>1)^(0xedb88320U & (0U-(crc&1U)));
    }
    return crc;
}
static void copy_bytes(uint8_t *dst,const uint8_t *src,unsigned n) {
    for(unsigned i=0;i<n;i++)dst[i]=src[i];
}
bool block_identity(int id,struct block_identity *out) {
    if(id<0 || (unsigned)id>=count || !out)return false;
    *out=identities[id];
    if(devices[id].write)out->flags|=BLOCK_ID_WRITABLE;
    if(flush_ops[id])out->flags|=BLOCK_ID_FLUSH;
    return true;
}
static int add_partition(int disk,uint64_t start,uint64_t size,unsigned number) {
    int existing=block_partition_id(disk,number);
    if(existing>=0)return existing;
    if(part_count>=48 || !size)return -1;
    uint64_t capacity;bool writable;
    if(!block_info(disk,&capacity,&writable) || start>=capacity || size>capacity-start)return -1;
    for(unsigned i=0;i<part_count;i++) {
        struct partition *p=&parts[i];
        if(p->disk==disk && start<p->first+p->sectors && p->first<start+size)return -1;
    }
    struct partition *p=&parts[part_count];
    *p=(struct partition){.disk=disk,.id=-1,.number=number,.first=start,.sectors=size};
    /* A degraded GPT can be inspected but must be repaired before writes. */
    struct block_device dev={size,partition_read,writable?partition_write:0,p};
    int id=block_register(&dev);
    if(id>=0){
        p->id=id;native_sizes[id]=native_sizes[disk];
        if(flush_ops[disk])(void)block_set_flush(id,partition_flush,p);
        part_count++;
        identities[id].parent=(unsigned)disk;identities[id].number=number;
        identities[id].first=start;
    }
    return id;
}
int block_partition_id(int disk,unsigned number) {
    for(unsigned i=0;i<part_count;i++)
        if(parts[i].disk==disk && parts[i].number==number)return parts[i].id;
    return -1;
}
/* Validate the entire table before exposing any partition. The primary and
 * alternate tables may have different locations, so compare their contents. */
struct gpt_entry { uint64_t first,last; unsigned number; uint8_t type[16],uuid[16]; char name[37]; };
struct gpt_table { uint8_t uuid[16]; uint64_t first,last,table_lba; uint32_t entries,stride,crc; unsigned used; struct gpt_entry part[48]; };
static struct gpt_table primary,backup;
static int bytes_equal(const uint8_t *a,const uint8_t *b,unsigned n) {
    for(unsigned i=0;i<n;i++)if(a[i]!=b[i])return 0;
    return 1;
}
static int nonzero(const uint8_t *p,unsigned n) {
    for(unsigned i=0;i<n;i++)if(p[i])return 1;
    return 0;
}
/* GPT addresses and CRC-covered headers use the device's native LBAs. */
static bool read_native_lba(int disk,uint64_t lba,uint8_t *buf,unsigned ratio) {
    if(lba>UINT64_MAX/ratio)return false;
    for(unsigned i=0;i<ratio;i++)if(!block_read(disk,lba*ratio+i,buf+i*512U))return false;
    return true;
}
static int read_gpt(int disk,uint64_t capacity,uint64_t at,struct gpt_table *out) {
    uint8_t s[BLOCK_MAX_NATIVE_SIZE];const uint8_t signature[8]={'E','F','I',' ','P','A','R','T'};
    unsigned native=block_native_sector_size(disk),ratio=native/512U;
    if(!ratio || ratio>8)return 0;
    capacity/=ratio;
    *out=(struct gpt_table){0};
    if(!read_native_lba(disk,at,s,ratio) || !bytes_equal(s,signature,8))return 0;
    uint32_t hs=rd32(s+12),hc=rd32(s+16);
    uint64_t alternate=at==1?capacity-1:1;
    if(rd32(s+8)!=0x10000U || hs<92 || hs>native || rd32(s+20)!=0 ||
       rd64(s+24)!=at || rd64(s+32)!=alternate || !nonzero(s+56,16))return 0;
    for(unsigned i=16;i<20;i++)s[i]=0;
    if((crc_update(0xffffffffU,s,hs)^0xffffffffU)!=hc)return 0;
    uint64_t first=rd64(s+40),last=rd64(s+48),table=rd64(s+72);
    uint32_t entries=rd32(s+80),stride=rd32(s+84),crc=rd32(s+88);
    if(first<2 || first>last || last>=capacity-1 || !entries || entries>128 ||
       (stride!=128 && stride!=256 && stride!=512))return 0;
    uint32_t bytes=entries*stride,sectors=(bytes+native-1)/native;
    if(table<2 || table>=capacity || sectors>capacity-table ||
       (at==1 ? (table>=first || sectors>first-table) :
                (table<=last || table>=at || sectors>at-table)))return 0;
    copy_bytes(out->uuid,s+56,16);
    out->first=first;out->last=last;out->table_lba=table;
    out->entries=entries;out->stride=stride;out->crc=crc;
    uint32_t sum=0xffffffffU;
    for(uint32_t offset=0;offset<bytes;offset+=512) {
        if(!block_read(disk,table*ratio+offset/512,s))return 0;
        unsigned n=bytes-offset;if(n>512)n=512;
        sum=crc_update(sum,s,n);
        for(unsigned off=0;off+stride<=n;off+=stride) {
            const uint8_t *e=s+off;
            if(!nonzero(e,16))continue;
            uint64_t a=rd64(e+32),b=rd64(e+40);
            if(a<first || b>last || a>b || !nonzero(e+16,16) || out->used>=48)return 0;
            for(unsigned j=0;j<out->used;j++) {
                struct gpt_entry *p=&out->part[j];
                if((a<=p->last && p->first<=b) || bytes_equal(e+16,p->uuid,16))return 0;
            }
            struct gpt_entry *p=&out->part[out->used++];
            p->first=a;p->last=b;p->number=(offset+off)/stride+1;
            copy_bytes(p->type,e,16);copy_bytes(p->uuid,e+16,16);
            for(unsigned j=0;j<36;j++) {
                unsigned ch=e[56+2*j]|((unsigned)e[57+2*j]<<8);
                if(!ch)break;
                p->name[j]=(char)(ch>=32 && ch<=126?ch:'?');
            }
        }
    }
    return (sum^0xffffffffU)==crc;
}
/* CRCs detect ordinary damage, but matching CRCs alone do not establish
 * that two independently valid partition arrays have identical contents. */
static int same_gpt_entries(int disk,const struct gpt_table *a,const struct gpt_table *b) {
    uint8_t left[512],right[512];
    uint32_t bytes=a->entries*a->stride;
    for(uint32_t offset=0;offset<bytes;offset+=512) {
        if(!block_read(disk,a->table_lba*(native_sizes[disk]/512U)+offset/512,left) ||
           !block_read(disk,b->table_lba*(native_sizes[disk]/512U)+offset/512,right))return 0;
        unsigned n=bytes-offset;if(n>512)n=512;
        if(!bytes_equal(left,right,n))return 0;
    }
    return 1;
}
unsigned block_scan_partitions(int disk) {
    uint64_t capacity;bool writable;uint8_t sector[512];
    if(!block_info(disk,&capacity,&writable) || capacity<3)return 0;
    /* A second scan returns the already registered partitions. */
    unsigned existing=0;
    for(unsigned i=0;i<part_count;i++)if(parts[i].disk==disk)existing++;
    if(existing)return existing;
    identities[disk].table=BLOCK_TABLE_NONE;
    identities[disk].flags &= BLOCK_ID_INSTALLABLE | BLOCK_ID_INSTALL_SOURCE;
    for(unsigned i=0;i<16;i++)identities[disk].disk_uuid[i]=0;
    int mbr_valid=block_read(disk,0,sector) && sector[510]==0x55 && sector[511]==0xaa;
    unsigned ratio=block_native_sector_size(disk)/512U;
    if(!ratio || capacity<3*ratio)return 0;
    int protective=0,hybrid=0;
    if(mbr_valid)for(unsigned i=0;i<4;i++) {
        unsigned type=sector[446+i*16+4];
        if(type==0xee)protective=1;
        else if(type)hybrid=1;
    }
    int had_protective=protective;
    /* A lost protective MBR must not hide a recoverable GPT. Check both
     * signatures before interpreting any ordinary MBR entries. */
    if(!protective) {
        uint8_t probe[512];
        const uint8_t sig[8]={'E','F','I',' ','P','A','R','T'};
        if((block_read(disk,ratio,probe) && bytes_equal(probe,sig,8)) ||
           (block_read(disk,capacity-ratio,probe) && bytes_equal(probe,sig,8)))protective=1;
    }
    if(!protective) {
        if(!mbr_valid)return 0;
        identities[disk].table=BLOCK_TABLE_MBR;
        copy_bytes(identities[disk].disk_uuid,sector+440,4);
        unsigned n=0;
        for(unsigned i=0;i<4;i++) {
            int id=block_register_mbr_partition(disk,i);
            if(id>=0){identities[id].table=BLOCK_TABLE_MBR;
                copy_bytes(identities[id].disk_uuid,identities[disk].disk_uuid,16);n++;}
        }
        return n;
    }
    identities[disk].table=BLOCK_TABLE_GPT;
    int a=read_gpt(disk,capacity,1,&primary);
    int b=read_gpt(disk,capacity,capacity/ratio-1,&backup);
    if(!a && !b)return 0;
    if(a && b && (primary.first!=backup.first || primary.last!=backup.last ||
       primary.entries!=backup.entries || primary.stride!=backup.stride ||
       primary.crc!=backup.crc || !bytes_equal(primary.uuid,backup.uuid,16) ||
       !same_gpt_entries(disk,&primary,&backup))) {
        identities[disk].flags|=BLOCK_ID_CONFLICT|BLOCK_ID_DEGRADED;return 0;
    }
    struct gpt_table *t=a?&primary:&backup;
    copy_bytes(identities[disk].disk_uuid,t->uuid,16);
    if(!a)identities[disk].flags|=BLOCK_ID_BACKUP;
    if(!a || !b || !had_protective || !mbr_valid || hybrid)identities[disk].flags|=BLOCK_ID_DEGRADED;
    unsigned n=0;
    for(unsigned i=0;i<t->used;i++) {
        struct gpt_entry *p=&t->part[i];
        int id=add_partition(disk,p->first*ratio,(p->last-p->first+1)*ratio,p->number);
        if(id<0)continue;
        struct block_identity *v=&identities[id];
        v->table=BLOCK_TABLE_GPT;v->flags=identities[disk].flags & ~(BLOCK_ID_INSTALLABLE | BLOCK_ID_INSTALL_SOURCE);
        if(v->flags & BLOCK_ID_DEGRADED)devices[id].write=0;
        copy_bytes(v->disk_uuid,t->uuid,16);copy_bytes(v->type_uuid,p->type,16);
        copy_bytes(v->partition_uuid,p->uuid,16);
        for(unsigned j=0;j<37;j++)v->name[j]=p->name[j];
        n++;
    }
    return n;
}

bool block_mark_installable(int id) {
    if(id<0 || (unsigned)id>=count || identities[id].parent!=UINT32_MAX ||
       (identities[id].flags&BLOCK_ID_OFFLINE) ||
       !devices[id].write || !flush_ops[id] || native_sizes[id]!=512 || block_is_test_ramdisk(id))return false;
    identities[id].flags|=BLOCK_ID_INSTALLABLE;
    return true;
}
bool block_mark_install_source(int id) {
    if(id<0 || (unsigned)id>=count || devices[id].write ||
       (identities[id].flags&BLOCK_ID_OFFLINE) ||
       identities[id].parent!=UINT32_MAX)return false;
    identities[id].flags|=BLOCK_ID_INSTALL_SOURCE;
    return true;
}
int block_find_partition_uuid(const uint8_t uuid[16]) {
    if(!uuid || !nonzero(uuid,16))return -1;
    int found=-1;
    for(unsigned i=0;i<count;i++) {
        struct block_identity *v=&identities[i];
        if((v->flags&BLOCK_ID_OFFLINE) || v->table!=BLOCK_TABLE_GPT ||
           !v->number || !bytes_equal(v->partition_uuid,uuid,16))continue;
        if(found>=0)return -2;
        found=(int)i;
    }
    if(found>=0 && (identities[found].flags&(BLOCK_ID_DEGRADED|BLOCK_ID_CONFLICT)))return -3;
    return found;
}
