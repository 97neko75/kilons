#include <kilons/usb_hcd.h>
#include <kilons/memory.h>
#include <kilons/vm.h>
#include <kilons/interrupt.h>
#include <kilons/kerrno.h>

/* Polling xHCI for directly attached devices. DMA is coherent on AMD64.
 * All buffers given to the controller are private, page-aligned allocations. */
#ifndef XHCI_POLL_LIMIT
#define XHCI_POLL_LIMIT 1000000000U
#endif
#define HC_COUNT 2U
#define HC_SLOTS 8U
#define HC_PORTS 255U
#define PAGE 4096U
#define TRBS 256U
#define LINK (TRBS-1U)
#define MAX_MAP 0x10000U
#define TIMEOUT 110
#define CANCELLED 125
#define NO_DEVICE 19
#define BIT(n) (1U<<(n))
#define CMD_RUN BIT(0)
#define CMD_RESET BIT(1)
#define ST_HALT BIT(0)
#define ST_FATAL (BIT(2) | BIT(12))
#define ST_NOT_READY BIT(11)
#define PORT_BASE 0x400U
#define PORT_CONNECTED BIT(0)
#define PORT_ENABLED BIT(1)
#define PORT_RESET BIT(4)
#define PORT_POWER BIT(9)
#define PORT_CHANGE (0x7fU<<17)
#define PORT_WARM_RESET BIT(31)
#define PORT_RW (PORT_POWER | (3U<<14) | (7U<<25))
#define TR_CYCLE BIT(0)
#define TR_ISP BIT(2)
#define TR_IOC BIT(5)
#define TR_IDT BIT(6)
#define TR_TYPE(n) ((uint32_t)(n)<<10)
#define TR_KIND(v) (((v)>>10)&63U)
#define TR_NORMAL 1U
#define TR_SETUP 2U
#define TR_DATA 3U
#define TR_STATUS 4U
#define TR_LINK 6U
#define CMD_ENABLE 9U
#define CMD_DISABLE 10U
#define CMD_ADDRESS 11U
#define CMD_CONFIGURE 12U
#define CMD_EVALUATE 13U
#define CMD_STOP 15U
#define CMD_DEQUEUE 16U
#define EVT_TRANSFER 32U
#define EVT_COMMAND 33U
#define EVT_PORT 34U
#define CC_SUCCESS 1U
#define CC_SHORT 13U

#ifdef KILONS_XHCI_TEST
extern uint32_t xhci_test_read32(volatile uint32_t *);
extern void xhci_test_write32(volatile uint32_t *,uint32_t);
#define io_read xhci_test_read32
#define io_write xhci_test_write32
#else
static uint32_t io_read(volatile uint32_t *p) {return *p;}
static void io_write(volatile uint32_t *p,uint32_t v) {*p=v;}
#endif
static void barrier(void) {__atomic_thread_fence(__ATOMIC_SEQ_CST);}
static void pause_cpu(void) {__asm__ volatile("pause" ::: "memory");}
static void zero(void *p,size_t n) {uint8_t *d=p;while(n--)*d++=0;}
static void copy(void *p,const void *q,size_t n) {
    uint8_t *d=p;const uint8_t *s=q;while(n--)*d++=*s++;
}
static uint32_t rd(volatile uint32_t *p,unsigned off) {return io_read(p+off/4);}
static void wr(volatile uint32_t *p,unsigned off,uint32_t v) {io_write(p+off/4,v);}
static void wr64(volatile uint32_t *p,unsigned off,uint64_t v) {
    wr(p,off,(uint32_t)v);wr(p,off+4,(uint32_t)(v>>32));
}
struct dma_page {uint64_t phys;void *ptr;};
struct trb {volatile uint32_t a,b,c,d;};
struct ring {struct dma_page page;unsigned index,cycle;};
enum pending_kind {P_NONE,P_CONTROL,P_INTERRUPT,P_BULK};
struct endpoint {
    struct ring ring;
    struct dma_page data;
    enum pending_kind kind;
    bool done,short_seen,failed;
    int status;
    size_t length,actual;
    uint64_t first,last;
    void *buffer,*context;
    usb_hcd_complete_fn complete;
};
struct usb_hcd_device {
    struct usb_hcd *hc;
    unsigned slot,port,speed_id,entries;
    uint32_t route;
    unsigned depth,tt_slot,tt_port,hub_ports,think_time;
    bool hub,multi_tt;
    enum usb_speed speed;
    bool used,addressed,closing;
    struct dma_page input,output;
    struct endpoint ep[32]; /* DCI 1 is EP0, DCI 2*n+1 is endpoint n IN */
};
struct port_info {uint8_t protocol,slot_type;uint8_t speed[16];uint32_t changes;};
struct usb_hcd {
    bool used,running,poisoned,wide,closing,command_wait,command_done;
    unsigned slots,ports,context_size;
    uint16_t old_pci;
    struct pci_address pci;
    volatile uint32_t *base,*op,*db,*rt;
    size_t map_size;
    struct dma_page dcbaa,erst,events,scratch_array,scratch[64];
    unsigned scratch_count,event_index,event_cycle;
    struct ring commands;
    uint64_t command_ptr;
    unsigned command_code,command_slot;
    struct port_info port[HC_PORTS+1];
    struct usb_hcd_device devices[HC_SLOTS];
};
static struct usb_hcd controllers[HC_COUNT];

