#include <kilons/pci.h>
#include <kilons/spinlock.h>
static kilons_spinlock_t config_lock=KILONS_SPINLOCK_INIT;
static struct pci_device devices[PCI_MAX_DEVICES];
static size_t count;
static bool truncated;
static bool valid(struct pci_address a,uint16_t off) {
    return a.device<32 && a.function<8 && off<256;
}
static uint32_t address(struct pci_address a,uint16_t off) {
    return 0x80000000U|((uint32_t)a.bus<<16)|((uint32_t)a.device<<11)|
           ((uint32_t)a.function<<8)|(off&0xfcU);
}
#ifndef KILONS_PCI_TEST
static uint32_t read_config(uint32_t a) {
    uint32_t value;
    __asm__ volatile("outl %0,%1"::"a"(a),"d"((uint16_t)0xcf8):"memory");
    __asm__ volatile("inl %1,%0":"=a"(value):"d"((uint16_t)0xcfc));
    return value;
}
static void write_config16(uint32_t a,uint16_t off,uint16_t value) {
    uint16_t port=(uint16_t)(0xcfc+(off&2U));
    __asm__ volatile("outl %0,%1"::"a"(a),"d"((uint16_t)0xcf8):"memory");
    __asm__ volatile("outw %0,%1"::"a"(value),"d"(port):"memory");
}
#endif
uint32_t pci_read32(struct pci_address a,uint16_t off) {
    if(!valid(a,off) || (off&3U))return UINT32_MAX;
    uint64_t f=kilons_spin_lock_irqsave(&config_lock);
#ifdef KILONS_PCI_TEST
    uint32_t v=pci_test_read32(address(a,off));
#else
    uint32_t v=read_config(address(a,off));
#endif
    kilons_spin_unlock_irqrestore(&config_lock,f);
    return v;
}
uint16_t pci_read16(struct pci_address a,uint16_t off) {
    if(!valid(a,off) || (off&1U))return UINT16_MAX;
    return (uint16_t)(pci_read32(a,off&~3U)>>(8U*(off&2U)));
}
void pci_write16(struct pci_address a,uint16_t off,uint16_t value) {
    if(!valid(a,off) || (off&1U))return;
    uint64_t f=kilons_spin_lock_irqsave(&config_lock);
#ifdef KILONS_PCI_TEST
    pci_test_write16(address(a,off)|(off&2U),value);
#else
    write_config16(address(a,off),off,value);
#endif
    kilons_spin_unlock_irqrestore(&config_lock,f);
}
/* The config address/data ports are shared by all CPUs. Keep the lock for
 * the entire read/modify/write/readback sequence, including command W1C safety. */
static uint16_t command_read_locked(struct pci_address a) {
#ifdef KILONS_PCI_TEST
    return (uint16_t)pci_test_read32(address(a,4));
#else
    return (uint16_t)read_config(address(a,4));
#endif
}
bool pci_update_command(struct pci_address a,uint16_t clear,uint16_t set) {
    if(!valid(a,4) || ((clear|set)&~0x07ffU) || (clear&set))return false;
    uint64_t flags=kilons_spin_lock_irqsave(&config_lock);
    uint16_t old=command_read_locked(a),value=(uint16_t)((old&~clear)|set);
    bool ok=old!=UINT16_MAX;
    if(ok) {
#ifdef KILONS_PCI_TEST
        pci_test_write16(address(a,4),value);
#else
        write_config16(address(a,4),4,value);
#endif
        uint16_t actual=command_read_locked(a);
        ok=actual!=UINT16_MAX && (actual&set)==set && !(actual&clear);
    }
    kilons_spin_unlock_irqrestore(&config_lock,flags);
    return ok;
}
bool pci_enable(const struct pci_device *d,uint16_t bits) {
    return d && !(bits&~7U) && pci_update_command(d->address,0,bits);
}
static bool has_pcie(struct pci_address a) {
    if(!(pci_read16(a,6)&0x10U))return false;
    uint16_t ptr=pci_read16(a,0x34)&0xfcU;
    uint32_t seen[8]={0};
    for(unsigned n=0;n<48 && ptr>=0x40 && ptr<=0xfc;n++) {
        unsigned i=ptr>>2;
        if(seen[i>>5]&(1U<<(i&31)))return false;
        seen[i>>5]|=1U<<(i&31);
        uint16_t cap=pci_read16(a,ptr);
        if((cap&0xffU)==0x10U)return true;
        ptr=(cap>>8)&0xfcU;
    }
    return false;
}
void pci_scan(void) {
    count=0;truncated=false;
    for(unsigned bus=0;bus<256;bus++)for(unsigned dev=0;dev<32;dev++) {
        struct pci_address a={(uint8_t)bus,(uint8_t)dev,0};
        if((pci_read32(a,0)&0xffffU)==0xffffU)continue;
        unsigned functions=(pci_read32(a,0x0c)&0x00800000U)?8U:1U;
        for(unsigned fn=0;fn<functions;fn++) {
            a.function=(uint8_t)fn;
            uint32_t id=pci_read32(a,0);
            if((id&0xffffU)==0xffffU)continue;
            if(count==PCI_MAX_DEVICES){truncated=true;continue;}
            uint32_t cls=pci_read32(a,8),hdr=pci_read32(a,0x0c);
            devices[count++]=(struct pci_device){.address=a,.vendor_id=(uint16_t)id,
                .device_id=(uint16_t)(id>>16),.class_code=(uint8_t)(cls>>24),
                .subclass=(uint8_t)(cls>>16),.interface=(uint8_t)(cls>>8),
                .revision=(uint8_t)cls,.header_type=(uint8_t)(hdr>>16),
                .pcie=has_pcie(a)};
        }
    }
}
size_t pci_device_count(void){return count;}
bool pci_scan_truncated(void){return truncated;}
const struct pci_device *pci_device_at(size_t i){return i<count?&devices[i]:NULL;}
const struct pci_device *pci_find_class(uint8_t c,uint8_t s,uint8_t p,size_t n) {
    for(size_t i=0;i<count;i++)if(devices[i].class_code==c && devices[i].subclass==s &&
       devices[i].interface==p && n--==0)return &devices[i];
    return NULL;
}
struct pci_bar pci_get_bar(const struct pci_device *d,unsigned i) {
    struct pci_bar none={PCI_BAR_NONE,0,false};
    if(!d || (d->header_type&0x7fU)!=0 || i>=6)return none;
    /* Reject the upper half of a preceding 64-bit BAR. */
    for(unsigned k=0;k<i;k++) {
        uint32_t v=pci_read32(d->address,0x10+4*k);
        if(!(v&1U) && (v&6U)==4U) {
            if(k+1==i)return none;
            k++;
        }
    }
    uint32_t low=pci_read32(d->address,0x10+4*i);
    if(!low || low==UINT32_MAX)return none;
    if(low&1U)return (struct pci_bar){PCI_BAR_IO,low&~3U,false};
    unsigned type=(low>>1)&3U;
    uint64_t base=low&~15U;
    if(type==0)return (struct pci_bar){PCI_BAR_MEM32,base,(low&8U)!=0};
    if(type==2 && i<5) {
        base|=(uint64_t)pci_read32(d->address,0x14+4*i)<<32;
        return (struct pci_bar){PCI_BAR_MEM64,base,(low&8U)!=0};
    }
    return none;
}
