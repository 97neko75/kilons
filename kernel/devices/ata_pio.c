#include <kilons/ata_pio.h>
#include <kilons/block.h>
#include <kilons/io.h>
#define ATA 0x1f0U
#define CTRL 0x3f6U
/* PIO commands can remain busy while the virtual or physical disk completes
 * host I/O. The old 200000 port-read limit expired under QEMU write load.
 * Syscalls can run with interrupts masked, so do not rely on PIT ticks here. */
#define WAIT_LIMIT 20000000U
static uint32_t identified_sectors;
static int flush_supported;
static void settle(void){for(unsigned i=0;i<4;i++)(void)inb(CTRL);}
static int not_busy(void) {
    for(unsigned i=0;i<WAIT_LIMIT;i++){
        uint8_t s=inb(CTRL);
        if(!s || s==0xff)return 0;
        if(!(s&0x80U))return 1;
    }
    return 0;
}
/* Check the completion status after each command and data transfer. */
static int completed(void) {
    for(unsigned i=0;i<WAIT_LIMIT;i++){
        uint8_t s=inb(CTRL);
        if(!s || s==0xff)return 0;
        if(s&0x80U)continue;
        if(s&0x21U)return 0;
        if(!(s&0x08U))return 1;
    }
    return 0;
}
static int data_ready(void){
    for(unsigned i=0;i<WAIT_LIMIT;i++){
        uint8_t s=inb(CTRL);
        if(!s || s==0xff)return 0;
        if(s&0x80U)continue;
        if(s&0x21U)return 0;
        if(s&0x08U)return 1;
    }
    return 0;
}
static int identify(uint32_t *sectors){
    outb(ATA+6,0xa0);settle();
    if(!not_busy())return 0;
    outb(ATA+2,0);outb(ATA+3,0);outb(ATA+4,0);outb(ATA+5,0);
    outb(ATA+7,0xec);
    uint8_t status=inb(ATA+7);
    if(status==0 || status==0xff)return 0;
    if(inb(ATA+4)!=0 || inb(ATA+5)!=0)return 0;
    if(!data_ready())return 0;
    uint16_t words[256];
    for(unsigned i=0;i<256;i++)words[i]=inw(ATA);
    settle();
    if(!(words[49]&(1U<<9)))return 0;
    uint32_t n=(uint32_t)words[60]|((uint32_t)words[61]<<16);
    if(!n || n>0x10000000U)return 0;
    /* Word 83 is valid only when bits 15:14 are 01. */
    flush_supported=(words[83]&0xc000U)==0x4000U && (words[83]&(1U<<12));
    *sectors=n;return 1;
}
static int select_sector(uint32_t lba) {
    if(lba>=0x10000000U || !identified_sectors || lba>=identified_sectors || !not_busy())return 0;
    outb(ATA+6,(uint8_t)(0xe0U|((lba>>24)&15U)));settle();
    if(!not_busy())return 0;
    outb(ATA+1,0);outb(ATA+2,1);
    outb(ATA+3,(uint8_t)lba);outb(ATA+4,(uint8_t)(lba>>8));outb(ATA+5,(uint8_t)(lba>>16));
    return 1;
}
bool ata_pio_read28(uint32_t lba,uint8_t dst[512]) {
    if(!dst || !select_sector(lba))return false;
    outb(ATA+7,0x20);
    if(!data_ready())return false;
    for(unsigned i=0;i<256;i++){uint16_t word=inw(ATA);dst[i*2]=(uint8_t)word;dst[i*2+1]=(uint8_t)(word>>8);}
    settle();return completed();
}
/* Only the explicitly writable registration exposes these operations. */
static bool ata_block_write(void *ctx,uint64_t lba,const uint8_t src[BLOCK_SECTOR_SIZE]) {
    (void)ctx;
    if(!src || !flush_supported || lba>=identified_sectors || !select_sector((uint32_t)lba))return false;
    outb(ATA+7,0x30);
    if(!data_ready())return false;
    for(unsigned i=0;i<256;i++)outw(ATA,(uint16_t)(src[2*i]|((uint16_t)src[2*i+1]<<8)));
    settle();return completed();
}
static bool ata_flush(void *ctx) {
    (void)ctx;
    if(!flush_supported || !not_busy())return false;
    outb(ATA+6,0xe0);settle();
    if(!not_busy())return false;
    outb(ATA+7,0xe7); /* FLUSH CACHE */
    settle();return completed();
}
static bool ata_block_read(void *ctx,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]) {
    (void)ctx;return lba<identified_sectors && ata_pio_read28((uint32_t)lba,out);
}
static int register_disk(bool writable) {
    uint32_t sectors=0;identified_sectors=0;flush_supported=0;
    if(!identify(&sectors) || (writable && !flush_supported))return -1;
    identified_sectors=sectors;
    struct block_device disk={sectors,ata_block_read,writable?ata_block_write:0,0};
    int id=block_register(&disk);
    if(id>=0 && writable && !block_set_flush(id,ata_flush,0))return -1;
    if(id<0)identified_sectors=0;
    return id;
}
int ata_pio_register_block(void) {return register_disk(false);}
int ata_pio_register_writable_block(void) {return register_disk(true);}