static bool alloc_page(struct usb_hcd *h,struct dma_page *p) {
    uint64_t a=h->wide?page_alloc():page_alloc_below(UINT64_C(1)<<32);
    if(!a || (a&(PAGE-1)) || (!h->wide && a>UINT32_MAX)) {
        if(a)(void)page_free(a);
        return false;
    }
    void *v=memory_phys_ptr(a);
    if(!v) {(void)page_free(a);return false;}
    p->phys=a;p->ptr=v;zero(v,PAGE);return true;
}
static void free_page(struct dma_page *p) {
    if(p->phys)(void)page_free(p->phys);
    p->phys=0;p->ptr=NULL;
}
static bool init_ring(struct usb_hcd *h,struct ring *r) {
    if(!alloc_page(h,&r->page))return false;
    r->index=0;r->cycle=1;
    struct trb *t=r->page.ptr;
    t[LINK].a=(uint32_t)r->page.phys;t[LINK].b=(uint32_t)(r->page.phys>>32);
    t[LINK].d=TR_TYPE(TR_LINK)|BIT(1); /* toggle cycle on wrap */
    return true;
}
/* At most one TD is outstanding on each ring. Publish the first TRB last. */
static uint64_t ring_put(struct ring *r,uint32_t a,uint32_t b,uint32_t c,uint32_t d,
                         bool defer,uint32_t *saved_cycle) {
    struct trb *t=r->page.ptr;
    if(r->index==LINK) {
        barrier();t[LINK].d=TR_TYPE(TR_LINK)|BIT(1)|r->cycle;barrier();
        r->index=0;r->cycle^=1;
    }
    unsigned i=r->index++;
    t[i].a=a;t[i].b=b;t[i].c=c;
    if(defer) {*saved_cycle=r->cycle;t[i].d=d|(r->cycle^1U);}
    else {barrier();t[i].d=d|r->cycle;}
    return r->page.phys+(uint64_t)i*16;
}
static void publish_first(struct ring *r,uint64_t addr,uint32_t cycle) {
    struct trb *t=(struct trb *)r->page.ptr+(unsigned)((addr-r->page.phys)/16);
    barrier();t->d=(t->d&~TR_CYCLE)|cycle;barrier();
}
static uint64_t ring_dequeue(struct ring *r) {
    /* Set TR Dequeue Pointer to a transfer TRB, skipping any link. */
    if(r->index==LINK) {
        struct trb *t=r->page.ptr;
        barrier();t[LINK].d=TR_TYPE(TR_LINK)|BIT(1)|r->cycle;barrier();
        r->index=0;r->cycle^=1;
    }
    return r->page.phys+(uint64_t)r->index*16+r->cycle;
}
static bool wait_reg(struct usb_hcd *h,volatile uint32_t *p,unsigned off,
                     uint32_t mask,uint32_t value) {
    uint64_t start=interrupt_ticks();
    for(unsigned i=0;i<XHCI_POLL_LIMIT;i++) {
        uint32_t v=rd(p,off);
        if(v==UINT32_MAX || (p==h->op && off==4 && (v&ST_FATAL) &&
           !(mask==ST_HALT && value==ST_HALT) && !(mask==ST_NOT_READY && value==0)))return false;
        if((v&mask)==value)return true;
        if(!(i&255U)) {
            interrupt_poll_timer();
            if(interrupt_ticks()-start>=100)return false;
        }
        pause_cpu();
    }
    return false;
}
static bool halt(struct usb_hcd *h) {
    uint32_t cmd=rd(h->op,0);
    if(cmd==UINT32_MAX)return false;
    wr(h->op,0,cmd&~CMD_RUN);
    if(!wait_reg(h,h->op,4,ST_HALT,ST_HALT))return false;
    h->running=false;return true;
}
static void poison(struct usb_hcd *h) {
    h->poisoned=true;
    /* Keep DMA pages pinned until a successful halt in shutdown. */
}
static volatile uint32_t *port_reg(struct usb_hcd *h,unsigned port) {
    return h->op+(PORT_BASE+(port-1)*16)/4;
}
static enum usb_speed standard_speed(unsigned id) {
    switch(id) {
    case 1:return USB_SPEED_FULL;
    case 2:return USB_SPEED_LOW;
    case 3:return USB_SPEED_HIGH;
    case 4:return USB_SPEED_SUPER;
    case 5:return USB_SPEED_SUPER_PLUS;
    default:return USB_SPEED_UNKNOWN;
    }
}
static enum usb_speed port_speed(struct usb_hcd *h,unsigned port,uint32_t reg) {
    unsigned id=(reg>>10)&15U;
    return (enum usb_speed)h->port[port].speed[id];
}
static bool capabilities(struct usb_hcd *h,unsigned ext) {
    unsigned hops=0;
    while(ext) {
        if(ext>h->map_size-16 || ++hops>64)return false;
        uint32_t v=rd(h->base,ext);
        if(v==UINT32_MAX)return false;
        unsigned id=v&255U,next=(v>>8)&255U;
        if(id==1) {
            /* Request OS ownership before touching the controller. */
            wr(h->base,ext,v|BIT(24));
            if(!wait_reg(h,h->base,ext,BIT(16),0))return false;
            wr(h->base,ext+4,0); /* disable legacy SMI enables, leave W1C clear */
        } else if(id==2) {
            uint32_t ports=rd(h->base,ext+8),slot=rd(h->base,ext+12);
            unsigned first=ports&255U,count=(ports>>8)&255U,psi=ports>>28;
            unsigned major=v>>24;
            if(!first || !count || first+count-1>h->ports ||
               ext+16U+psi*4U>h->map_size)return false;
            for(unsigned p=first;p<first+count;p++) {
                struct port_info *pi=&h->port[p];
                if(pi->protocol)return false;
                pi->protocol=(uint8_t)major;pi->slot_type=slot&31U;
                if(!psi) {
                    if(major==2)for(unsigned s=1;s<=3;s++)pi->speed[s]=standard_speed(s);
                    if(major>=3) {pi->speed[4]=USB_SPEED_SUPER;pi->speed[5]=USB_SPEED_SUPER_PLUS;}
                }
                for(unsigned j=0;j<psi;j++) {
                    uint32_t x=rd(h->base,ext+16+j*4);
                    unsigned sid=x&15U,exp=(x>>4)&3U,mant=x>>16;
                    /* PSI exponent is in powers of 1000 bits/s. */
                    enum usb_speed speed=USB_SPEED_UNKNOWN;
                    if(exp==2) {
                        if(mant==12)speed=USB_SPEED_FULL;
                        else if(mant==480)speed=USB_SPEED_HIGH;
                    } else if(exp==1 && mant==1500)speed=USB_SPEED_LOW;
                    else if(exp==3 && mant>=5)
                        speed=mant==5?USB_SPEED_SUPER:USB_SPEED_SUPER_PLUS;
                    if(sid)pi->speed[sid]=(uint8_t)speed;
                }
            }
        }
        if(!next)break;
        if(ext+next*4U<=ext)return false;
        ext+=next*4U;
    }
    /* Controllers without Supported Protocol capabilities use the standard IDs. */
    for(unsigned p=1;p<=h->ports;p++)if(!h->port[p].protocol)
        for(unsigned s=1;s<=5;s++)h->port[p].speed[s]=standard_speed(s);
    return true;
}
static void context_word(struct dma_page *p,unsigned size,unsigned ctx,unsigned word,uint32_t v) {
    ((uint32_t *)p->ptr)[ctx*(size/4)+word]=v;
}
static uint32_t get_context(struct dma_page *p,unsigned size,unsigned ctx,unsigned word) {
    return ((volatile uint32_t *)p->ptr)[ctx*(size/4)+word];
}
static void input_clear(struct usb_hcd_device *d,uint32_t add) {
    zero(d->input.ptr,PAGE);
    context_word(&d->input,d->hc->context_size,0,1,add);
}
static void slot_context(struct usb_hcd_device *d,unsigned entries) {
    unsigned s=d->hc->context_size;
    context_word(&d->input,s,1,0,d->route|(d->speed_id<<20)|(entries<<27)|
                 (d->hub?BIT(26):0)|(d->multi_tt?BIT(25):0));
    context_word(&d->input,s,1,1,(d->port<<16)|(d->hub_ports<<24));
    context_word(&d->input,s,1,2,d->tt_slot|(d->tt_port<<8)|(d->think_time<<16));
}
static void endpoint_context(struct usb_hcd_device *d,unsigned dci,unsigned type,
                             unsigned packet,unsigned interval,unsigned burst,
                             unsigned payload) {
    unsigned s=d->hc->context_size,c=dci+1;
    struct endpoint *e=&d->ep[dci];
    context_word(&d->input,s,c,0,interval<<16);
    context_word(&d->input,s,c,1,(3U<<1)|(type<<3)|(burst<<8)|(packet<<16));
    context_word(&d->input,s,c,2,(uint32_t)e->ring.page.phys|1U);
    context_word(&d->input,s,c,3,(uint32_t)(e->ring.page.phys>>32));
    context_word(&d->input,s,c,4,(type==4?8U:packet)|(payload<<16));
}

