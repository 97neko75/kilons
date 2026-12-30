#include <kilons/net.h>
#include <kilons/memory.h>
#include <kilons/kerrno.h>

/* Intel 82540EM legacy descriptors, PCI I/O BAR register window. This driver
 * polls the rings and does not require an interrupt route or an MMIO map.
 * DMA is coherent on the supported AMD64 target, without an IOMMU. */
#define PCI_ADDR 0xcf8U
#define PCI_DATA 0xcfcU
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
    uint16_t io;
    uint32_t pci;
    uint16_t command;
    uint64_t rx_ring_phys,tx_ring_phys,rx_phys[RX_COUNT],tx_phys[TX_COUNT];
    volatile struct rx_desc *rx;
    volatile struct tx_desc *tx;
    uint8_t *rx_buf[RX_COUNT],*tx_buf[TX_COUNT];
    unsigned rx_next,tx_next,tx_clean,tx_used;
    bool active,discard;
};
static struct nic card;
#ifdef KILONS_E1000_TEST
extern uint32_t e1000_test_in32(uint16_t port);
extern void e1000_test_out32(uint16_t port,uint32_t value);
#define port_in e1000_test_in32
#define port_out e1000_test_out32
#else
static uint32_t port_in(uint16_t port) {
    uint32_t v;__asm__ volatile("inl %1,%0":"=a"(v):"Nd"(port));return v;
}
static void port_out(uint16_t port,uint32_t v) {
    __asm__ volatile("outl %0,%1"::"a"(v),"Nd"(port):"memory");
}
#endif
static void barrier(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static void zero_page(void *ptr) {
    uint8_t *p=ptr;for(unsigned i=0;i<PAGE_SIZE;i++)p[i]=0;
}
static uint32_t pci_read(uint32_t bdf,unsigned reg) {
    port_out(PCI_ADDR,0x80000000U|bdf|(reg&0xfcU));return port_in(PCI_DATA);
}
static void pci_command(uint32_t bdf,uint16_t command) {
    /* Write zero to the W1C status half of the command/status register. */
    port_out(PCI_ADDR,0x80000000U|bdf|4U);port_out(PCI_DATA,command);
}
static uint32_t reg_read(unsigned reg) {
    port_out(card.io,reg);return port_in((uint16_t)(card.io+4));
}
static void reg_write(unsigned reg,uint32_t value) {
    port_out(card.io,reg);port_out((uint16_t)(card.io+4),value);
}
static bool discover(void) {
    for(unsigned bus=0;bus<256;bus++)for(unsigned dev=0;dev<32;dev++) {
        uint32_t bdf=(bus<<16)|(dev<<11);
        uint32_t id=pci_read(bdf,0);
        if((id&0xffffU)==0xffffU)continue;
        unsigned functions=(pci_read(bdf,0x0c)&0x00800000U)?8:1;
        for(unsigned fn=0;fn<functions;fn++) {
            uint32_t f=bdf|(fn<<8);
            if(pci_read(f,0)!=(E1000_DEVICE<<16|E1000_VENDOR))continue;
            if((pci_read(f,8)>>16)!=0x0200U)continue;
            for(unsigned bar=0;bar<6;bar++) {
                uint32_t value=pci_read(f,0x10+bar*4);
                if(value&1U) {
                    uint32_t base=value&~3U;
                    if(!base || base>0xfff8U)continue;
                    card.io=(uint16_t)base;card.pci=f;
                    card.command=(uint16_t)pci_read(f,4);return true;
                }
                /* A 64-bit memory BAR occupies the following slot. */
                if((value&7U)==4U)bar++;
            }
        }
    }
    return false;
}
static void reclaim_tx(void) {
    while(card.tx_used && (card.tx[card.tx_clean].status&TX_DD)) {
        card.tx_clean=(card.tx_clean+1)%TX_COUNT;card.tx_used--;
    }
}
static int transmit(void *ctx,const uint8_t *frame,size_t length) {
    (void)ctx;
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
static void poll(void *ctx) {
    (void)ctx;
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
int e1000_init(uint64_t ticks) {
    if(card.active)return -K_EBUSY;
    if(!discover())return -K_ENXIO;
    pci_command(card.pci,(uint16_t)(card.command|0x0405U));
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
    if(net_init(&dev,ticks)<0)goto fail;
    net_dhcp_start();return 0;
fail:
    card.active=false;
    reg_write(REG_RCTL,0);reg_write(REG_TCTL,0);
    /* Disable DMA before releasing any allocated pages. */
    pci_command(card.pci,(uint16_t)(card.command&~4U));
    free_pages();return -K_EIO;
}
