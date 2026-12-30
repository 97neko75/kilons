#include <kilons/net.h>
#include <kilons/memory.h>
#include <kilons/kerrno.h>

/* AMD PCnet PCI, 32-bit software style 2. Polling keeps the driver independent
 * of interrupt routing. The controller requires 32-bit DMA addresses. */
#define PCI_ADDR 0xcf8U
#define PCI_DATA 0xcfcU
#define RX_COUNT 32U
#define TX_COUNT 16U
#define OWN 0x80000000U
#define ERR 0x40000000U
#define STP 0x02000000U
#define ENP 0x01000000U
#define BUFFER_SIZE 2048U
struct descriptor {
    uint32_t address,status,detail,reserved;
} __attribute__((packed));
struct init_block {
    uint16_t mode,ring_lengths;
    uint8_t mac[6],reserved[2];
    uint32_t filter[2],rx_ring,tx_ring;
} __attribute__((packed));
_Static_assert(sizeof(struct descriptor)==16 && sizeof(struct init_block)==28,"PCnet style 2 layout");
static struct {
    uint16_t io,command;
    uint32_t pci;
    uint64_t init_phys,rx_phys,tx_phys,rx_buf_phys[RX_COUNT],tx_buf_phys[TX_COUNT];
    volatile struct descriptor *rx,*tx;
    uint8_t *rx_buf[RX_COUNT],*tx_buf[TX_COUNT];
    unsigned rx_next,tx_next;
    bool active,discard;
} card;
#ifdef KILONS_PCNET_TEST
extern uint32_t pcnet_test_in32(uint16_t);
extern uint16_t pcnet_test_in16(uint16_t);
extern void pcnet_test_out32(uint16_t,uint32_t);
#define port_in pcnet_test_in32
#define port_in16 pcnet_test_in16
#define port_out pcnet_test_out32
#else
static uint32_t port_in(uint16_t p) {
    uint32_t v;__asm__ volatile("inl %1,%0":"=a"(v):"Nd"(p));return v;
}
static uint16_t port_in16(uint16_t p) {
    uint16_t v;__asm__ volatile("inw %1,%0":"=a"(v):"Nd"(p));return v;
}
static void port_out(uint16_t p,uint32_t v) {
    __asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p):"memory");
}
#endif
static void barrier(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static uint32_t pci_read(uint32_t bdf,unsigned reg) {
    port_out(PCI_ADDR,0x80000000U|bdf|(reg&0xfcU));return port_in(PCI_DATA);
}
static void pci_command(uint16_t command) {
    port_out(PCI_ADDR,0x80000000U|card.pci|4U);port_out(PCI_DATA,command);
}
static uint32_t csr_read(unsigned reg) {
    port_out((uint16_t)(card.io+0x14),reg);return port_in((uint16_t)(card.io+0x10))&0xffffU;
}
static void csr_write(unsigned reg,uint32_t v) {
    port_out((uint16_t)(card.io+0x14),reg);port_out((uint16_t)(card.io+0x10),v);
}
static void bcr_write(unsigned reg,uint32_t v) {
    port_out((uint16_t)(card.io+0x14),reg);port_out((uint16_t)(card.io+0x1c),v);
}
static bool discover(void) {
    for(unsigned bus=0;bus<256;bus++)for(unsigned dev=0;dev<32;dev++) {
        uint32_t bdf=(bus<<16)|(dev<<11);
        if((pci_read(bdf,0)&0xffffU)==0xffffU)continue;
        unsigned functions=(pci_read(bdf,0x0c)&0x00800000U)?8:1;
        for(unsigned fn=0;fn<functions;fn++) {
            uint32_t f=bdf|(fn<<8);
            if(pci_read(f,0)!=0x20001022U || (pci_read(f,8)>>16)!=0x0200U)continue;
            for(unsigned bar=0;bar<6;bar++) {
                uint32_t v=pci_read(f,0x10+4*bar);
                if((v&1U) && (v&~3U) && (v&~3U)<=0xffe0U) {
                    card.io=(uint16_t)(v&~3U);card.pci=f;
                    card.command=(uint16_t)pci_read(f,4);return true;
                }
                if((v&7U)==4U)bar++;
            }
        }
    }
    return false;
}
static void release_pages(void) {
    for(unsigned i=0;i<RX_COUNT;i++)if(card.rx_buf_phys[i]) {
        (void)page_free(card.rx_buf_phys[i]);card.rx_buf_phys[i]=0;
    }
    for(unsigned i=0;i<TX_COUNT;i++)if(card.tx_buf_phys[i]) {
        (void)page_free(card.tx_buf_phys[i]);card.tx_buf_phys[i]=0;
    }
    if(card.init_phys){(void)page_free(card.init_phys);card.init_phys=0;}
    if(card.rx_phys){(void)page_free(card.rx_phys);card.rx_phys=0;}
    if(card.tx_phys){(void)page_free(card.tx_phys);card.tx_phys=0;}
}
static void *alloc_dma(uint64_t *phys) {
    *phys=page_alloc();
    if(!*phys || *phys>UINT32_MAX-(PAGE_SIZE-1))return NULL;
    uint8_t *p=memory_phys_ptr(*phys);
    if(p)for(unsigned i=0;i<PAGE_SIZE;i++)p[i]=0;
    return p;
}
static uint32_t buffer_count(unsigned n) {return 0xf000U|((-n)&0xfffU);}
static bool allocate_pages(const uint8_t mac[6]) {
    struct init_block *init=alloc_dma(&card.init_phys);
    card.rx=alloc_dma(&card.rx_phys);card.tx=alloc_dma(&card.tx_phys);
    if(!init || !card.rx || !card.tx)return false;
    for(unsigned i=0;i<RX_COUNT;i++) {
        card.rx_buf[i]=alloc_dma(&card.rx_buf_phys[i]);if(!card.rx_buf[i])return false;
        card.rx[i].address=(uint32_t)card.rx_buf_phys[i];
        card.rx[i].status=OWN|buffer_count(BUFFER_SIZE);
    }
    for(unsigned i=0;i<TX_COUNT;i++) {
        card.tx_buf[i]=alloc_dma(&card.tx_buf_phys[i]);if(!card.tx_buf[i])return false;
        card.tx[i].address=(uint32_t)card.tx_buf_phys[i];
        card.tx[i].status=buffer_count(BUFFER_SIZE);
    }
    /* RLEN=5 and TLEN=4 are base-2 ring size exponents. */
    init->ring_lengths=0x4050;
    for(unsigned i=0;i<6;i++)init->mac[i]=mac[i];
    init->filter[0]=init->filter[1]=UINT32_MAX;
    init->rx_ring=(uint32_t)card.rx_phys;init->tx_ring=(uint32_t)card.tx_phys;
    return true;
}
static int transmit(void *ctx,const uint8_t *frame,size_t n) {
    (void)ctx;
    if(!card.active)return -K_EIO;
    if(!frame || n<14 || n>NET_FRAME_MAX)return -K_EINVAL;
    unsigned i=card.tx_next;volatile struct descriptor *d=&card.tx[i];
    if(d->status&OWN)return -K_EAGAIN;
    barrier();
    for(size_t j=0;j<n;j++)card.tx_buf[i][j]=frame[j];
    d->detail=0;d->reserved=0;barrier();
    d->status=OWN|STP|ENP|buffer_count((unsigned)n);barrier();
    card.tx_next=(i+1)%TX_COUNT;
    csr_write(0,0x0008); /* TDMD */
    return 0;
}
static void poll(void *ctx) {
    (void)ctx;
    if(!card.active)return;
    for(unsigned count=0;count<RX_COUNT;count++) {
        unsigned i=card.rx_next;volatile struct descriptor *d=&card.rx[i];
        uint32_t status=d->status;if(status&OWN)break;
        barrier();
        unsigned length=d->detail&0xfffU;
        if(!card.discard && !(status&ERR) && (status&(STP|ENP))==(STP|ENP) &&
           length>=18 && length<=NET_FRAME_MAX+4U)net_receive(card.rx_buf[i],length-4);
        card.discard=!(status&ENP);
        d->detail=0;d->reserved=0;barrier();
        d->status=OWN|buffer_count(BUFFER_SIZE);barrier();
        card.rx_next=(i+1)%RX_COUNT;
    }
}
int pcnet_init(uint64_t ticks) {
    if(card.active)return -K_EBUSY;
    if(!discover())return -K_ENXIO;
    pci_command((uint16_t)(card.command|0x0405U));
    /* Reset in the power-on word mode, then enter dword I/O mode. */
    (void)port_in16((uint16_t)(card.io+0x14));
    port_out((uint16_t)(card.io+0x10),0);
    csr_write(0,0x0004); /* STOP */
    bcr_write(20,0x0102); /* 32-bit software style 2 */
    if((csr_read(0)&0x0004)==0)goto fail;
    uint32_t lo=port_in(card.io),hi=port_in((uint16_t)(card.io+4));
    struct net_device dev={.transmit=transmit,.poll=poll,.context=&card};
    for(unsigned i=0;i<4;i++)dev.mac[i]=(uint8_t)(lo>>(8*i));
    dev.mac[4]=(uint8_t)hi;dev.mac[5]=(uint8_t)(hi>>8);
    bool nonzero=false;for(unsigned i=0;i<6;i++)if(dev.mac[i])nonzero=true;
    if(!nonzero || (dev.mac[0]&1U) || !allocate_pages(dev.mac))goto fail;
    csr_write(4,csr_read(4)|0x0800U); /* automatic transmit padding */
    csr_write(1,(uint32_t)card.init_phys&0xffffU);
    csr_write(2,(uint32_t)(card.init_phys>>16));
    barrier();csr_write(0,0x0001); /* INIT */
    unsigned wait;
    for(wait=0;wait<1000000;wait++)if(csr_read(0)&0x0100U)break;
    if(wait==1000000)goto fail;
    csr_write(0,0x0102); /* acknowledge IDON and START, interrupts masked */
    for(wait=0;wait<100000;wait++)if((csr_read(0)&0x0030U)==0x0030U)break;
    if(wait==100000)goto fail;
    card.rx_next=card.tx_next=0;card.discard=false;card.active=true;
    if(net_init(&dev,ticks)<0)goto fail;
    net_dhcp_start();return 0;
fail:
    card.active=false;csr_write(0,0x0004);
    pci_command((uint16_t)(card.command&~4U));release_pages();return -K_EIO;
}