static void capture_port(struct usb_hcd *h,unsigned port,bool acknowledge) {
    volatile uint32_t *p=port_reg(h,port);
    uint32_t v=rd(p,0);
    if(v==UINT32_MAX)return;
    h->port[port].changes|=v&PORT_CHANGE;
    if(acknowledge && (v&PORT_CHANGE))wr(p,0,(v&PORT_RW)|(v&PORT_CHANGE));
}
static void transfer_event(struct usb_hcd *h,uint32_t a,uint32_t b,uint32_t c,uint32_t v) {
    unsigned slot=v>>24,dci=(v>>16)&31U,cc=c>>24;
    if(!slot || slot>h->slots || !dci)return;
    struct usb_hcd_device *d=&h->devices[slot-1];
    if(!d->used)return;
    struct endpoint *e=&d->ep[dci];
    uint64_t ptr=((uint64_t)b<<32|a)&~UINT64_C(15);
    if(e->kind==P_NONE || e->done || (v&BIT(2)))return;
    if(ptr<e->first || ptr>e->last || (ptr&15U)) {
        /* A control TD can wrap at the link. */
        if(e->kind!=P_CONTROL || ptr<e->ring.page.phys ||
           ptr>=e->ring.page.phys+LINK*16U)return;
        unsigned first=(unsigned)((e->first-e->ring.page.phys)/16);
        unsigned last=(unsigned)((e->last-e->ring.page.phys)/16);
        unsigned pos=(unsigned)((ptr-e->ring.page.phys)/16);
        if(first<=last || (pos<first && pos>last))return;
    }
    size_t residual=c&0xffffffU;
    if(cc==CC_SHORT && e->kind==P_CONTROL && ptr!=e->last) {
        if(residual>e->length) {e->status=-K_EIO;e->done=true;e->failed=true;}
        else {e->actual=e->length-residual;e->short_seen=true;}
        return;
    }
    if(cc==CC_SUCCESS || cc==CC_SHORT) {
        if(e->kind==P_CONTROL && ptr!=e->last)return;
        if(e->short_seen && e->kind==P_CONTROL) { /* retain data-stage length */ }
        else if(residual<=e->length)e->actual=e->length-residual;
        else {e->status=-K_EIO;e->failed=true;}
    } else {
        e->status=-K_EIO;e->failed=true;
    }
    e->done=true;
}
static void pump_events(struct usb_hcd *h) {
    if(!h->events.ptr)return;
    struct trb *events=h->events.ptr;
    unsigned count=0;
    while(count<TRBS) {
        struct trb *t=&events[h->event_index];
        uint32_t v=t->d;
        if((v&TR_CYCLE)!=h->event_cycle)break;
        barrier();
        uint32_t a=t->a,b=t->b,c=t->c;
        switch(TR_KIND(v)) {
        case EVT_COMMAND:
            if(h->command_wait && (((uint64_t)b<<32|a)&~UINT64_C(15))==h->command_ptr) {
                h->command_code=c>>24;h->command_slot=v>>24;h->command_done=true;
            }
            break;
        case EVT_TRANSFER:transfer_event(h,a,b,c,v);break;
        case EVT_PORT: {
            unsigned port=(a>>24)&255U;
            if(port && port<=h->ports)capture_port(h,port,false);
            break;
        }
        default:break;
        }
        count++;
        if(++h->event_index==TRBS) {h->event_index=0;h->event_cycle^=1;}
    }
    if(count) {
        barrier();
        wr64(h->rt,0x38,h->events.phys+(uint64_t)h->event_index*16U+BIT(3));
    }
}
static bool expired(uint64_t start,uint32_t ms,unsigned iteration) {
    if(iteration>=XHCI_POLL_LIMIT)return true;
    if(!(iteration&255U)) {
        interrupt_poll_timer();
        return interrupt_ticks()-start>=((uint64_t)ms+9U)/10U;
    }
    return false;
}
static int command(struct usb_hcd *h,unsigned type,uint64_t param,unsigned slot,
                   unsigned dci,unsigned extra,unsigned *result_slot) {
    if(!h->running || h->poisoned || h->command_wait)return -K_EIO;
    uint32_t ctl=TR_TYPE(type)|(slot<<24)|(dci<<16)|extra;
    h->command_done=false;h->command_wait=true;
    h->command_ptr=ring_put(&h->commands,(uint32_t)param,(uint32_t)(param>>32),0,ctl,false,NULL);
    barrier();wr(h->db,0,0);
    uint64_t start=interrupt_ticks();
    for(unsigned i=0;;i++) {
        pump_events(h);
        if(h->command_done)break;
        if(expired(start,1000,i) || (!(i&255U) && (rd(h->op,4)&ST_FATAL))) {
            h->command_wait=false;poison(h);return -TIMEOUT;
        }
        pause_cpu();
    }
    h->command_wait=false;
    if(result_slot)*result_slot=h->command_slot;
    return h->command_code==CC_SUCCESS?0:-K_EIO;
}
static void free_endpoint(struct endpoint *e) {
    free_page(&e->ring.page);free_page(&e->data);zero(e,sizeof *e);
}
static void free_device(struct usb_hcd_device *d) {
    for(unsigned i=1;i<32;i++)free_endpoint(&d->ep[i]);
    free_page(&d->input);free_page(&d->output);zero(d,sizeof *d);
}
static void free_controller(struct usb_hcd *h) {
    for(unsigned i=0;i<HC_SLOTS;i++)free_device(&h->devices[i]);
    free_page(&h->commands.page);free_page(&h->events);free_page(&h->erst);
    free_page(&h->dcbaa);free_page(&h->scratch_array);
    for(unsigned i=0;i<h->scratch_count;i++)free_page(&h->scratch[i]);
}
static void release_controller(struct usb_hcd *h) {
    free_controller(h);
    if(h->base)(void)vm_iounmap((void *)h->base,h->map_size);
    pci_write16(h->pci,4,h->old_pci);
    zero(h,sizeof *h);
}
static size_t max_size(size_t a,size_t b) {return a>b?a:b;}
int xhci_init(const struct pci_device *pci,struct usb_hcd **out) {
    if(!out)return -K_EINVAL;
    *out=NULL;
    if(!pci || pci->class_code!=0x0c || pci->subclass!=3 || pci->interface!=0x30)
        return -K_EINVAL;
    struct pci_bar bar=pci_get_bar(pci,0);
    if((bar.kind!=PCI_BAR_MEM32 && bar.kind!=PCI_BAR_MEM64) || !bar.address ||
       (bar.address&4095U) || bar.address>UINT64_MAX-MAX_MAP)return -K_EINVAL;
    struct usb_hcd *h=NULL;
    for(unsigned i=0;i<HC_COUNT;i++)if(!controllers[i].used) {h=&controllers[i];break;}
    if(!h)return -K_ENOSPC;
    zero(h,sizeof *h);h->used=true;h->pci=pci->address;
    h->old_pci=pci_read16(pci->address,4);
    if(h->old_pci==UINT16_MAX || !pci_enable(pci,PCI_COMMAND_MEMORY|PCI_COMMAND_BUS_MASTER)) {
        if(h->old_pci!=UINT16_MAX)pci_write16(h->pci,4,h->old_pci);
        zero(h,sizeof *h);return -K_EIO;
    }
    void *cap=vm_ioremap(bar.address,0x20);
    if(!cap) {release_controller(h);return -K_EIO;}
    volatile uint32_t *c=cap;
    uint32_t cap0=rd(c,0),hcs1=rd(c,4),hcs2=rd(c,8),hcc=rd(c,0x10);
    unsigned caplen=cap0&255U,slots=hcs1&255U,ports=hcs1>>24;
    unsigned dboff=rd(c,0x14)&~3U,rtsoff=rd(c,0x18)&~31U;
    unsigned ext=((hcc>>16)&0xffffU)*4U;
    bool unmapped=vm_iounmap(cap,0x20);
    if(!unmapped || caplen<0x20 || caplen>0x80 || !slots || !ports ||
       cap0==UINT32_MAX || hcc==UINT32_MAX || !dboff || !rtsoff) {
        release_controller(h);return -K_EIO;
    }
    h->slots=slots<HC_SLOTS?slots:HC_SLOTS;h->ports=ports;
    h->wide=(hcc&1U)!=0;h->context_size=(hcc&BIT(2))?64U:32U;
    size_t len=max_size(caplen+PORT_BASE+ports*16U,(size_t)dboff+(h->slots+1)*4U);
    len=max_size(len,(size_t)rtsoff+0x40U);
    if(ext)len=max_size(len,(size_t)ext+0x400U);
    if(len>MAX_MAP) {release_controller(h);return -K_ENOTSUP;}
    h->map_size=len;h->base=vm_ioremap(bar.address,len);
    if(!h->base) {release_controller(h);return -K_EIO;}
    h->op=h->base+caplen/4;h->db=h->base+dboff/4;h->rt=h->base+rtsoff/4;
    if(!capabilities(h,ext)) {release_controller(h);return -K_ENOTSUP;}
    if(!wait_reg(h,h->op,4,ST_NOT_READY,0) || !halt(h)) {release_controller(h);return -K_EIO;}
    uint32_t cmd=rd(h->op,0);
    wr(h->op,0,cmd|CMD_RESET);
    if(!wait_reg(h,h->op,0,CMD_RESET,0) ||
       !wait_reg(h,h->op,4,ST_NOT_READY,0) || !(rd(h->op,8)&1U)) {
        release_controller(h);return -K_EIO;
    }
    h->scratch_count=(((hcs2>>21)&31U)<<5)|((hcs2>>27)&31U);
    if(h->scratch_count>64) {h->scratch_count=0;release_controller(h);return -K_ENOTSUP;}
    if(!alloc_page(h,&h->dcbaa) || !alloc_page(h,&h->erst) ||
       !alloc_page(h,&h->events) || !init_ring(h,&h->commands)) {
        release_controller(h);return -K_EIO;
    }
    if(h->scratch_count) {
        if(!alloc_page(h,&h->scratch_array)) {release_controller(h);return -K_EIO;}
        for(unsigned i=0;i<h->scratch_count;i++) {
            if(!alloc_page(h,&h->scratch[i])) {release_controller(h);return -K_EIO;}
            ((uint64_t *)h->scratch_array.ptr)[i]=h->scratch[i].phys;
        }
        ((uint64_t *)h->dcbaa.ptr)[0]=h->scratch_array.phys;
    }
    uint32_t *erst=h->erst.ptr;
    erst[0]=(uint32_t)h->events.phys;erst[1]=(uint32_t)(h->events.phys>>32);erst[2]=TRBS;
    h->event_cycle=1;barrier();
    wr64(h->op,0x30,h->dcbaa.phys);
    wr64(h->op,0x18,h->commands.page.phys|1U);
    wr(h->op,0x38,h->slots);
    wr(h->rt,0x28,1);wr64(h->rt,0x30,h->erst.phys);
    wr64(h->rt,0x38,h->events.phys|BIT(3));
    wr(h->rt,0x24,0);wr(h->rt,0x20,1); /* clear pending, interrupt disabled */
    barrier();h->running=true;wr(h->op,0,CMD_RUN);
    if(!wait_reg(h,h->op,4,ST_HALT,0)) {
        if(halt(h))release_controller(h);
        else {
            poison(h); /* Unresponsive hardware retains all DMA until halted. */
            *out=h;
        }
        return -K_EIO;
    }
    if(hcc&BIT(3)) { /* Per-port power switching. */
        for(unsigned p=1;p<=h->ports;p++) {
            volatile uint32_t *r=port_reg(h,p);
            uint32_t v=rd(r,0);
            if(v!=UINT32_MAX && !(v&PORT_POWER))wr(r,0,(v&PORT_RW)|PORT_POWER);
        }
    }
    *out=h;return 0;
}

