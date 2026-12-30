#include <kilons/block.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define N 100
static unsigned char disk[N][512];
static unsigned char other[N][512];
static int read_failure;
static bool read_sector(void *ctx,uint64_t lba,uint8_t out[512]) {
    (void)ctx;if(lba>=N || (int)lba==read_failure)return false;
    memcpy(out,disk[lba],512);return true;
}
static bool write_sector(void *ctx,uint64_t lba,const uint8_t in[512]) {
    (void)ctx;if(lba>=N)return false;memcpy(disk[lba],in,512);return true;
}
static bool flush_disk(void *ctx) {(void)ctx;return true;}
static bool read_other(void *ctx,uint64_t lba,uint8_t out[512]) {
    (void)ctx;if(lba>=N)return false;memcpy(out,other[lba],512);return true;
}
static bool write_other(void *ctx,uint64_t lba,const uint8_t in[512]) {
    (void)ctx;if(lba>=N)return false;memcpy(other[lba],in,512);return true;
}
static void w32(unsigned char *p,uint32_t n){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(8*i));}
static void w64(unsigned char *p,uint64_t n){for(unsigned i=0;i<8;i++)p[i]=(unsigned char)(n>>(8*i));}
static uint32_t crc(const unsigned char *p,unsigned n) {
    uint32_t c=0xffffffffU;
    for(unsigned i=0;i<n;i++){c^=p[i];for(unsigned b=0;b<8;b++)c=(c>>1)^(0xedb88320U & (0U-(c&1U)));}
    return c^0xffffffffU;
}
/* Adjust the unused final four bytes to make a different table share the
 * original CRC. This verifies that the scanner compares actual entries. */
