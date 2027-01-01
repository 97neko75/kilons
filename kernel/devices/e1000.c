#include <kilons/net.h>
#include <kilons/memory.h>
#include <kilons/vm.h>
#include <kilons/kerrno.h>
#include <kilons/pci.h>

/* Intel 82540EM legacy descriptors, PCI memory BAR register window. This driver
 * polls the rings and does not require an interrupt route.
 * DMA is coherent on the supported AMD64 target, without an IOMMU. */
#define E1000_VENDOR 0x8086U
#define E1000_DEVICE 0x100eU
#define REG_CTRL 0x0000U
#define REG_STATUS 0x0008U
#define REG_EERD 0x0014U
#define REG_ICR 0x00c0U
#define REG_IMC 0x00d8U
#define REG_RCTL 0x0100U
#define REG_TCTL 0x0400U
#define REG_TIPG 0x0410U
#define REG_RDBAL 0x2800U
#define REG_RDBAH 0x2804U
#define REG_RDLEN 0x2808U
#define REG_RDH 0x2810U
#define REG_RDT 0x2818U
#define REG_TDBAL 0x3800U
#define REG_TDBAH 0x3804U
#define REG_TDLEN 0x3808U
#define REG_TDH 0x3810U
#define REG_TDT 0x3818U
#define REG_RAL 0x5400U
#define REG_RAH 0x5404U
#define RX_COUNT 32U
#define TX_COUNT 16U
#define RX_DD 1U
#define RX_EOP 2U
#define TX_DD 1U
#define CTRL_RST (1U<<26)
#define CTRL_SLU (1U<<6)
#define RCTL_EN (1U<<1)
#define RCTL_MPE (1U<<4)
#define RCTL_BAM (1U<<15)
#define RCTL_SECRC (1U<<26)
#define TCTL_EN (1U<<1)
#define TCTL_PSP (1U<<3)
struct rx_desc {
    uint64_t address;
    uint16_t length,checksum;
    uint8_t status,errors;
    uint16_t special;
} __attribute__((packed));
struct tx_desc {
    uint64_t address;
    uint16_t length;
    uint8_t cso,command,status,css;
    uint16_t special;
} __attribute__((packed));
_Static_assert(sizeof(struct rx_desc)==16 && sizeof(struct tx_desc)==16,"legacy descriptor size");
struct nic {
    uint64_t bar;
    volatile uint32_t *regs;
    struct pci_address pci;
    uint16_t command;
    uint64_t rx_ring_phys,tx_ring_phys,rx_phys[RX_COUNT],tx_phys[TX_COUNT];
    volatile struct rx_desc *rx;
    volatile struct tx_desc *tx;
    uint8_t *rx_buf[RX_COUNT],*tx_buf[TX_COUNT];
    unsigned rx_next,tx_next,tx_clean,tx_used;
    bool active,discard,quarantined;
};
static struct nic cards[NET_MAX_INTERFACES];
static struct nic *active_card=&cards[0];
#define card (*active_card)
static bool claimed(struct pci_address a) {
    for(unsigned i=0;i<NET_MAX_INTERFACES;i++) {
        struct pci_address b=cards[i].pci;
        if((cards[i].active || cards[i].quarantined) &&
           a.bus==b.bus && a.device==b.device && a.function==b.function)return true;
    }
    return false;
}
static void barrier(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static void zero_page(void *ptr) {
    uint8_t *p=ptr;for(unsigned i=0;i<PAGE_SIZE;i++)p[i]=0;
}
/* The 82540EM I/O BAR is not implemented by all emulators. Use the
 * memory BAR for the complete register space, including descriptor rings. */
#define REG_BYTES 0x6000U
#ifdef KILONS_E1000_TEST
extern uint32_t e1000_test_mmio_read(unsigned);
extern void e1000_test_mmio_write(unsigned,uint32_t);
static uint32_t reg_read(unsigned reg) {return e1000_test_mmio_read(reg);}
static void reg_write(unsigned reg,uint32_t value) {e1000_test_mmio_write(reg,value);}
#else
static uint32_t reg_read(unsigned reg) {return card.regs[reg/4];}
static void reg_write(unsigned reg,uint32_t value) {card.regs[reg/4]=value;}
#endif
/* PCI configuration accesses go through the shared, IRQ-safe config lock.
 * The firmware assigns BARs; never probe a live BAR by writing all ones. */
static bool supported(const struct pci_device *d) {
    if(!d || d->vendor_id!=E1000_VENDOR || d->device_id!=E1000_DEVICE ||
       d->class_code!=2 || d->subclass!=0 || claimed(d->address))return false;
    struct pci_bar bar=pci_get_bar(d,0);
    return (bar.kind==PCI_BAR_MEM32 || bar.kind==PCI_BAR_MEM64) &&
           bar.address && bar.address<=UINT64_MAX-REG_BYTES;
}
static void reclaim_tx(void) {
    while(card.tx_used && (card.tx[card.tx_clean].status&TX_DD)) {
        card.tx_clean=(card.tx_clean+1)%TX_COUNT;card.tx_used--;
    }
}
static int transmit_selected(const uint8_t *frame,size_t length) {
    if(!card.active)return -K_EIO;
    if(!frame || length<14 || length>NET_FRAME_MAX)return -K_EINVAL;
    reclaim_tx();
    if(card.tx_used>=TX_COUNT-1)return -K_EAGAIN;
    unsigned i=card.tx_next;
    for(size_t j=0;j<length;j++)card.tx_buf[i][j]=frame[j];
    volatile struct tx_desc *d=&card.tx[i];
    d->length=(uint16_t)length;d->cso=0;d->css=0;d->special=0;
    d->command=0x0b; /* EOP, insert FCS, report status */
    d->status=0;barrier();
    card.tx_next=(i+1)%TX_COUNT;card.tx_used++;
    reg_write(REG_TDT,card.tx_next);return 0;
}
static int transmit(void *ctx,const uint8_t *frame,size_t length) {
    struct nic *saved=active_card;active_card=ctx;
    int rc=transmit_selected(frame,length);active_card=saved;return rc;
}
static void poll_selected(void) {
    if(!card.active)return;
    reclaim_tx();
    for(unsigned count=0;count<RX_COUNT;count++) {
        unsigned i=card.rx_next;
        volatile struct rx_desc *d=&card.rx[i];
        uint8_t status=d->status;
        if(!(status&RX_DD))break;
        barrier();
        unsigned length=d->length;
        if(!card.discard && (status&RX_EOP) && !d->errors &&
           length>=14 && length<=NET_FRAME_MAX)
            net_receive(card.rx_buf[i],length);
        if(!(status&RX_EOP))card.discard=true;
        else card.discard=false;
        d->status=0;d->errors=0;barrier();
        card.rx_next=(i+1)%RX_COUNT;reg_write(REG_RDT,i);
    }
}
static void poll(void *ctx) {
    struct nic *saved=active_card;active_card=ctx;
    poll_selected();active_card=saved;
}
static void free_pages(void) {
    for(unsigned i=0;i<RX_COUNT;i++)if(card.rx_phys[i]) {
        (void)page_free(card.rx_phys[i]);card.rx_phys[i]=0;
    }
    for(unsigned i=0;i<TX_COUNT;i++)if(card.tx_phys[i]) {
        (void)page_free(card.tx_phys[i]);card.tx_phys[i]=0;
    }
    if(card.rx_ring_phys) { (void)page_free(card.rx_ring_phys);card.rx_ring_phys=0; }
    if(card.tx_ring_phys) { (void)page_free(card.tx_ring_phys);card.tx_ring_phys=0; }
}
static bool alloc_pages(void) {
    card.rx_ring_phys=page_alloc();card.tx_ring_phys=page_alloc();
    if(!card.rx_ring_phys || !card.tx_ring_phys)return false;
    card.rx=memory_phys_ptr(card.rx_ring_phys);card.tx=memory_phys_ptr(card.tx_ring_phys);
    if(!card.rx || !card.tx)return false;
    zero_page((void *)card.rx);zero_page((void *)card.tx);
    for(unsigned i=0;i<RX_COUNT;i++) {
        card.rx_phys[i]=page_alloc();
        if(!card.rx_phys[i] || !(card.rx_buf[i]=memory_phys_ptr(card.rx_phys[i])))return false;
        card.rx[i].address=card.rx_phys[i];
    }
    for(unsigned i=0;i<TX_COUNT;i++) {
        card.tx_phys[i]=page_alloc();
        if(!card.tx_phys[i] || !(card.tx_buf[i]=memory_phys_ptr(card.tx_phys[i])))return false;
        card.tx[i].address=card.tx_phys[i];card.tx[i].status=TX_DD;
    }
    return true;
}
static bool read_mac(uint8_t mac[6]) {
    uint32_t lo=reg_read(REG_RAL),hi=reg_read(REG_RAH);
    if(!(hi&(1U<<31))) {
        /* Some firmware leaves RAR unset. Read the three EEPROM words. */
        for(unsigned i=0;i<3;i++) {
            reg_write(REG_EERD,(i<<8)|1U);
            uint32_t v=0;unsigned wait;
            for(wait=0;wait<100000;wait++) { v=reg_read(REG_EERD);if(v&0x10U)break; }
            if(wait==100000)return false;
            mac[2*i]=(uint8_t)(v>>16);mac[2*i+1]=(uint8_t)(v>>24);
        }
        lo=(uint32_t)mac[0]|((uint32_t)mac[1]<<8)|((uint32_t)mac[2]<<16)|((uint32_t)mac[3]<<24);
        hi=(uint32_t)mac[4]|((uint32_t)mac[5]<<8);
        reg_write(REG_RAL,lo);reg_write(REG_RAH,hi|(1U<<31));
    }
    for(unsigned i=0;i<4;i++)mac[i]=(uint8_t)(lo>>(8*i));
    mac[4]=(uint8_t)hi;mac[5]=(uint8_t)(hi>>8);
    if(mac[0]&1U)return false;
    for(unsigned i=0;i<6;i++)if(mac[i])return true;
    return false;
}
static int attach(const struct pci_device *pci,uint64_t ticks) {
    struct pci_bar bar=pci_get_bar(pci,0);
    card.bar=bar.address;card.pci=pci->address;
    card.command=pci_read16(card.pci,4);
    if(card.command==UINT16_MAX)return -K_EIO;
    if(!pci_update_command(card.pci,0,PCI_COMMAND_MEMORY|PCI_COMMAND_BUS_MASTER|0x0400U)) {
        (void)pci_update_command(card.pci,PCI_COMMAND_BUS_MASTER,0);
        return -K_EIO;
    }
#ifndef KILONS_E1000_TEST
    card.regs=vm_ioremap(card.bar,REG_BYTES);
    if(!card.regs) {
        (void)pci_update_command(card.pci,PCI_COMMAND_BUS_MASTER,0);
        pci_write16(card.pci,4,(uint16_t)(card.command&~PCI_COMMAND_BUS_MASTER));
        return -K_EIO;
    }
#endif
    reg_write(REG_IMC,0xffffffffU);reg_write(REG_RCTL,0);reg_write(REG_TCTL,0);
    reg_write(REG_CTRL,reg_read(REG_CTRL)|CTRL_RST);
    unsigned wait;
    for(wait=0;wait<100000;wait++)if(!(reg_read(REG_CTRL)&CTRL_RST))break;
    if(wait==100000)goto fail;
    reg_write(REG_IMC,0xffffffffU);(void)reg_read(REG_ICR);
    struct net_device dev={.transmit=transmit,.poll=poll,.context=&card};
    if(!read_mac(dev.mac) || !alloc_pages())goto fail;
    reg_write(REG_CTRL,reg_read(REG_CTRL)|CTRL_SLU);
    reg_write(REG_RDBAL,(uint32_t)card.rx_ring_phys);
    reg_write(REG_RDBAH,(uint32_t)(card.rx_ring_phys>>32));
    reg_write(REG_RDLEN,RX_COUNT*16);reg_write(REG_RDH,0);reg_write(REG_RDT,RX_COUNT-1);
    reg_write(REG_TDBAL,(uint32_t)card.tx_ring_phys);
    reg_write(REG_TDBAH,(uint32_t)(card.tx_ring_phys>>32));
    reg_write(REG_TDLEN,TX_COUNT*16);reg_write(REG_TDH,0);reg_write(REG_TDT,0);
    reg_write(REG_TIPG,0x0060200aU);
    barrier();
    reg_write(REG_TCTL,TCTL_EN|TCTL_PSP|(0x10U<<4)|(0x40U<<12));
    reg_write(REG_RCTL,RCTL_EN|RCTL_MPE|RCTL_BAM|RCTL_SECRC);
    card.rx_next=card.tx_next=card.tx_clean=card.tx_used=0;card.discard=false;
    card.active=true;
    if(net_register(&dev,ticks)<0)goto fail;
    return 0;
fail:
    card.active=false;
    reg_write(REG_RCTL,0);reg_write(REG_TCTL,0);
    /* A failed reset may leave the controller running. Never free its DMA
     * pages or MMIO mapping until PCI bus mastering has been disabled. */
    if(!pci_update_command(card.pci,PCI_COMMAND_BUS_MASTER,0)) {
        card.quarantined=true;return -K_EIO;
    }
    free_pages();
#ifndef KILONS_E1000_TEST
    (void)vm_iounmap((void *)card.regs,REG_BYTES);card.regs=NULL;
#endif
    pci_write16(card.pci,4,(uint16_t)(card.command&~PCI_COMMAND_BUS_MASTER));
    return -K_EIO;
}

/* Probe every matching PCI function. Each registered interface owns its
 * descriptor rings and register window. Calls are serialized by the kernel. */
int e1000_init(uint64_t ticks) {
    struct nic *saved=active_card;
    int added=0,err=-K_ENXIO;bool existing=false;
    for(unsigned i=0;i<NET_MAX_INTERFACES;i++)if(cards[i].active)existing=true;
    for(size_t n=0;n<pci_device_count();n++) {
        const struct pci_device *dev=pci_device_at(n);
        if(!supported(dev))continue;
        unsigned i=0;
        while(i<NET_MAX_INTERFACES && (cards[i].active || cards[i].quarantined))i++;
        if(i==NET_MAX_INTERFACES)break;
        active_card=&cards[i];card=(struct nic){0};
        err=attach(dev,ticks);
        if(!err)added++;
    }
    active_card=saved;
    return added?0:existing && err==-K_ENXIO?-K_EBUSY:err;
}
