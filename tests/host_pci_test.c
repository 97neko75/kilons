#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <kilons/pci.h>
static uint32_t config[3][64];
static uint16_t status;
static int slot(uint32_t a) {
    unsigned bus=(a>>16)&255,dev=(a>>11)&31,fn=(a>>8)&7;
    if(bus==0 && dev==2 && fn==0)return 0;
    if(bus==0 && dev==2 && fn==1)return 1;
    if(bus==3 && dev==4 && fn==0)return 2;
    return -1;
}
uint32_t pci_test_read32(uint32_t a) {
    int s=slot(a);return s<0?UINT32_MAX:config[s][(a&0xfcU)>>2];
}
void pci_test_write16(uint32_t a,uint16_t v) {
    int s=slot(a);assert(s>=0);
    unsigned shift=(a&2U)*8U,idx=(a&0xfcU)>>2;
    if(idx==1 && shift==16)status++;
    config[s][idx]=(config[s][idx]&~(0xffffU<<shift))|((uint32_t)v<<shift);
}
int main(void) {
    memset(config,0,sizeof(config));
    config[0][0]=0x100e8086;config[0][1]=0x00100000;
    config[0][2]=0x02000001;config[0][3]=0x00800000;
    config[0][0x34/4]=0x40;config[0][0x40/4]=0x10;
    config[0][0x10/4]=0x1000000c;config[0][0x14/4]=2;
    config[1][0]=0x12345678;config[1][2]=0x01060100;
    config[2][0]=0x11112222;config[2][2]=0x01080200;
    config[2][0x10/4]=0xc001;
    pci_scan();
    assert(pci_device_count()==3 && !pci_scan_truncated());
    const struct pci_device *d=pci_find_class(2,0,0,0);
    assert(d && d->pcie && !pci_find_class(2,0,0,1));
    struct pci_bar bar=pci_get_bar(d,0);
    assert(bar.kind==PCI_BAR_MEM64 && bar.address==0x210000000ULL && bar.prefetchable);
    assert(pci_get_bar(d,1).kind==PCI_BAR_NONE);
    assert(pci_enable(d,PCI_COMMAND_MEMORY|PCI_COMMAND_BUS_MASTER));
    assert(pci_read16(d->address,4)==6 && pci_read16(d->address,6)==0x10 && !status);
    assert(!pci_update_command(d->address,4,4));
    assert(!pci_update_command(d->address,0,0x8000));
    assert(pci_update_command(d->address,PCI_COMMAND_BUS_MASTER,0));
    assert(pci_read16(d->address,4)==PCI_COMMAND_MEMORY && !status);
    assert(pci_update_command(d->address,0,PCI_COMMAND_BUS_MASTER|0x400));
    assert(pci_read16(d->address,4)==0x406 && pci_read16(d->address,6)==0x10 && !status);
    assert(pci_read32(d->address,3)==UINT32_MAX);
    d=pci_find_class(1,8,2,0);
    assert(d && pci_get_bar(d,0).kind==PCI_BAR_IO);
    puts("PCI enumeration, capabilities, BARs and command PASS");
}