static void match_crc(unsigned char *data,unsigned n,uint32_t target) {
    uint32_t basis[32]={0},masks[32]={0};
    uint32_t base=crc(data,n);
    for(unsigned i=0;i<32;i++) {
        data[n-4+i/8]^=(unsigned char)(1U<<(i%8));
        uint32_t v=crc(data,n)^base,mask=1U<<i;
        data[n-4+i/8]^=(unsigned char)(1U<<(i%8));
        for(int bit=31;bit>=0;bit--)if(v&(1U<<bit)) {
            if(basis[bit]){v^=basis[bit];mask^=masks[bit];}
            else {basis[bit]=v;masks[bit]=mask;break;}
        }
    }
    uint32_t v=base^target,mask=0;
    for(int bit=31;bit>=0;bit--)if(v&(1U<<bit)) {
        assert(basis[bit]);v^=basis[bit];mask^=masks[bit];
    }
    assert(!v);
    for(unsigned i=0;i<32;i++)if(mask&(1U<<i))data[n-4+i/8]^=(unsigned char)(1U<<(i%8));
    assert(crc(data,n)==target);
}
static void header(int backup) {
    unsigned char *h=disk[backup?99:1];
    memset(h,0,512);memcpy(h,"EFI PART",8);w32(h+8,0x10000);w32(h+12,92);
    w64(h+24,backup?99:1);w64(h+32,backup?1:99);
    w64(h+40,4);w64(h+48,96);h[56]=42;
    w64(h+72,backup?98:2);w32(h+80,4);w32(h+84,128);
    w32(h+88,crc(disk[backup?98:2],512));w32(h+16,crc(h,92));
}
static void setup(void) {
    read_failure=-1;memset(disk,0,sizeof disk);
    disk[0][510]=0x55;disk[0][511]=0xaa;disk[0][450]=0xee;
    unsigned char *e=disk[2];
    e[0]=1;e[16]=11;w64(e+32,10);w64(e+40,19);e[56]='A';
    e[128]=2;e[144]=12;w64(e+160,30);w64(e+168,39);
    memcpy(disk[98],disk[2],512);header(0);header(1);
}
static int scan(int writable) {
    block_init();struct block_device dev={N,read_sector,writable?write_sector:0,0};
    int id=block_register(&dev);assert(id==0);
    if(writable)assert(block_set_flush(id,flush_disk,0));
    return block_scan_partitions(id);
}
int main(void) {
    setup();assert(scan(1)==2 && block_count()==3);
    assert(block_scan_partitions(0)==2 && block_count()==3);
    uint64_t size;bool rw;unsigned char sector[512]={0};struct block_identity id;
    assert(block_info(1,&size,&rw) && size==10 && rw);
    { unsigned char uuid[16]={11}; assert(block_find_partition_uuid(uuid)==1); }
    assert(block_identity(1,&id) && id.number==1 && id.parent==0 && id.first==10 &&
           id.disk_uuid[0]==42 && id.partition_uuid[0]==11 && id.name[0]=='A');
    assert(block_write(2,0,sector) && !block_write(2,10,sector) && block_flush(2));
    setup();disk[1][16]^=1;assert(scan(1)==2);
    assert(block_identity(1,&id) && (id.flags&BLOCK_ID_BACKUP) && (id.flags&BLOCK_ID_DEGRADED));
    { unsigned char uuid[16]={11}; assert(block_find_partition_uuid(uuid)==-3); }
    assert(block_info(1,&size,&rw) && !rw && !block_write(1,0,sector));
    setup();disk[2][0]^=1;assert(scan(0)==2);
    setup();disk[99][16]^=1;assert(scan(0)==2);
    setup();disk[0][510]=0;assert(scan(0)==2);
    setup();disk[1][16]^=1;disk[99][16]^=1;assert(scan(0)==0 && block_count()==1);
    setup();disk[98][56]++;header(1);assert(scan(1)==0);
    assert(block_identity(0,&id) && (id.flags&BLOCK_ID_CONFLICT));
    setup();disk[98][56]++;match_crc(disk[98],512,crc(disk[2],512));
    header(1);assert(scan(1)==0);
    assert(block_identity(0,&id) && (id.flags&BLOCK_ID_CONFLICT));
    setup();w64(disk[2]+160,15);w64(disk[2]+168,25);
    memcpy(disk[98],disk[2],512);header(0);header(1);assert(scan(0)==0);
    setup();read_failure=1;assert(scan(0)==2);
    setup();read_failure=0;assert(scan(1)==2);
    assert(block_identity(1,&id) && (id.flags&BLOCK_ID_DEGRADED));
    setup();disk[0][450]=0x83;assert(scan(1)==2);
    assert(block_identity(1,&id) && (id.flags&BLOCK_ID_DEGRADED));
    setup();disk[0][466]=0x83;w32(disk[0]+470,50);w32(disk[0]+474,5);
    assert(scan(1)==2 && block_register_mbr_partition(0,1)<0);
    assert(block_info(1,&size,&rw) && !rw);
    assert(block_identity(1,&id) && (id.flags&BLOCK_ID_DEGRADED));
    setup();block_init();
    struct block_device no_flush={N,read_sector,write_sector,0};
    assert(block_register(&no_flush)==0 && block_scan_partitions(0)==2);
    assert(block_identity(1,&id) && !(id.flags&BLOCK_ID_FLUSH) && !block_flush(1));
    memset(disk,0,sizeof disk);read_failure=-1;disk[0][510]=0x55;disk[0][511]=0xaa;
    disk[0][450]=0x83;w32(disk[0]+454,2);w32(disk[0]+458,5);
    assert(scan(0)==1 && block_partition_id(0,1)==1);
    /* Distinct physical disks may use the same partition numbers. */
    setup();
    disk[1][56]=77;disk[99][56]=77;
    w32(disk[1]+16,0);w32(disk[1]+16,crc(disk[1],92));
    w32(disk[99]+16,0);w32(disk[99]+16,crc(disk[99],92));
    memcpy(other,disk,sizeof other);setup();block_init();
    struct block_device first={N,read_sector,write_sector,0};
    struct block_device second={N,read_other,write_other,0};
    assert(block_register(&first)==0 && block_register(&second)==1);
    assert(block_set_flush(0,flush_disk,0) && block_set_flush(1,flush_disk,0));
    assert(block_scan_partitions(0)==2 && block_scan_partitions(1)==2);
    int a=block_partition_id(0,1),b=block_partition_id(1,1);
    assert(a>=0 && b>=0 && a!=b);
    assert(block_identity(a,&id) && id.parent==0 && id.disk_uuid[0]==42);
    assert(block_identity(b,&id) && id.parent==1 && id.disk_uuid[0]==77);
    unsigned char uuid[16]={11};
    assert(block_find_partition_uuid(uuid)==-2); /* duplicated across disks */
    uuid[0]=12;
    assert(block_find_partition_uuid(uuid)==-2);

    memset(sector,0x5a,sizeof sector);
    assert(block_write(b,0,sector) && other[10][0]==0x5a && disk[10][0]!=0x5a);
    assert(block_flush(a) && block_flush(b));
    puts("GPT primary/backup, conflict, bounds, multi-disk identity, read-only and MBR PASS");
}