unsigned usb_hcd_port_count(const struct usb_hcd *h) {return h && h->used?h->ports:0;}
int usb_hcd_port_status(struct usb_hcd *h,unsigned port,struct usb_hcd_port_status *out) {
    if(!h || !h->used || !h->running || h->poisoned || !out || !port || port>h->ports)
        return -K_EINVAL;
    capture_port(h,port,false);
    uint32_t v=rd(port_reg(h,port),0);
    if(v==UINT32_MAX)return -K_EIO;
    *out=(struct usb_hcd_port_status){.connected=(v&PORT_CONNECTED)!=0,
        .enabled=(v&PORT_ENABLED)!=0,.resetting=(v&(PORT_RESET|PORT_WARM_RESET))!=0,
        .speed=port_speed(h,port,v),.changes=h->port[port].changes};
    h->port[port].changes=0;
    return 0;
}
int usb_hcd_port_reset(struct usb_hcd *h,unsigned port) {
    if(!h || !h->running || h->poisoned || !port || port>h->ports)return -K_EINVAL;
    volatile uint32_t *p=port_reg(h,port);
    uint32_t v=rd(p,0);
    if(v==UINT32_MAX || !(v&PORT_CONNECTED))return -NO_DEVICE;
    capture_port(h,port,true);
    unsigned protocol=h->port[port].protocol;
    /* A warm reset is needed to recover an inactive or compliance SS link. */
    unsigned link=(v>>5)&15U;
    uint32_t reset=protocol>=3 && (link==6 || link==10)?PORT_WARM_RESET:PORT_RESET;
    uint32_t completion=reset==PORT_WARM_RESET?BIT(19):BIT(21);
    wr(p,0,(v&PORT_RW)|reset);
    uint64_t start=interrupt_ticks();
    for(unsigned i=0;!expired(start,1000,i);i++) {
        v=rd(p,0);
        if(v==UINT32_MAX || !(v&PORT_CONNECTED))return -NO_DEVICE;
        if(!(v&reset) && (v&PORT_ENABLED) && (v&completion)) {
            capture_port(h,port,true);return 0;
        }
        pause_cpu();
    }
    return -TIMEOUT;
}

