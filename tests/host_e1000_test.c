#include <kilons/net.h>
#include <kilons/memory.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

/* Hardware model for PCI config, memory-mapped registers and coherent DMA. */
#define PCI_TEST_FIRST_BDF (3U<<3)
#define PCI_TEST_ID 0x100e8086U
#define PCI_TEST_BAR 0xf0000000U
#include "nic_pci_model.h"
#define PAGES 160U
static _Alignas(4096) uint8_t pages[PAGES][4096];
static bool allocated[PAGES];
static unsigned alloc_calls,fail_call,freed;
static uint32_t regs[0x6000/4];
#define pci_cmd nic_commands[0]
static struct net_device device;
static unsigned initialized,started,received;
static uint8_t last_frame[NET_FRAME_MAX];
static size_t last_len;
uint64_t page_alloc(void) {
    alloc_calls++;if(fail_call && alloc_calls==fail_call)return 0;
    for(unsigned i=1;i<PAGES;i++)if(!allocated[i]) {
        allocated[i]=true;memset(pages[i],0xa5,sizeof pages[i]);return (uint64_t)i*4096;
    }
    return 0;
}
bool page_free(uint64_t p) {
    assert(!(p&4095) && p/4096<PAGES && allocated[p/4096]);
    allocated[p/4096]=false;freed++;return true;
}
void *memory_phys_ptr(uint64_t p) {
    assert(!(p&4095) && p/4096<PAGES && allocated[p/4096]);return pages[p/4096];
}
uint32_t e1000_test_mmio_read(unsigned reg) {
    assert(reg<sizeof regs && !(reg&3));return regs[reg/4];
}
void e1000_test_mmio_write(unsigned reg,uint32_t value) {
    assert(reg<sizeof regs && !(reg&3));regs[reg/4]=reg==0?value&~(1U<<26):value;
}
int net_register(const struct net_device *d,uint64_t ticks) {
    assert(ticks==123);device=*d;initialized++;started++;return 0;
}
void net_dhcp_start(void) { started++; }
void net_receive(const void *p,size_t n) {
    assert(n<=sizeof last_frame);memcpy(last_frame,p,n);last_len=n;received++;
}
struct desc { uint64_t addr;uint16_t len;uint8_t a,b,status,c;uint16_t special; } __attribute__((packed));
int main(void) {
    pci_scan();
    regs[0x5400/4]=0x12005452;regs[0x5404/4]=0x80005634;
    fail_call=5;
    assert(e1000_init(123)==-EIO && freed==4 && !initialized && !(pci_cmd&4));
    fail_call=0;
    assert(!e1000_init(123) && initialized==1 && started==1);
    assert(!memcmp(device.mac,(uint8_t[]){0x52,0x54,0,0x12,0x34,0x56},6));
    assert((pci_cmd&0x406)==0x406 && regs[0x2808/4]==32*16 && regs[0x3808/4]==16*16);
    assert(e1000_init(123)==-EBUSY);
    uint8_t frame[60];memset(frame,0x42,sizeof frame);
    struct desc *tx=memory_phys_ptr(regs[0x3800/4]);
    struct desc *rx=memory_phys_ptr(regs[0x2800/4]);
    for(unsigned i=0;i<15;i++)assert(!device.transmit(device.context,frame,sizeof frame));
    assert(regs[0x3818/4]==15 && device.transmit(device.context,frame,sizeof frame)==-EAGAIN);
    assert(tx[0].len==60 && tx[0].b==0x0b && !memcmp(memory_phys_ptr(tx[0].addr),frame,60));
    tx[0].status=1;device.poll(device.context);
    assert(!device.transmit(device.context,frame,sizeof frame) && regs[0x3818/4]==0);
    memcpy(memory_phys_ptr(rx[0].addr),frame,60);rx[0].len=60;rx[0].status=3;
    device.poll(device.context);
    assert(received==1 && last_len==60 && !memcmp(last_frame,frame,60) && regs[0x2818/4]==0);
    /* A split frame and a descriptor with errors are both discarded. */
    rx[1].len=60;rx[1].status=1;rx[2].len=60;rx[2].status=3;
    rx[3].len=60;rx[3].c=1;rx[3].status=3; /* errors is byte 13 */
    device.poll(device.context);
    assert(received==1 && regs[0x2818/4]==3);
    for(unsigned i=4;i<32;i++) { rx[i].len=60;rx[i].status=3; }
    device.poll(device.context);
    assert(received==29 && regs[0x2818/4]==31);
    rx[0].len=60;rx[0].status=3;device.poll(device.context);
    assert(received==30 && regs[0x2818/4]==0);
    /* A failed second function must not prevent probing the third. */
    nic_present=3;nic_reject=2;pci_scan();
    assert(!e1000_init(123) && initialized==2 && !nic_commands[1] &&
           (nic_commands[2]&PCI_COMMAND_BUS_MASTER));
    puts("82540EM PCI/DMA ring and multi-device failure isolation PASS");return 0;
}
