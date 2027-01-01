#include <kilons/block.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define N 128
static unsigned char disk[N][4096];
static int fail_read,reads,writes;
static bool rd(void *ctx,uint64_t lba,void *p) {
    (void)ctx;reads++;if(fail_read || lba>=N)return false;
    memcpy(p,disk[lba],4096);return true;
}
static bool wr(void *ctx,uint64_t lba,const void *p) {
    (void)ctx;writes++;if(lba>=N)return false;
    memcpy(disk[lba],p,4096);return true;
}
static bool flush(void *ctx){(void)ctx;return true;}
static void p32(unsigned char *p,unsigned v){for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(8*i));}
static void p64(unsigned char *p,uint64_t v){p32(p,(unsigned)v);p32(p+4,(unsigned)(v>>32));}
static unsigned crc(const unsigned char *p,unsigned n) {
    unsigned c=~0U;
    while(n--){c^=*p++;for(unsigned i=0;i<8;i++)c=(c>>1)^(0xedb88320U & (0U-(c&1)));}
    return ~c;
}
static void header(unsigned lba,unsigned alt,unsigned table,unsigned table_crc) {
    unsigned char *p=disk[lba];memcpy(p,"EFI PART",8);p32(p+8,0x10000);p32(p+12,92);
    p64(p+24,lba);p64(p+32,alt);p64(p+40,3);p64(p+48,125);
    p[56]=0x42;p64(p+72,table);p32(p+80,16);p32(p+84,128);p32(p+88,table_crc);
    p32(p+16,crc(p,92));
}
int main(void) {
    struct block_native_device dev={N,4096,rd,wr,0};
    block_init();assert(block_register_native(&(struct block_native_device){N,2048,rd,wr,0})<0);
    int id=block_register_native(&dev);assert(id>=0);
    assert(block_native_sector_size(id)==4096);uint64_t n;bool writable;
    assert(block_info(id,&n,&writable) && n==N*8 && writable);
    assert(block_set_flush(id,flush,0) && block_flush(id) && !block_mark_installable(id));
    memset(disk[10],0x5a,4096);unsigned char buf[512];memset(buf,0xa5,sizeof buf);
    assert(block_write(id,10*8+3,buf));
    for(unsigned i=0;i<4096;i++)assert(disk[10][i]==(i>=1536 && i<2048?0xa5:0x5a));
    memset(buf,0,sizeof buf);assert(block_read(id,83,buf) && buf[0]==0xa5);
    int old=writes;fail_read=1;assert(!block_write(id,82,buf) && writes==old);fail_read=0;
    assert(!block_read(id,n,buf) && !block_write(id,n,buf));
    memset(disk,0,sizeof disk);
    disk[0][510]=0x55;disk[0][511]=0xaa;disk[0][450]=0xee;p32(disk[0]+454,1);p32(disk[0]+458,N-1);
    disk[2][0]=1;disk[2][16]=2;p64(disk[2]+32,8);p64(disk[2]+40,15);
    memcpy(disk[126],disk[2],4096);
    unsigned sum=crc(disk[2],16*128);
    header(1,127,2,sum);header(127,1,126,sum);
    assert(block_scan_partitions(id)==1);
    int part=block_partition_id(id,1);struct block_identity ident;
    assert(part>=0 && block_identity(part,&ident) && ident.first==64 && ident.sectors==64);
    assert(block_native_sector_size(part)==4096 && block_write(part,9,buf));
    assert(block_read(id,64+9,buf) && buf[0]==0xa5);
    block_init();id=block_register_native(&dev);disk[1][16]^=1;
    assert(block_scan_partitions(id)==1);part=block_partition_id(id,1);
    assert(block_identity(part,&ident) && (ident.flags&BLOCK_ID_BACKUP) &&
           (ident.flags&BLOCK_ID_DEGRADED) && !block_write(part,0,buf));
    block_init();id=block_register_native(&dev);
    disk[126][16]=3;p32(disk[127]+88,crc(disk[126],16*128));p32(disk[127]+16,0);
    p32(disk[127]+16,crc(disk[127],92));
    disk[1][16]^=1;
    assert(block_scan_partitions(id)==0);
    assert(block_identity(id,&ident) && (ident.flags&BLOCK_ID_CONFLICT));
    printf("4Kn RMW / GPT native LBAs / backup / conflict PASS (%d reads, %d writes)\n",reads,writes);
}