static bool device_ok(struct usb_hcd_device *d) {
    return d && d->used && !d->closing && d->hc && d->hc->running &&
           !d->hc->poisoned && !d->hc->closing;
}
static bool endpoint_alloc(struct usb_hcd *h,struct endpoint *e) {
    if(!init_ring(h,&e->ring))return false;
    if(!alloc_page(h,&e->data)) {free_endpoint(e);return false;}
    return true;
}
static int enable_route(struct usb_hcd *h,unsigned root,unsigned speed_id,enum usb_speed speed,
                        uint32_t route,unsigned depth,unsigned tt_slot,unsigned tt_port,
                        unsigned slot_type,struct usb_hcd_device **out) {
    for(unsigned i=0;i<h->slots;i++)if(h->devices[i].used &&
        h->devices[i].port==root && h->devices[i].route==route)return -K_EBUSY;
    unsigned slot=0;
    int rc=command(h,CMD_ENABLE,0,0,0,slot_type<<16,&slot);
    if(rc)return rc;
    if(!slot || slot>h->slots || h->devices[slot-1].used) {poison(h);return -K_EIO;}
    struct usb_hcd_device *d=&h->devices[slot-1];
    d->hc=h;d->used=true;d->slot=slot;d->port=root;d->speed=speed;
    d->speed_id=speed_id;d->entries=1;d->route=route;d->depth=depth;
    d->tt_slot=tt_slot;d->tt_port=tt_port;
    if(!alloc_page(h,&d->input) || !alloc_page(h,&d->output) ||
       !endpoint_alloc(h,&d->ep[1])) {
        rc=command(h,CMD_DISABLE,0,slot,0,0,NULL);
        if(rc) {d->closing=true;poison(h);return rc;}
        free_device(d);return -K_ENOSPC;
    }
    *out=d;return 0;
}
int usb_hcd_enable_slot(struct usb_hcd *h,unsigned port,enum usb_speed speed,
                        struct usb_hcd_device **out) {
    if(!out)return -K_EINVAL;
    *out=NULL;
    if(!h || !h->running || h->poisoned || h->closing || !port || port>h->ports ||
       speed==USB_SPEED_UNKNOWN)return -K_EINVAL;
    uint32_t v=rd(port_reg(h,port),0);
    if(v==UINT32_MAX || (v&(PORT_CONNECTED|PORT_ENABLED))!=(PORT_CONNECTED|PORT_ENABLED))
        return -NO_DEVICE;
    if(port_speed(h,port,v)!=speed)return -K_EINVAL;
    for(unsigned i=0;i<h->slots;i++)if(h->devices[i].used && h->devices[i].port==port)
        return -K_EBUSY;
    return enable_route(h,port,(v>>10)&15U,speed,0,0,0,0,h->port[port].slot_type,out);
}
int usb_hcd_enable_child(struct usb_hcd_device *parent,unsigned port,enum usb_speed speed,
                         struct usb_hcd_device **out) {
    if(!out)return -K_EINVAL;
    *out=NULL;
    if(!device_ok(parent) || !parent->addressed || !parent->hub || !port ||
       port>parent->hub_ports || port>15 || parent->depth>=5 ||
       speed<USB_SPEED_LOW || speed>USB_SPEED_SUPER_PLUS)return -K_EINVAL;
    struct usb_hcd *h=parent->hc;
    unsigned sid=0;
    for(unsigned i=1;i<16;i++)if(h->port[parent->port].speed[i]==speed){sid=i;break;}
    /* USB2 devices behind a USB3 root hub use the standard USB2 IDs. */
    if(!sid) sid=speed==USB_SPEED_FULL?1:speed==USB_SPEED_LOW?2:
        speed==USB_SPEED_HIGH?3:speed==USB_SPEED_SUPER?4:5;
    unsigned tt=0,ttport=0;
    if(speed<=USB_SPEED_FULL) {
        if(parent->speed==USB_SPEED_HIGH){tt=parent->slot;ttport=port;}
        else {tt=parent->tt_slot;ttport=parent->tt_port;}
    }
    uint32_t route=parent->route|((uint32_t)port<<(4*parent->depth));
    return enable_route(h,parent->port,sid,speed,route,parent->depth+1,tt,ttport,0,out);
}
int usb_hcd_set_hub(struct usb_hcd_device *d,unsigned ports,bool multi_tt,unsigned think) {
    if(!device_ok(d) || !d->addressed || !ports || ports>15 || think>3)return -K_EINVAL;
    unsigned s=d->hc->context_size;
    d->hub=true;d->hub_ports=ports;d->multi_tt=multi_tt;d->think_time=think;
    input_clear(d,1U);
    copy((uint8_t *)d->input.ptr+s,d->output.ptr,s);
    uint32_t w0=get_context(&d->input,s,1,0),w1=get_context(&d->input,s,1,1);
    uint32_t w2=get_context(&d->input,s,1,2);
    context_word(&d->input,s,1,0,(w0&~(BIT(25)|BIT(26)))|BIT(26)|(multi_tt?BIT(25):0));
    context_word(&d->input,s,1,1,(w1&0x00ffffffU)|(ports<<24));
    context_word(&d->input,s,1,2,(w2&~(3U<<16))|(think<<16));
    context_word(&d->input,s,1,3,0);
    barrier();int rc=command(d->hc,CMD_CONFIGURE,d->input.phys,d->slot,0,0,NULL);
    if(rc){d->hub=false;d->hub_ports=0;d->multi_tt=false;d->think_time=0;}
    return rc;
}
int usb_hcd_address_device(struct usb_hcd_device *d) {
    if(!device_ok(d) || d->addressed)return -K_EINVAL;
    struct usb_hcd *h=d->hc;
    unsigned packet=d->speed==USB_SPEED_LOW || d->speed==USB_SPEED_FULL?8U:
                    d->speed==USB_SPEED_HIGH?64U:512U;
    input_clear(d,3U);slot_context(d,1);
    endpoint_context(d,1,4,packet,0,0,0);
    ((uint64_t *)h->dcbaa.ptr)[d->slot]=d->output.phys;barrier();
    int rc=command(h,CMD_ADDRESS,d->input.phys,d->slot,0,0,NULL);
    if(!rc)d->addressed=true;
    return rc;
}
int usb_hcd_update_ep0(struct usb_hcd_device *d,uint16_t packet) {
    if(!device_ok(d) || !d->addressed)return -K_EINVAL;
    if((d->speed==USB_SPEED_LOW && packet!=8) ||
       (d->speed==USB_SPEED_FULL && packet!=8 && packet!=16 && packet!=32 && packet!=64) ||
       (d->speed==USB_SPEED_HIGH && packet!=64) ||
       (d->speed>=USB_SPEED_SUPER && packet!=512))return -K_EINVAL;
    unsigned s=d->hc->context_size;
    input_clear(d,BIT(1));
    copy((uint8_t *)d->input.ptr+2*s,(uint8_t *)d->output.ptr+s,s);
    uint32_t w0=get_context(&d->input,s,2,0);
    uint32_t w1=get_context(&d->input,s,2,1);
    context_word(&d->input,s,2,0,w0&~7U);
    context_word(&d->input,s,2,1,(w1&0xffffU)|((uint32_t)packet<<16));
    barrier();return command(d->hc,CMD_EVALUATE,d->input.phys,d->slot,0,0,NULL);
}
int usb_hcd_configure_endpoint(struct usb_hcd_device *d,const struct usb_hcd_endpoint *ep) {
    if(!device_ok(d) || !d->addressed || !ep || (ep->address&0x70U) ||
       !(ep->address&15U))return -K_EINVAL;
    unsigned kind=ep->attributes&3U;
    bool in=(ep->address&0x80U)!=0,bulk=kind==2;
    if((!bulk && (kind!=3 || !in || !ep->interval)))return -K_EINVAL;
    unsigned dci=(ep->address&15U)*2U+(in?1U:0U);
    struct endpoint *e=&d->ep[dci];
    if(e->ring.page.phys)return -K_EBUSY;
    unsigned packet=ep->max_packet_size&0x7ffU,transactions=(ep->max_packet_size>>11)&3U;
    unsigned interval=0,burst=0,limit;
    if(ep->max_packet_size&0xe000U)return -K_EINVAL;
    if(bulk) {
        if(d->speed==USB_SPEED_LOW || transactions || ep->bytes_per_interval ||
           (d->speed<USB_SPEED_SUPER && ep->max_burst) || ep->max_burst>15)return -K_EINVAL;
        limit=d->speed==USB_SPEED_FULL?64U:d->speed==USB_SPEED_HIGH?512U:1024U;
        if(d->speed==USB_SPEED_FULL && packet!=8 && packet!=16 && packet!=32 && packet!=64)
            return -K_EINVAL;
        if(d->speed>=USB_SPEED_HIGH && packet!=limit)return -K_EINVAL;
        burst=ep->max_burst;
    } else if(d->speed==USB_SPEED_LOW || d->speed==USB_SPEED_FULL) {
        limit=d->speed==USB_SPEED_LOW?8U:64U;
        if(transactions || ep->max_burst)return -K_EINVAL;
        unsigned microframes=(unsigned)ep->interval*8U;
        while((1U<<(interval+1))<=microframes)interval++;
    } else {
        limit=1024;
        if(ep->interval>16)return -K_EINVAL;
        interval=ep->interval-1U;
        if(d->speed==USB_SPEED_HIGH) {
            if(transactions>2 || ep->max_burst)return -K_EINVAL;
            burst=transactions;
        } else {
            if(transactions || ep->max_burst>15)return -K_EINVAL;
            burst=ep->max_burst;
        }
    }
    if(!packet || packet>limit)return -K_EINVAL;
    unsigned payload=packet*(burst+1U);
    if(ep->bytes_per_interval) {
        if(d->speed<USB_SPEED_SUPER || ep->bytes_per_interval>payload)return -K_EINVAL;
        payload=ep->bytes_per_interval;
    }
    if(!endpoint_alloc(d->hc,e))return -K_ENOSPC;
    unsigned entries=d->entries>dci?d->entries:dci;
    input_clear(d,BIT(0)|BIT(dci));
    unsigned s=d->hc->context_size;
    copy((uint8_t *)d->input.ptr+s,d->output.ptr,s);
    uint32_t slot0=get_context(&d->input,s,1,0);
    context_word(&d->input,s,1,0,(slot0&~(31U<<27))|(entries<<27));
    context_word(&d->input,s,1,3,0); /* output-only slot state and address */
    endpoint_context(d,dci,bulk?(in?6:2):7,packet,interval,burst,bulk?0:payload);
    barrier();int rc=command(d->hc,CMD_CONFIGURE,d->input.phys,d->slot,0,0,NULL);
    if(rc) {
        if(!d->hc->poisoned)free_endpoint(e);
        else e->failed=true;
        return rc;
    }
    d->entries=entries;return 0;
}
/* Stop a live endpoint, or reset a halted one, then skip the abandoned TD.
 * A failed recovery leaves the endpoint unusable until its slot is disabled. */
