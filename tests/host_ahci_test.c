/* Hardware model for the polling AHCI driver. No host disk is opened. */
#include <kilons/ahci.h>
#include <kilons/block.h>
#include <kilons/memory.h>
#include <kilons/vm.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {PORT_BASE=0x100,PORT_SIZE=0x80,CLB=0,CLBU=4,IS=0x10,IE=0x14,
      CMD=0x18,TFD=0x20,SIG=0x24,SSTS=0x28,SERR=0x30,SACT=0x34,CI=0x38};
enum {NORMAL,TIMEOUT,STUCK,TASK_ERROR,BAD_SECTOR};
static volatile uint32_t mmio[0x1100/4];
static _Alignas(4096) unsigned char pages[48][4096];
static bool allocated[48],high_dma,bios_stuck,enable_fail;
static unsigned maps,commands[8],writes[8],flushes[8],mode[8];
static uint64_t addresses[48],last_lba[8];
static uint8_t disk[8][16][512],last_command[8];
static uint16_t pci_command;
static const struct pci_device device={
    .address={0,3,0},.vendor_id=0x8086,.device_id=0x2922,
    .class_code=1,.subclass=6,.interface=1
};
static volatile uint32_t *port(unsigned n) {return mmio+(PORT_BASE+n*PORT_SIZE)/4;}
static void setword(uint8_t *p,unsigned n,uint16_t v) {p[2*n]=(uint8_t)v;p[2*n+1]=(uint8_t)(v>>8);}
static unsigned allocated_count(void) {
    unsigned n=0;for(unsigned i=0;i<48;i++)n+=allocated[i];return n;
}
uint64_t page_alloc(void) {
    for(unsigned i=0;i<48;i++)if(!allocated[i]) {
        allocated[i]=true;
        addresses[i]=(high_dma?UINT64_C(0x100000000):UINT64_C(0x100000))+(uint64_t)i*4096;
        memset(pages[i],0xa5,sizeof pages[i]);return addresses[i];
    }
    return 0;
}
uint64_t page_alloc_below(uint64_t ceiling) {
    if(high_dma && ceiling<=UINT64_C(0x100000000))return 0;
    return page_alloc();
}
bool page_free(uint64_t p) {
    for(unsigned i=0;i<48;i++)if(allocated[i] && addresses[i]==p) {
        allocated[i]=false;return true;
    }
    assert(!"free of unknown DMA page");return false;
}
void *memory_phys_ptr(uint64_t p) {
    for(unsigned i=0;i<48;i++)if(allocated[i] && p>=addresses[i] && p-addresses[i]<4096)
        return pages[i]+(size_t)(p-addresses[i]);
    return NULL;
}
void *vm_ioremap(uint64_t physical,size_t length) {
    assert(physical==0xfebf0000U && length<=sizeof mmio && length>=0x100);
    maps++;return (void *)mmio;
}
bool vm_iounmap(void *address,size_t length) {
    assert(address==(void *)mmio && length<=sizeof mmio && maps);
    maps--;return true;
}
struct pci_bar pci_get_bar(const struct pci_device *d,unsigned i) {
    assert(d && i==5);return (struct pci_bar){PCI_BAR_MEM32,0xfebf0000U,false};
}
uint16_t pci_read16(struct pci_address a,uint16_t off) {(void)a;assert(off==4);return pci_command;}
void pci_write16(struct pci_address a,uint16_t off,uint16_t v) {(void)a;assert(off==4);pci_command=v;}
bool pci_enable(const struct pci_device *d,uint16_t bits) {
    assert(d);if(enable_fail)return false;pci_command|=bits;return true;
}
uint32_t ahci_test_read32(volatile uint32_t *r) {return *r;}
static void identify(uint8_t *buf,unsigned n) {
    memset(buf,0,512);
    setword(buf,0,0x40);setword(buf,49,0x300);
    if(n==7) {
        setword(buf,83,0x5000);setword(buf,60,0x1234);setword(buf,61,0x0a);
    } else {
        setword(buf,83,n==2?0x4400:0x7400);
        setword(buf,100,0x4000);setword(buf,101,0x1234);setword(buf,102,1);
    }
    if(mode[n]==BAD_SECTOR){setword(buf,106,0x5000);setword(buf,117,1024);}
    setword(buf,27,0x5445);setword(buf,28,0x5354);
}
static void execute(unsigned n) {
    volatile uint32_t *p=port(n);
    uint64_t clb=p[CLB/4]|((uint64_t)p[CLBU/4]<<32);
    uint32_t *h=memory_phys_ptr(clb);
    assert(h && (h[0]&31)==5 && !(clb&1023));
    uint64_t table=h[2]|((uint64_t)h[3]<<32);
    assert(!(table&127));
    uint8_t *f=memory_phys_ptr(table);
    assert(f && f[0]==0x27 && f[1]==0x80);
    uint32_t *prdt=(uint32_t *)(f+0x80);
    unsigned cmd=f[2],entries=h[0]>>16;
    bool writing=(h[0]&64)!=0;
    commands[n]++;last_command[n]=(uint8_t)cmd;
    if(mode[n]==TIMEOUT || mode[n]==STUCK)return;
    if(mode[n]==TASK_ERROR){p[IS/4]|=1U<<30;p[TFD/4]=1;p[CI/4]=0;return;}
    unsigned bytes=0;
    uint8_t *buf=NULL;
    if(entries) {
        assert(entries==1);
        uint64_t data=prdt[0]|((uint64_t)prdt[1]<<32);
        buf=memory_phys_ptr(data);assert(buf);
        bytes=(prdt[3]&0x3fffffU)+1;assert(bytes==512);
    }
    uint64_t lba=f[4]|((uint64_t)f[5]<<8)|((uint64_t)f[6]<<16);
    if(cmd==0x25 || cmd==0x35)
        lba|=(uint64_t)f[8]<<24|(uint64_t)f[9]<<32|(uint64_t)f[10]<<40;
    else if(cmd==0xc8 || cmd==0xca)lba|=(uint64_t)(f[7]&15)<<24;
    if(cmd==0xec) {
        assert(!writing && bytes==512);identify(buf,n);
    } else if(cmd==0x25 || cmd==0xc8) {
        assert(!writing && bytes==512 && f[12]==1 && (f[7]&0x40));
        last_lba[n]=lba;
        if(lba<16)memcpy(buf,disk[n][lba],512);
        else for(unsigned i=0;i<512;i++)buf[i]=(uint8_t)(lba+i);
    } else if(cmd==0x35 || cmd==0xca) {
        assert(writing && bytes==512 && lba<16 && f[12]==1);
        writes[n]++;last_lba[n]=lba;memcpy(disk[n][lba],buf,512);
    } else {
        assert((cmd==0xea || cmd==0xe7) && !writing && !bytes && !entries);
        flushes[n]++;
    }
    h[1]=bytes;p[TFD/4]=0;p[CI/4]=0;
}
void ahci_test_write32(volatile uint32_t *r,uint32_t v) {
    size_t off=(size_t)((uintptr_t)r-(uintptr_t)mmio);
    assert(off<sizeof mmio && !(off&3));
    if(off==0x28) {
        *r=v&~(1U<<3);
        if(v&2) {if(!bios_stuck)*r&=~((1U<<0)|(1U<<4));}
        else *r|=1;
        return;
    }
    if(off<PORT_BASE){*r=v;return;}
    unsigned n=(unsigned)((off-PORT_BASE)/PORT_SIZE);
    unsigned reg=(unsigned)((off-PORT_BASE)%PORT_SIZE);
    assert(n<8);
    if(reg==IS || reg==SERR){*r&=~v;return;}
    if(reg==CMD) {
        uint32_t old=*r;
        *r=v&~((1U<<14)|(1U<<15));
        if(v&1)*r|=1U<<15;
        else if(mode[n]==STUCK && (port(n)[CI/4]&1))*r|=1U<<15;
        else if(old&1)port(n)[CI/4]=0;
        if(v&(1U<<4))*r|=1U<<14;
        return;
    }
    *r=v;
    if(reg==CI && (v&1))execute(n);
}
static void initialize(void) {
    memset((void *)mmio,0,sizeof mmio);
    memset(mode,0,sizeof mode);memset(commands,0,sizeof commands);
    memset(writes,0,sizeof writes);memset(flushes,0,sizeof flushes);
    mmio[0]=(1U<<31)|7;mmio[0x0c/4]=0xff;mmio[0x10/4]=0x00010200;
    mmio[0x24/4]=1;mmio[0x28/4]=1;
    for(unsigned i=0;i<8;i++) {
        port(i)[SIG/4]=0x101;port(i)[SSTS/4]=0x103;
    }
    block_init();
}
static void identify_validation(void) {
    uint8_t data[512];struct ahci_identify info;
    identify(data,0);
    assert(ahci_decode_identify(data,&info) && info.lba48 && info.flush && info.flush_ext);
    assert(info.sectors==(UINT64_C(1)<<32|UINT64_C(0x1234)<<16|0x4000));
    assert(!strcmp(info.model,"TEST"));
    identify(data,7);
    assert(ahci_decode_identify(data,&info) && !info.lba48 && info.flush);
    setword(data,49,0x200);assert(!ahci_decode_identify(data,&info));
    identify(data,0);setword(data,0,0x8000);assert(!ahci_decode_identify(data,&info));
    mode[0]=BAD_SECTOR;identify(data,0);assert(!ahci_decode_identify(data,&info));mode[0]=NORMAL;
    identify(data,0);setword(data,106,0x5000);setword(data,117,2048);
    assert(ahci_decode_identify(data,&info) && info.sector_size==4096);
    assert(!ahci_decode_identify(NULL,&info) && !ahci_decode_identify(data,NULL));
}
int main(void) {
    initialize();identify_validation();
    enable_fail=true;
    assert(ahci_register_block(&device,0)<0 && !maps && !pci_command);
    enable_fail=false;bios_stuck=true;
    assert(ahci_register_block(&device,0)<0 && !maps && !pci_command && !mmio[1]);
    bios_stuck=false;
    /* A 32-bit-only HBA must never receive a high DMA address. */
    mmio[0]=7;high_dma=true;
    assert(ahci_register_block(&device,0)<0 && !allocated_count() && !maps && !commands[0]);
    high_dma=false;mmio[0]=(1U<<31)|7;
    port(6)[SIG/4]=0xeb140101;
    assert(ahci_register_block(&device,6)<0 && !maps && !allocated_count());
    high_dma=true; /* Also exercise upper DMA address words. */
    int ro=ahci_register_block(&device,0);
    assert(ro>=0 && maps==1 && allocated_count()==2 && commands[0]==1 && !writes[0]);
    uint8_t data[512],out[512];memset(data,0x5a,sizeof data);
    assert(!block_write(ro,0,data) && !writes[0]);
    assert(ahci_register_writable_block(&device,0)<0);
    uint64_t high_lba=UINT64_C(0x100000001);
    assert(block_read(ro,high_lba,out) && last_lba[0]==high_lba && last_command[0]==0x25);
    for(unsigned i=0;i<512;i++)assert(out[i]==(uint8_t)(high_lba+i));
    int rw=ahci_register_writable_block(&device,1);
    assert(rw>=0 && !writes[1] && !flushes[1]);
    assert(block_write(rw,3,data) && writes[1]==1 && last_command[1]==0x35);
    assert(block_flush(rw) && flushes[1]==1 && last_command[1]==0xea);
    assert(block_read(rw,3,out) && !memcmp(out,data,512));
    assert(!block_read(rw,UINT64_MAX,out) && !block_write(rw,UINT64_MAX,data));
    unsigned before=allocated_count();
    assert(ahci_register_writable_block(&device,2)<0 && allocated_count()==before);
    assert(ahci_register_block(&device,2)>=0);
    before=allocated_count();mode[3]=TIMEOUT;
    assert(ahci_register_block(&device,3)<0 && allocated_count()==before && commands[3]==1);
    mode[4]=STUCK;
    assert(ahci_register_block(&device,4)<0 && allocated_count()==before+2);
    assert(ahci_register_block(&device,4)<0 && commands[4]==1);
    mode[5]=BAD_SECTOR;before=allocated_count();
    assert(ahci_register_block(&device,5)<0 && allocated_count()==before);
    port(6)[SIG/4]=0x101;
    int legacy=ahci_register_writable_block(&device,7);
    assert(legacy>=0 && block_write(legacy,2,data) && last_command[7]==0xca);
    assert(block_flush(legacy) && last_command[7]==0xe7);
    mode[1]=TIMEOUT;
    unsigned count=commands[1];
    assert(!block_write(rw,4,data) && commands[1]==count+1);
    assert(!block_write(rw,4,data) && !block_read(rw,0,out) && !block_flush(rw));
    assert(commands[1]==count+1); /* No retry of an uncertain write. */
    mode[0]=TASK_ERROR;count=commands[0];
    assert(!block_read(ro,0,out) && commands[0]==count+1);
    assert(!block_read(ro,0,out) && commands[0]==count+1);
    puts("AHCI IDENTIFY / DMA / read-only / explicit write / flush / timeout / cleanup PASS");
    return 0;
}
