#include <kilons/net.h>
#include <kilons/memory.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define IO 0xc000U
#define PCI_TEST_FIRST_BDF (4U<<3)
#define PCI_TEST_ID 0x20001022U
#define PCI_TEST_BAR (IO|1U)
#include "nic_pci_model.h"
#define PAGES 160
static _Alignas(4096) unsigned char pages[PAGES][4096];
static bool allocated[PAGES];
static unsigned calls,fail_call,freed,received,started;
static uint32_t rap,csr[128],bcr[128];
#define command nic_commands[0]
static bool dword;
static struct net_device dev;
static unsigned char received_data[NET_FRAME_MAX];
static size_t received_size;
uint64_t page_alloc(void) {
    if(++calls==fail_call)return 0;
    for(unsigned i=1;i<PAGES;i++)if(!allocated[i]) {
        allocated[i]=true;memset(pages[i],0xa5,4096);return (uint64_t)i*4096;
    }
    return 0;
}
uint64_t page_alloc_below(uint64_t ceiling) {
    uint64_t p=page_alloc();
    if(p && p>=ceiling){(void)page_free(p);return 0;}
    return p;
}
bool page_free(uint64_t p) {
    assert(!(p&4095) && p/4096<PAGES && allocated[p/4096]);
    allocated[p/4096]=false;freed++;return true;
}
void *memory_phys_ptr(uint64_t p) {
    assert(!(p&4095) && p/4096<PAGES && allocated[p/4096]);return pages[p/4096];
}
uint16_t pcnet_test_in16(uint16_t port) {
    assert(port==IO+0x14);dword=false;csr[0]=4;return 0;
}
uint32_t pcnet_test_in32(uint16_t port) {
    if(port==IO)return 0x12005452U;
    if(port==IO+4)return 0x5634U;
    assert(dword && port==IO+0x10 && rap<128);return csr[rap];
}
void pcnet_test_out32(uint16_t port,uint32_t v) {
    if(port==IO+0x10 && !dword){dword=true;return;}
    assert(dword);
    if(port==IO+0x14){rap=v;return;}
    assert(rap<128);
    if(port==IO+0x1c){bcr[rap]=v;return;}
    assert(port==IO+0x10);
    if(rap==0) {
        if(v==4)csr[0]=4;
        else if(v==1)csr[0]=0x104;
        else if(v==0x102)csr[0]=0x32;
    } else csr[rap]=v;
}
int net_register(const struct net_device *d,uint64_t ticks) {assert(ticks==123);dev=*d;started++;return 0;}
void net_dhcp_start(void) {started++;}
void net_receive(const void *p,size_t n) {
    assert(n<=sizeof received_data);memcpy(received_data,p,n);received_size=n;received++;
}
struct desc {uint32_t addr,status,detail,reserved;} __attribute__((packed));
int main(void) {
    pci_scan();
    fail_call=5;
    assert(pcnet_init(123)==-EIO && freed==4 && !(command&4) && !started);
    fail_call=0;
    assert(pcnet_init(123)==0 && started==1 && pcnet_init(123)==-EBUSY);
    assert((command&0x405)==0x405 && bcr[20]==0x102);
    assert(!memcmp(dev.mac,(unsigned char[]){0x52,0x54,0,0x12,0x34,0x56},6));
    uint32_t init_phys=csr[1]|(csr[2]<<16);
    unsigned char *init=memory_phys_ptr(init_phys);
    uint16_t rings;memcpy(&rings,init+2,2);assert(rings==0x4050);
    uint32_t rx_phys,tx_phys;memcpy(&rx_phys,init+20,4);memcpy(&tx_phys,init+24,4);
    struct desc *rx=memory_phys_ptr(rx_phys),*tx=memory_phys_ptr(tx_phys);
    unsigned char frame[60];memset(frame,0x41,sizeof frame);
    for(unsigned i=0;i<16;i++)assert(!dev.transmit(dev.context,frame,sizeof frame));
    assert(dev.transmit(dev.context,frame,sizeof frame)==-EAGAIN);
    assert((tx[0].status&0x83000000U)==0x83000000U);
    assert(!memcmp(memory_phys_ptr(tx[0].addr),frame,60));
    tx[0].status&=~0x80000000U;assert(!dev.transmit(dev.context,frame,60));
    memcpy(memory_phys_ptr(rx[0].addr),frame,60);rx[0].detail=64;rx[0].status=0x0300f800U;
    dev.poll(dev.context);
    assert(received==1 && received_size==60 && !memcmp(received_data,frame,60));
    assert(rx[0].status&0x80000000U);
    rx[1].status=0x0200f800U;rx[2].status=0x0100f800U;
    rx[3].status=0x4300f800U;rx[3].detail=64;dev.poll(dev.context);assert(received==1);
    nic_present=3;nic_reject=2;pci_scan();
    assert(!pcnet_init(123) && started==2 && !nic_commands[1] &&
           (nic_commands[2]&PCI_COMMAND_BUS_MASTER));
    puts("PCnet PCI/style-2 DMA rings/rollback and multi-device failure isolation PASS");return 0;
}
