/* Synthetic xHCI controller. No host USB devices are opened. */
#include <kilons/usb_hcd.h>
#include <kilons/memory.h>
#include <kilons/vm.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define B(n) (1U<<(n))
#define TYPE(v) (((v)>>10)&63U)
#define MMIO(off) regs[(off)/4]
#define BAR UINT64_C(0xf0000000)
#define PAGES 160
static volatile uint32_t regs[0x4000/4];
static _Alignas(4096) unsigned char pages[PAGES][4096];
static bool allocated[PAGES],mapped,fail_alloc,halt_stuck,drop_command,drop_transfer,start_fatal;
static bool stall_next,short_next;
static unsigned allocations,fail_at,ev_index,ev_cycle,cmd_count,transfer_count,links;
static uint64_t ticks;
static uint16_t pci_cmd;
static unsigned ctx_size;
static const struct pci_device pci={.address={0,4,0},.class_code=0x0c,.subclass=3,.interface=0x30};
struct cursor {uint64_t addr;unsigned cycle;};
static struct cursor command_cursor,ep_cursor[9][32];
struct irq_td {uint64_t trb,data;unsigned length;};
static struct irq_td irq[9][32];
static bool slots[9];
static unsigned char out_data[4096];
static size_t out_length;
static uint64_t mmio64(unsigned off) {return MMIO(off)|((uint64_t)MMIO(off+4)<<32);}
static unsigned live(void) {
    unsigned n=0;for(unsigned i=0;i<PAGES;i++)n+=allocated[i];return n;
}
uint64_t page_alloc(void) {
    allocations++;
    if(fail_alloc && allocations==fail_at)return 0;
    for(unsigned i=0;i<PAGES;i++)if(!allocated[i]) {
        allocated[i]=true;memset(pages[i],0xa5,4096);return UINT64_C(0x100000)+(uint64_t)i*4096;
    }
    return 0;
}
uint64_t page_alloc_below(uint64_t ceiling) {
    uint64_t p=page_alloc();
    if(p && p>=ceiling){(void)page_free(p);return 0;}
    return p;
}
bool page_free(uint64_t p) {
    assert(p>=0x100000 && !(p&4095));
    unsigned i=(unsigned)((p-0x100000)/4096);
    assert(i<PAGES && allocated[i]);allocated[i]=false;return true;
}
void *memory_phys_ptr(uint64_t p) {
    if(p<0x100000)return NULL;
    unsigned i=(unsigned)((p-0x100000)/4096);
    if(i>=PAGES || !allocated[i])return NULL;
    return pages[i]+(size_t)(p&4095U);
}
void *vm_ioremap(uint64_t p,size_t n) {
    assert(p==BAR && n<=sizeof regs && !mapped);
    mapped=true;return (void *)regs;
}
bool vm_iounmap(void *p,size_t n) {
    assert(p==(void *)regs && n<=sizeof regs && mapped);mapped=false;return true;
}
struct pci_bar pci_get_bar(const struct pci_device *p,unsigned n) {
    assert(p && n==0);return (struct pci_bar){PCI_BAR_MEM64,BAR,false};
}
uint16_t pci_read16(struct pci_address a,uint16_t o) {(void)a;assert(o==4);return pci_cmd;}
void pci_write16(struct pci_address a,uint16_t o,uint16_t v) {(void)a;assert(o==4);pci_cmd=v;}
bool pci_enable(const struct pci_device *p,uint16_t v) {assert(p);pci_cmd|=v;return true;}
uint64_t interrupt_ticks(void) {return ticks++;}
void interrupt_poll_timer(void) {}
static uint32_t *phys(uint64_t p) {
    uint32_t *v=memory_phys_ptr(p);assert(v);return v;
}
static void event(uint64_t ptr,uint32_t status,uint32_t control) {
    uint32_t *erst=phys(mmio64(0x830));
    uint64_t base=erst[0]|((uint64_t)erst[1]<<32);
    assert(erst[2]==256 && MMIO(0x828)==1);
    uint32_t *t=phys(base+16U*ev_index);
    t[0]=(uint32_t)ptr;t[1]=(uint32_t)(ptr>>32);t[2]=status;t[3]=control|ev_cycle;
    if(++ev_index==256) {ev_index=0;ev_cycle^=1;}
}
static uint64_t take(struct cursor *c,uint32_t **out) {
    for(unsigned i=0;i<2;i++) {
        uint32_t *t=phys(c->addr);
        assert((t[3]&1U)==c->cycle);
        if(TYPE(t[3])==6) {
            c->addr=(uint64_t)t[0]|((uint64_t)t[1]<<32);
            if(t[3]&B(1))c->cycle^=1;
            links++;continue;
        }
        uint64_t p=c->addr;*out=t;c->addr+=16;return p;
    }
    assert(0);return 0;
}
static uint32_t *output(unsigned slot) {
    uint64_t dcbaa=mmio64(0x70);
    uint64_t out=((uint64_t *)phys(dcbaa))[slot];
    return phys(out);
}
static uint32_t *epctx(unsigned slot,unsigned dci) {return output(slot)+dci*(ctx_size/4);}
static void set_cursor(unsigned slot,unsigned dci,uint32_t *ep) {
    ep_cursor[slot][dci].addr=((uint64_t)ep[2]|((uint64_t)ep[3]<<32))&~UINT64_C(15);
    ep_cursor[slot][dci].cycle=ep[2]&1;
}
static void execute_command(void) {
    if(!command_cursor.addr) {
        command_cursor.addr=mmio64(0x58)&~UINT64_C(63);command_cursor.cycle=1;
    }
    uint32_t *t;uint64_t ptr=take(&command_cursor,&t);
    unsigned type=TYPE(t[3]),slot=t[3]>>24,dci=(t[3]>>16)&31U;
    uint64_t param=t[0]|((uint64_t)t[1]<<32);
    cmd_count++;
    if(drop_command)return;
    if(type==9) {
        for(slot=1;slot<=8 && slots[slot];slot++){}
        assert(slot<=8);slots[slot]=true;
    } else if(type==10) {
        assert(slots[slot]);slots[slot]=false;memset(irq[slot],0,sizeof irq[slot]);
    } else if(type==11 || type==12 || type==13) {
        assert(slots[slot]);
        uint32_t *in=phys(param),*out=output(slot),add=in[1];
        if(add&1U)memcpy(out,in+ctx_size/4,ctx_size);
        for(unsigned ep=1;ep<32;ep++)if(add&B(ep)) {
            uint32_t *dst=out+ep*(ctx_size/4);
            memcpy(dst,in+(ep+1)*(ctx_size/4),ctx_size);
            dst[0]=(dst[0]&~7U)|1U;
            if(type!=13)set_cursor(slot,ep,dst);
        }
    } else if(type==15 || type==14) {
        uint32_t *ep=epctx(slot,dci);ep[0]=(ep[0]&~7U)|3U;
        memset(&irq[slot][dci],0,sizeof irq[slot][dci]);
    } else if(type==16) {
        assert((param&4095U)!=255U*16U+1U && (param&4095U)!=255U*16U);
        uint32_t *ep=epctx(slot,dci);ep[2]=(uint32_t)param;ep[3]=(uint32_t)(param>>32);
        set_cursor(slot,dci,ep);
    } else assert(!"unexpected command");
    event(ptr,1U<<24,(33U<<10)|(slot<<24));
}
static void transfer_evt(uint64_t ptr,unsigned slot,unsigned dci,unsigned cc,unsigned residual) {
    event(ptr,(cc<<24)|residual,(32U<<10)|(slot<<24)|(dci<<16));
}
static void execute_transfer(unsigned slot,unsigned dci) {
    assert(slots[slot] && dci && dci<32);
    if(drop_transfer) {drop_transfer=false;return;}
    uint32_t *t;uint64_t ptr=take(&ep_cursor[slot][dci],&t);
    transfer_count++;
    if(dci!=1) {
        assert(TYPE(t[3])==1 && (t[3]&B(5)));
        unsigned type=(epctx(slot,dci)[1]>>3)&7U;
        if(type==2 || type==6) {
            unsigned n=t[2]&0x1ffffU;
            unsigned char *data=memory_phys_ptr(t[0]|((uint64_t)t[1]<<32));assert(data);
            if(type==6)memset(data,0x5a,n);
            else {memcpy(out_data,data,n);out_length=n;}
            transfer_evt(ptr,slot,dci,1,0);return;
        }
        irq[slot][dci]=(struct irq_td){ptr,t[0]|((uint64_t)t[1]<<32),t[2]&0x1ffffU};
        return;
    }
    assert(TYPE(t[3])==2 && (t[3]&B(6)) && t[2]==8);
    unsigned reqtype=t[0]&255U,len=t[1]>>16,trt=(t[3]>>16)&3U;
    assert(trt==(len?((reqtype&0x80U)?3U:2U):0U));
    if(len) {
        ptr=take(&ep_cursor[slot][dci],&t);
        assert(TYPE(t[3])==3 && (t[2]&0x1ffffU)==len);
        if(stall_next) {
            stall_next=false;uint32_t *ep=epctx(slot,dci);ep[0]=(ep[0]&~7U)|2U;
            transfer_evt(ptr,slot,dci,6,len);return;
        }
        unsigned char *data=memory_phys_ptr(t[0]|((uint64_t)t[1]<<32));assert(data);
        if(reqtype&0x80U) {
            unsigned n=short_next && len>3?3:len;
            for(unsigned i=0;i<n;i++)data[i]=(unsigned char)(0x10U+i);
            if(n<len) {short_next=false;transfer_evt(ptr,slot,dci,13,len-n);}
        } else {memcpy(out_data,data,len);out_length=len;}
    }
    ptr=take(&ep_cursor[slot][dci],&t);
    assert(TYPE(t[3])==4 && (t[3]&B(5)));
    assert(((t[3]>>16)&1U)==(!len || !(reqtype&0x80U)));
    transfer_evt(ptr,slot,dci,1,0);
}
static void finish_irq(unsigned slot,unsigned dci,unsigned n) {
    struct irq_td q=irq[slot][dci];assert(q.trb && n<=q.length);
    unsigned char *p=memory_phys_ptr(q.data);assert(p);
    for(unsigned i=0;i<n;i++)p[i]=(unsigned char)(0x40+i);
    transfer_evt(q.trb,slot,dci,n<q.length?13:1,q.length-n);
    memset(&irq[slot][dci],0,sizeof irq[slot][dci]);
}
uint32_t xhci_test_read32(volatile uint32_t *p) {return *p;}
void xhci_test_write32(volatile uint32_t *p,uint32_t v) {
    unsigned off=(unsigned)(p-regs)*4;
    assert(off<sizeof regs);
    if(off==0x40) {
        if(v&2U) {
            MMIO(0x40)=0;MMIO(0x44)=1;command_cursor=(struct cursor){0,0};
            ev_index=0;ev_cycle=1;return;
        }
        if(!(v&1U) && halt_stuck && !(MMIO(0x44)&1U))return;
        MMIO(0x40)=v;MMIO(0x44)=(v&1U)?(start_fatal?B(2):0):1;return;
    }
    if(off==0x440 || off==0x450) {
        uint32_t old=MMIO(off);
        old &= ~(v&(0x7fU<<17));
        if(v&(B(4)|B(31))) {
            old&=~(B(4)|B(31)|(15U<<5));
            old|=B(1)|((v&B(31))?B(19):B(21));
        }
        MMIO(off)=old;return;
    }
    if(off>=0x1000 && off<=0x1020 && !(off&3U)) {
        MMIO(off)=v;
        if(off==0)assert(0);
        if(off==0x1000)execute_command();
        else execute_transfer((off-0x1000)/4,v&31U);
        return;
    }
    MMIO(off)=v;
}
static void setup(unsigned size) {
    assert(!mapped && !live());
    memset((void *)regs,0,sizeof regs);
    memset(slots,0,sizeof slots);memset(irq,0,sizeof irq);memset(ep_cursor,0,sizeof ep_cursor);
    command_cursor=(struct cursor){0,0};ev_index=0;ev_cycle=1;ctx_size=size;
    fail_alloc=halt_stuck=drop_command=drop_transfer=stall_next=short_next=start_fatal=false;
    allocations=cmd_count=transfer_count=links=0;out_length=0;ticks=0;pci_cmd=0;
    MMIO(0)=0x01000040;MMIO(4)=8U|(2U<<24);MMIO(8)=0;
    MMIO(0x10)=1U|(size==64?B(2):0)|((0x1800/4)<<16);
    MMIO(0x14)=0x1000;MMIO(0x18)=0x800;
    MMIO(0x44)=1;MMIO(0x48)=1;
    MMIO(0x440)=B(0)|B(9)|(1U<<10)|B(17);
    MMIO(0x450)=B(0)|B(1)|B(9)|(4U<<10);
    MMIO(0x1800)=2U|(4U<<8)|(2U<<24);MMIO(0x1808)=1U|(1U<<8);
    MMIO(0x1810)=2U|(3U<<24);MMIO(0x1818)=2U|(1U<<8);
}
struct callback_state {
    struct usb_hcd_device *dev;
    unsigned calls;
    int status;
    size_t actual;
    bool resubmit;
    unsigned char data[16];
};
static void done(void *p,int status,size_t actual) {
    struct callback_state *s=p;s->calls++;s->status=status;s->actual=actual;
    if(s->resubmit) {
        s->resubmit=false;
        assert(usb_hcd_interrupt_submit(s->dev,0x81,s->data,8,done,s)==0);
    }
}
static void exercise(unsigned size) {
    setup(size);struct usb_hcd *h=NULL;assert(xhci_init(&pci,&h)==0 && h);
    assert(usb_hcd_port_count(h)==2);
    struct usb_hcd_port_status ps;
    assert(usb_hcd_port_status(h,1,&ps)==0 && ps.connected && !ps.enabled &&
           ps.speed==USB_SPEED_FULL && ps.changes==B(17));
    assert(usb_hcd_port_reset(h,1)==0);
    assert(usb_hcd_port_status(h,2,&ps)==0 && ps.speed==USB_SPEED_SUPER);
    struct usb_hcd_device *d=NULL;
    assert(usb_hcd_enable_slot(h,1,USB_SPEED_HIGH,&d)<0);
    assert(usb_hcd_enable_slot(h,1,USB_SPEED_FULL,&d)==0 && d);
    assert(usb_hcd_address_device(d)==0);
    assert(usb_hcd_update_ep0(d,64)==0 && usb_hcd_update_ep0(d,512)<0);
    struct usb_setup_packet req={0x80,6,0x100,0,18};
    unsigned char buf[32]={0};size_t actual=99;
    assert(usb_hcd_control(d,&req,buf,18,&actual,100)==0 && actual==18 && buf[0]==0x10);
    short_next=true;
    assert(usb_hcd_control(d,&req,buf,18,&actual,100)==0 && actual==3);
    stall_next=true;assert(usb_hcd_control(d,&req,buf,18,&actual,100)<0 && actual==0);
    assert(usb_hcd_control(d,&req,buf,18,&actual,100)==0);
    drop_transfer=true;
    assert(usb_hcd_control(d,&req,buf,18,&actual,10)<0);
    assert(usb_hcd_control(d,&req,buf,18,&actual,100)==0);
    struct usb_setup_packet wr={0x00,9,1,0,0};
    assert(usb_hcd_control(d,&wr,NULL,0,&actual,100)==0 && actual==0);
    wr=(struct usb_setup_packet){0x21,9,0,0,3};buf[0]=7;buf[1]=8;buf[2]=9;
    assert(usb_hcd_control(d,&wr,buf,3,&actual,100)==0 && out_length==3 && out_data[2]==9);
    struct usb_hcd_endpoint ep={.address=0x81,.attributes=3,.interval=10,.max_packet_size=8};
    assert(usb_hcd_configure_endpoint(d,&ep)==0);
    assert(usb_hcd_configure_endpoint(d,&ep)<0);
    struct usb_hcd_endpoint bin={.address=0x82,.attributes=2,.max_packet_size=64};
    struct usb_hcd_endpoint bout={.address=2,.attributes=2,.max_packet_size=64};
    assert(!usb_hcd_configure_endpoint(d,&bin) && !usb_hcd_configure_endpoint(d,&bout));
    assert(!usb_hcd_bulk(d,0x82,buf,32,&actual,100) && actual==32 && buf[0]==0x5a);
    buf[0]=0x11;
    assert(!usb_hcd_bulk(d,2,buf,32,&actual,100) && out_length==32 && out_data[0]==0x11);
    assert(usb_hcd_bulk(d,0x81,buf,8,&actual,100)<0);
    assert(usb_hcd_bulk(d,0x82,buf,4097,&actual,100)<0);
    struct usb_hcd_device *ss=NULL;
    MMIO(0x450)|=6U<<5; /* Force the SuperSpeed warm-reset path. */
    assert(usb_hcd_port_reset(h,2)==0);
    assert(usb_hcd_enable_slot(h,2,USB_SPEED_SUPER,&ss)==0);
    assert(usb_hcd_address_device(ss)==0 && usb_hcd_update_ep0(ss,512)==0);
    struct usb_hcd_endpoint ss_ep={.address=0x82,.attributes=3,.interval=4,
        .max_burst=2,.max_packet_size=64,.bytes_per_interval=100};
    assert(usb_hcd_configure_endpoint(ss,&ss_ep)==0);
    uint32_t *ssctx=epctx(2,5);
    assert(((ssctx[0]>>16)&255U)==3 && ((ssctx[1]>>8)&255U)==2 &&
           (ssctx[4]>>16)==100);
    assert(usb_hcd_disable_slot(ss)==0);
    struct callback_state cb={.dev=d,.resubmit=true};
    assert(usb_hcd_interrupt_submit(d,0x81,cb.data,8,done,&cb)==0);
    assert(usb_hcd_interrupt_submit(d,0x81,cb.data,8,done,&cb)<0);
    finish_irq(1,3,5);usb_hcd_poll(h);
    assert(cb.calls==1 && cb.status==0 && cb.actual==5 && cb.data[0]==0x40);
    assert(usb_hcd_cancel(d,0x81)==0 && cb.calls==2 && cb.status==-125);
    assert(usb_hcd_cancel(d,0x81)<0);
    /* Reach the final transfer TRB, then cancel across the link. */
    for(unsigned i=0;i<252;i++) {
        assert(usb_hcd_interrupt_submit(d,0x81,cb.data,8,done,&cb)==0);
        finish_irq(1,3,8);usb_hcd_poll(h);
    }
    assert(usb_hcd_interrupt_submit(d,0x81,cb.data,8,done,&cb)==0);
    assert(usb_hcd_cancel(d,0x81)==0);
    assert(usb_hcd_interrupt_submit(d,0x81,cb.data,8,done,&cb)==0);
    finish_irq(1,3,8);usb_hcd_poll(h);
    unsigned before_disconnect=cb.calls;
    for(unsigned i=0;i<300;i++) {
        assert(usb_hcd_update_ep0(d,64)==0);
        req=(struct usb_setup_packet){0x80,6,0x100,0,8};
        assert(usb_hcd_control(d,&req,buf,8,&actual,100)==0 && actual==8);
    }
    assert(links>0);
    assert(usb_hcd_interrupt_submit(d,0x81,cb.data,8,done,&cb)==0);
    MMIO(0x440)&=~B(0);MMIO(0x440)|=B(17);
    usb_hcd_poll(h);assert(cb.calls==before_disconnect+1 && cb.status==-19);
    assert(usb_hcd_disable_slot(d)==0);
    assert(xhci_shutdown(h)==0 && live()==0 && !mapped && pci_cmd==0);
}
static void high_speed(void) {
    setup(32);
    MMIO(0x10)&=~1U; /* 32-bit DMA */
    MMIO(8)=2U<<27; /* two scratchpad buffers */
    MMIO(0x440)=(MMIO(0x440)&~(15U<<10))|(3U<<10);
    struct usb_hcd *h=NULL;struct usb_hcd_device *d=NULL;
    assert(xhci_init(&pci,&h)==0);
    uint64_t *dcbaa=memory_phys_ptr(mmio64(0x70));
    assert(dcbaa && dcbaa[0] && memory_phys_ptr(dcbaa[0]));
    assert(usb_hcd_port_reset(h,1)==0);
    assert(usb_hcd_enable_slot(h,1,USB_SPEED_HIGH,&d)==0);
    assert(usb_hcd_address_device(d)==0);
    struct usb_hcd_endpoint ep={.address=0x81,.attributes=3,.interval=4,
        .max_packet_size=1024U|(2U<<11)};
    assert(usb_hcd_configure_endpoint(d,&ep)==0);
    uint32_t *ctx=epctx(1,3);
    assert(((ctx[0]>>16)&255U)==3 && ((ctx[1]>>8)&255U)==2 &&
           (ctx[4]>>16)==3072);
    assert(usb_hcd_disable_slot(d)==0 && xhci_shutdown(h)==0 && !live());
}
static void failures(void) {
    setup(32);fail_alloc=true;fail_at=3;
    struct usb_hcd *h=NULL;assert(xhci_init(&pci,&h)<0 && !h && !live() && !mapped);
    setup(32);start_fatal=true;halt_stuck=true;
    assert(xhci_init(&pci,&h)<0 && h && live() && mapped);
    halt_stuck=false;assert(xhci_shutdown(h)==0 && !live() && !mapped);
    setup(32);assert(xhci_init(&pci,&h)==0);
    assert(usb_hcd_port_reset(h,1)==0);
    struct usb_hcd_device *d=NULL;fail_alloc=true;fail_at=allocations+2;
    assert(usb_hcd_enable_slot(h,1,USB_SPEED_FULL,&d)<0 && !d);
    assert(xhci_shutdown(h)==0 && !live());
    setup(32);assert(xhci_init(&pci,&h)==0);
    assert(usb_hcd_port_reset(h,1)==0);
    drop_command=true;
    assert(usb_hcd_enable_slot(h,1,USB_SPEED_FULL,&d)<0 && !d);
    unsigned pinned=live();assert(pinned>0);
    halt_stuck=true;assert(xhci_shutdown(h)<0 && live()==pinned && mapped);
    halt_stuck=false;assert(xhci_shutdown(h)==0 && !live() && !mapped);
}
int main(void) {
    exercise(32);exercise(64);high_speed();failures();
    puts("xHCI simulated controller tests passed");return 0;
}
