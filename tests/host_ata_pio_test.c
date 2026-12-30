/* Emulate the primary master ATA task file. No host I/O ports are accessed. */
#include <kilons/ata_pio.h>
#include <kilons/block.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define ATA 0x1f0
#define CTRL 0x3f6
static uint8_t regs[8],status,command;
static uint16_t media[32][256];
static unsigned word,commands,flushes,writes;
static int fail_command,flush_capable=1;
static unsigned completion_busy,completion_polls;
static uint32_t sector(void) {
    return regs[3]|((uint32_t)regs[4]<<8)|((uint32_t)regs[5]<<16)|
           ((uint32_t)(regs[6]&15)<<24);
}
uint8_t inb(uint16_t port) {
    if(port==CTRL && completion_busy) {
        completion_busy--;completion_polls++;return 0xd0;
    }
    if(port==CTRL || port==ATA+7)return status;
    assert(port>=ATA && port<ATA+8);return regs[port-ATA];
}
void outb(uint16_t port,uint8_t value) {
    assert(port>=ATA && port<ATA+8);
    regs[port-ATA]=value;
    if(port!=ATA+7)return;
    command=value;commands++;word=0;
    if(fail_command==value){status=0x41;return;}
    if(value==0xec || value==0x20 || value==0x30)status=0x48;
    else if(value==0xe7){status=0x40;flushes++;}
    else assert(0);
}
uint16_t inw(uint16_t port) {
    assert(port==ATA && (command==0xec || command==0x20) && word<256);
    unsigned i=word++;uint16_t value=0;
    if(command==0xec) {
        if(i==49)value=1<<9;
        if(i==60)value=32;
        if(i==83)value=flush_capable?0x5000:0x4000;
    } else {assert(sector()<32);value=media[sector()][i];}
    if(word==256)status=0x40;
    return value;
}
void outw(uint16_t port,uint16_t value) {
    assert(port==ATA && command==0x30 && sector()<32 && word<256);
    media[sector()][word++]=value;
    if(word==256){status=0x40;writes++;completion_busy=250000;}
}
int main(void) {
    uint8_t src[512],dst[512];
    for(unsigned i=0;i<512;i++)src[i]=(uint8_t)(i^0xa5);
    status=0x40;block_init();
    int ro=ata_pio_register_block();assert(ro>=0);
    assert(!block_write(ro,1,src) && !block_flush(ro));
    assert(block_read(ro,1,dst));
    unsigned before=commands;
    assert(!block_read(ro,32,dst) && commands==before);
    flush_capable=0;assert(ata_pio_register_writable_block()<0);
    flush_capable=1;
    int rw=ata_pio_register_writable_block();assert(rw>=0);
    /* Real and virtual disks may stay busy for more than 200000
     * status reads after accepting the sector. */
    assert(block_write(rw,31,src) && writes==1 && completion_polls==250000);
    assert(block_flush(rw) && flushes==1);
    assert(block_read(rw,31,dst) && !memcmp(src,dst,512));
    before=commands;
    assert(!block_write(rw,32,src) && !block_write(rw,UINT64_MAX,src) && commands==before);
    fail_command=0x30;assert(!block_write(rw,1,src));
    fail_command=0xe7;assert(!block_flush(rw));
    fail_command=0x20;assert(!block_read(rw,1,dst));
    puts("ATA identify, read/write bounds, flush capability and error handling PASS");
    return 0;
}
