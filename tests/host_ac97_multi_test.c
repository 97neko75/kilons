/* Two independent emulated ICH controllers, including their VFS handles. */
#include <kilons/ac97.h>
#include <kilons/pci.h>
#include <kilons/memory.h>
#include <kilons/ramfs.h>
#include <kilons/vfs.h>
#include <kilons/kerrno.h>
#include "../include/sys/soundcard.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct pci_device devices[2]={
    {.vendor_id=0x8086,.device_id=0x2415,.class_code=4,.address={0,0,0}},
    {.vendor_id=0x8086,.device_id=0x2415,.class_code=4,.address={0,1,0}}
};
static unsigned char pages[64][4096] __attribute__((aligned(4096)));
static unsigned allocated;
static struct registers {uint32_t global,bdbar;uint16_t sr;uint8_t civ,lvi,cr;} regs[2];
size_t pci_device_count(void){return 2;}
const struct pci_device *pci_device_at(size_t i){return i<2?&devices[i]:NULL;}
struct pci_bar pci_get_bar(const struct pci_device *d,unsigned i) {
    unsigned n=(unsigned)(d-devices);assert(n<2 && i<2);
    return (struct pci_bar){PCI_BAR_IO,(i?0x4000U:0x1000U)+n*0x1000U,false};
}
static uint16_t commands[2];
uint16_t pci_read16(struct pci_address a,uint16_t off){assert(off==4 && a.device<2);return commands[a.device];}
void pci_write16(struct pci_address a,uint16_t off,uint16_t v){assert(off==4 && a.device<2);commands[a.device]=v;}
bool pci_update_command(struct pci_address a,uint16_t clear,uint16_t set) {
    assert(a.device<2);commands[a.device]=(uint16_t)((commands[a.device]&~clear)|set);return true;
}
bool pci_enable(const struct pci_device *d,uint16_t bits){return pci_update_command(d->address,0,bits);}
uint64_t page_alloc(void){return allocated<64?(uint64_t)(++allocated)*4096:0;}
uint64_t page_alloc_below(uint64_t cap){uint64_t p=page_alloc();assert(!p || p<cap);return p;}
bool page_free(uint64_t p){assert(p && p%4096==0);return true;}
void *memory_phys_ptr(uint64_t p){return p && p%4096==0 && p/4096<=64?pages[p/4096-1]:NULL;}
static struct registers *reg(uint16_t p,unsigned *offset) {
    unsigned n=p>=0x5000?1:0,base=0x4000+n*0x1000;
    assert(p>=base && p<base+0x40);*offset=p-base;return &regs[n];
}
uint8_t ac97_test_in8(uint16_t p) {
    unsigned off;struct registers *r=reg(p,&off);
    if(off==0x0b)return 0; /* capture reset completed */
    if(off==0x14)return r->civ;
    if(off==0x1b)return r->cr;
    assert(0);return 0;
}
uint16_t ac97_test_in16(uint16_t p) {
    unsigned off;struct registers *r=reg(p,&off);
    assert(off==0x16);return r->sr;
}
uint32_t ac97_test_in32(uint16_t p) {
    unsigned off;struct registers *r=reg(p,&off);
    if(off==0x2c)return r->global;
    assert(off==0x30);return 0x100;
}
void ac97_test_out8(uint16_t p,uint8_t v) {
    unsigned off;struct registers *r=reg(p,&off);
    if(off==0x0b)return; /* capture reset */
    if(off==0x1b){r->cr=v==2?0:v;if(v==2){r->civ=0;r->sr=1;}if(v==1)r->sr=0;return;}
    assert(off==0x15);r->lvi=v;
}
void ac97_test_out16(uint16_t p,uint16_t v) {
    if(p>=0x4000 && p<0x5040) {
        unsigned off;struct registers *r=reg(p,&off);if(off==6)return;assert(off==0x16);r->sr&=(uint16_t)~v;return;
    }
    assert((p>=0x1000 && p<0x1020) || (p>=0x2000 && p<0x2020));
    (void)v;
}
void ac97_test_out32(uint16_t p,uint32_t v) {
    unsigned off;struct registers *r=reg(p,&off);
    if(off==0x2c)r->global=v;
    else {assert(off==0x10);r->bdbar=v;}
}
int main(void) {
    assert(ac97_init() && ac97_device_count()==2 && allocated==18);
    ramfs_init();vfs_init();
    int a=vfs_open("/dev/dsp",VFS_WRITE,0),b=vfs_open("/dev/dsp1",VFS_WRITE,0);
    assert(a>=0 && b>=0);
    assert(vfs_open("/dev/dsp1",VFS_WRITE,0)<0 && vfs_errno()==K_EBUSY);
    unsigned char x[]={1,2,3,4},y[]={9,8,7,6};
    assert(vfs_write(a,x,4)==4 && vfs_write(b,y,4)==4);
    assert(regs[0].bdbar && regs[1].bdbar && regs[0].bdbar!=regs[1].bdbar);
    int m=vfs_open("/dev/mixer1",VFS_READ|VFS_WRITE,0);
    int volume=25|(25<<8);
    assert(m>=0 && vfs_audio_control(m,SOUND_MIXER_WRITE_VOLUME,&volume)==0);
    volume=0;assert(vfs_audio_control(m,SOUND_MIXER_READ_VOLUME,&volume)==0 && volume==(25|(25<<8)));
    int first=vfs_open("/dev/mixer",VFS_READ,0);volume=0;
    assert(first>=0 && vfs_audio_control(first,SOUND_MIXER_READ_VOLUME,&volume)==0 && volume!=(25|(25<<8)));
    assert(vfs_install_claim(b,0)==-K_EACCES);
    assert(vfs_close(first)==0 && vfs_close(m)==0 && vfs_close(a)==0 && vfs_close(b)==0);
    puts("Independent AC97 controllers, DMA, mixer and VFS PASS");
}