static int recover(struct usb_hcd_device *d,unsigned dci) {
    struct endpoint *e=&d->ep[dci];
    struct usb_hcd *h=d->hc;
    if(h->poisoned)return -K_EIO;
    unsigned state=get_context(&d->output,h->context_size,dci,0)&7U;
    int rc=0;
    if(state==1)rc=command(h,CMD_STOP,0,d->slot,dci,0,NULL);
    else if(state==2)rc=command(h,14,0,d->slot,dci,0,NULL);
    else if(state!=3)rc=-K_EIO;
    if(!rc)rc=command(h,CMD_DEQUEUE,ring_dequeue(&e->ring),d->slot,dci,0,NULL);
    if(rc)e->failed=true;
    return rc;
}
static void begin_transfer(struct endpoint *e,enum pending_kind kind,size_t length) {
    e->kind=kind;e->length=length;e->actual=length;e->status=0;
    e->done=false;e->short_seen=false;e->first=0;e->last=0;
}
static void clear_transfer(struct endpoint *e) {
    e->kind=P_NONE;e->done=false;e->short_seen=false;e->buffer=NULL;
    e->context=NULL;e->complete=NULL;e->first=0;e->last=0;
}
int usb_hcd_control(struct usb_hcd_device *d,const struct usb_setup_packet *s,
                    void *buffer,size_t length,size_t *actual,uint32_t timeout_ms) {
    if(actual)*actual=0;
    if(!device_ok(d) || !d->addressed || !s || !actual || length>PAGE ||
       length!=s->length || (length && !buffer) || !timeout_ms || timeout_ms>30000)
        return -K_EINVAL;
    struct endpoint *e=&d->ep[1];
    if(e->kind!=P_NONE || e->failed)return -K_EBUSY;
    bool in=(s->request_type&0x80U)!=0;
    if(length && !in)copy(e->data.ptr,buffer,length);
    begin_transfer(e,P_CONTROL,length);
    uint32_t cycle=0;
    uint32_t a=s->request_type|((uint32_t)s->request<<8)|((uint32_t)s->value<<16);
    uint32_t b=s->index|((uint32_t)s->length<<16);
    unsigned trt=length?(in?3U:2U):0U;
    e->first=ring_put(&e->ring,a,b,8,TR_TYPE(TR_SETUP)|TR_IDT|(trt<<16),true,&cycle);
    if(length)
        (void)ring_put(&e->ring,(uint32_t)e->data.phys,(uint32_t)(e->data.phys>>32),
            (uint32_t)length,TR_TYPE(TR_DATA)|(in?(TR_ISP|BIT(16)):0),false,NULL);
    e->last=ring_put(&e->ring,0,0,0,TR_TYPE(TR_STATUS)|TR_IOC|((!length || !in)?BIT(16):0),
                     false,NULL);
    publish_first(&e->ring,e->first,cycle);
    wr(d->hc->db,d->slot*4,1);
    uint64_t start=interrupt_ticks();
    int rc=0;
    for(unsigned i=0;!e->done;i++) {
        pump_events(d->hc);
        if(e->done)break;
        if(!(i&255U)) {
            uint32_t ps=rd(port_reg(d->hc,d->port),0);
            if(ps==UINT32_MAX || !(ps&PORT_CONNECTED)) {rc=-NO_DEVICE;break;}
            if(rd(d->hc->op,4)&ST_FATAL) {poison(d->hc);rc=-K_EIO;break;}
        }
        if(d->hc->poisoned || expired(start,timeout_ms,i)) {rc=-TIMEOUT;break;}
        pause_cpu();
    }
    if(!rc)rc=e->status;
    if(rc) {
        if(recover(d,1))e->failed=true;
        else e->failed=false;
    } else {
        *actual=e->actual;
        if(in && e->actual)copy(buffer,e->data.ptr,e->actual);
    }
    clear_transfer(e);return rc;
}
int usb_hcd_bulk(struct usb_hcd_device *d,uint8_t address,void *buffer,size_t length,
                 size_t *actual,uint32_t timeout_ms) {
    if(actual)*actual=0;
    if(!device_ok(d) || !d->addressed || (address&0x70U) || !(address&15U) ||
       !buffer || !length || length>PAGE || !actual || !timeout_ms || timeout_ms>30000)
        return -K_EINVAL;
    bool in=(address&0x80U)!=0;
    unsigned dci=(address&15U)*2U+(in?1U:0U);
    struct endpoint *e=&d->ep[dci];
    if(!e->ring.page.phys || e->failed || e->kind!=P_NONE)return -K_EBUSY;
    /* An interrupt endpoint must not be used through the bulk interface. */
    unsigned type=(get_context(&d->output,d->hc->context_size,dci,1)>>3)&7U;
    if(type!=(in?6U:2U))return -K_EINVAL;
    if(!in)copy(e->data.ptr,buffer,length);
    begin_transfer(e,P_BULK,length);
    e->first=e->last=ring_put(&e->ring,(uint32_t)e->data.phys,
        (uint32_t)(e->data.phys>>32),(uint32_t)length,
        TR_TYPE(TR_NORMAL)|TR_IOC|(in?TR_ISP:0),false,NULL);
    barrier();wr(d->hc->db,d->slot*4,dci);
    uint64_t start=interrupt_ticks();int rc=0;
    for(unsigned i=0;!e->done;i++) {
        pump_events(d->hc);
        if(e->done)break;
        if(!(i&255U)) {
            uint32_t ps=rd(port_reg(d->hc,d->port),0);
            if(ps==UINT32_MAX || !(ps&PORT_CONNECTED)){rc=-NO_DEVICE;break;}
            if(rd(d->hc->op,4)&ST_FATAL){poison(d->hc);rc=-K_EIO;break;}
        }
        if(d->hc->poisoned || expired(start,timeout_ms,i)){rc=-TIMEOUT;break;}
        pause_cpu();
    }
    if(!rc)rc=e->status;
    if(rc) {
        if(recover(d,dci))e->failed=true;
        else e->failed=false;
    } else {
        *actual=e->actual;
        if(in && e->actual)copy(buffer,e->data.ptr,e->actual);
    }
    clear_transfer(e);return rc;
}
int usb_hcd_interrupt_submit(struct usb_hcd_device *d,uint8_t address,void *buffer,
                             size_t length,usb_hcd_complete_fn complete,void *context) {
    if(!device_ok(d) || !d->addressed || (address&0xf0U)!=0x80U ||
       !(address&15U) || !buffer || !length || length>PAGE || !complete)return -K_EINVAL;
    unsigned dci=(address&15U)*2U+1U;
    struct endpoint *e=&d->ep[dci];
    if(!e->ring.page.phys || e->failed || e->kind!=P_NONE)return -K_EBUSY;
    begin_transfer(e,P_INTERRUPT,length);
    e->buffer=buffer;e->complete=complete;e->context=context;
    e->first=e->last=ring_put(&e->ring,(uint32_t)e->data.phys,(uint32_t)(e->data.phys>>32),
                             (uint32_t)length,TR_TYPE(TR_NORMAL)|TR_IOC|TR_ISP,false,NULL);
    barrier();wr(d->hc->db,d->slot*4,dci);return 0;
}
static void complete_interrupt(struct endpoint *e,int override) {
    usb_hcd_complete_fn fn=e->complete;
    void *ctx=e->context;
    int status=override?override:e->status;
    size_t actual=status?0:e->actual;
    if(!status && actual)copy(e->buffer,e->data.ptr,actual);
    clear_transfer(e);
    if(fn)fn(ctx,status,actual);
}
int usb_hcd_cancel(struct usb_hcd_device *d,uint8_t address) {
    if(!device_ok(d) || (address&0xf0U)!=0x80U || !(address&15U))return -K_EINVAL;
    unsigned dci=(address&15U)*2U+1U;
    struct endpoint *e=&d->ep[dci];
    if(e->kind!=P_INTERRUPT)return -K_ENOENT;
    pump_events(d->hc);
    if(e->done) {complete_interrupt(e,0);return 0;}
    int rc=recover(d,dci);
    complete_interrupt(e,rc?rc:-CANCELLED);
    return rc;
}
void usb_hcd_poll(struct usb_hcd *h) {
    if(!h || !h->used || !h->running || h->closing)return;
    if(rd(h->op,4)&ST_FATAL)poison(h);
    if(!h->poisoned)pump_events(h);
    for(unsigned p=1;p<=h->ports;p++)capture_port(h,p,true);
    for(unsigned i=0;i<h->slots;i++) {
        struct usb_hcd_device *d=&h->devices[i];
        if(!d->used || d->closing)continue;
        uint32_t ps=rd(port_reg(h,d->port),0);
        bool gone=ps==UINT32_MAX || !(ps&PORT_CONNECTED);
        for(unsigned j=3;j<32;j+=2) {
            if(!d->used || d->closing)break;
            struct endpoint *e=&d->ep[j];
            if(e->kind!=P_INTERRUPT)continue;
            if((gone || h->poisoned) && !e->done) {
                e->failed=true;e->status=gone?-NO_DEVICE:-K_EIO;e->done=true;
            }
            if(e->done)complete_interrupt(e,0);
        }
    }
}
static void notify_device(struct usb_hcd_device *d,int status) {
    for(unsigned j=3;j<32;j+=2)
        if(d->ep[j].kind==P_INTERRUPT)complete_interrupt(&d->ep[j],status);
}
int usb_hcd_disable_slot(struct usb_hcd_device *d) {
    if(!device_ok(d))return -K_EINVAL;
    struct usb_hcd *h=d->hc;
    d->closing=true;
    int rc=command(h,CMD_DISABLE,0,d->slot,0,0,NULL);
    if(rc) {d->closing=false;return rc;}
    ((uint64_t *)h->dcbaa.ptr)[d->slot]=0;barrier();
    notify_device(d,-CANCELLED);free_device(d);return 0;
}
int xhci_shutdown(struct usb_hcd *h) {
    if(!h || !h->used || !h->op)return -K_EINVAL;
    h->closing=true;
    if(!halt(h)) {
        poison(h);
        for(unsigned i=0;i<h->slots;i++)if(h->devices[i].used) {
            h->devices[i].closing=true;notify_device(&h->devices[i],-K_EIO);
        }
        return -K_EIO; /* Hardware can still reference the pinned pages. */
    }
    for(unsigned i=0;i<h->slots;i++)if(h->devices[i].used) {
        h->devices[i].closing=true;notify_device(&h->devices[i],-CANCELLED);
    }
    release_controller(h);return 0;
}
