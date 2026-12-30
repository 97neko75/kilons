#include <kilons/usb_host.h>
#include <kilons/usb_hcd.h>
#include <kilons/usb_hid.h>
#include <kilons/kerrno.h>

/* Directly attached boot-protocol keyboards and mice. The xHCI controller
 * owns DMA; this layer owns descriptors, class state and report buffers. */
#define HOST_COUNT 2
#define DEVICE_COUNT 8
#define INTERFACE_COUNT 4
#define CONFIG_BYTES 4096
#define REPORT_BYTES 64
#define SCAN_TICKS 10
#define RETRY_TICKS 500
#define MAX_ROOT_PORTS 255
struct host_device;
struct hid_endpoint {
    struct host_device *device;
    struct usb_hid_interface hid;
    struct usb_boot_keyboard keys;
    uint8_t report[REPORT_BYTES];
    size_t size;
};
struct host_device {
    struct usb_hcd_device *slot;
    unsigned port, count;
    bool failed, closing;
    struct hid_endpoint hid[INTERFACE_COUNT];
};
struct host_controller {
    struct usb_hcd *hcd;
    bool active;
    uint64_t next_scan;
    uint64_t retry_at[MAX_ROOT_PORTS];
    unsigned next_port;
    struct host_device devices[DEVICE_COUNT];
};
static struct host_controller hosts[HOST_COUNT];
static bool initialized;
static void clear(void *p,size_t n) {uint8_t *b=p;while(n--)*b++=0;}
static int control(struct usb_hcd_device *d,uint8_t type,uint8_t request,
                   uint16_t value,uint16_t index,void *data,uint16_t size,size_t *actual) {
    struct usb_setup_packet packet={type,request,value,index,size};
    size_t n=0;
    int rc=usb_hcd_control(d,&packet,data,size,&n,1000);
    if(actual)*actual=n;
    return rc;
}
static void report_done(void *context,int status,size_t actual) {
    struct hid_endpoint *ep=context;
    struct host_device *d=ep->device;
    if(d->closing)return;
    if(status) {d->failed=true;return;}
    if(ep->hid.protocol==1)(void)usb_hid_boot_keyboard(&ep->keys,ep->report,actual);
    else (void)usb_hid_boot_mouse(ep->report,actual);
    if(usb_hcd_interrupt_submit(d->slot,ep->hid.endpoint,ep->report,ep->size,
                                report_done,ep)<0)d->failed=true;
}
static bool endpoint_descriptor(const uint8_t *buf,size_t n,const struct usb_hid_interface *hid,
                                struct usb_hcd_endpoint *out) {
    bool selected=false;
    for(size_t pos=0;pos+2<=n;) {
        unsigned len=buf[pos],type=buf[pos+1];
        if(len<2 || len>n-pos)return false;
        const uint8_t *p=buf+pos;
        if(type==4)selected=len>=9 && p[2]==hid->interface_number && p[3]==0;
        if(type==5 && selected && len>=7 && p[2]==hid->endpoint && (p[3]&3)==3) {
            *out=(struct usb_hcd_endpoint){.address=p[2],.attributes=p[3],.interval=p[6],
                .max_packet_size=(uint16_t)(p[4]|(uint16_t)p[5]<<8)};
            size_t next=pos+len;
            if(next+6<=n && buf[next]>=6 && buf[next]<=n-next && buf[next+1]==48) {
                out->max_burst=buf[next+2];
                out->bytes_per_interval=(uint16_t)(buf[next+4]|(uint16_t)buf[next+5]<<8);
            }
            return true;
        }
        pos+=len;
    }
    return false;
}
static bool detach(struct host_device *d) {
    if(!d->slot)return true;
    d->closing=true;
    for(unsigned i=0;i<d->count;i++) {
        struct hid_endpoint *ep=&d->hid[i];
        if(ep->hid.protocol==1) {
            const uint8_t released[8]={0};
            (void)usb_hid_boot_keyboard(&ep->keys,released,sizeof released);
        } else {
            const uint8_t released[3]={0};
            (void)usb_hid_boot_mouse(released,sizeof released);
        }
    }
    d->count=0;
    if(usb_hcd_disable_slot(d->slot)<0)return false;
    clear(d,sizeof *d);return true;
}
static bool attach(struct host_controller *h,struct host_device *d,unsigned port,
                   enum usb_speed speed) {
    if(usb_hcd_port_reset(h->hcd,port)<0)return false;
    if(usb_hcd_enable_slot(h->hcd,port,speed,&d->slot)<0)return false;
    d->port=port;
    if(usb_hcd_address_device(d->slot)<0)goto fail;
    uint8_t descriptor[18],config[CONFIG_BYTES];size_t actual=0;
    if(control(d->slot,0x80,6,0x0100,0,descriptor,8,&actual)<0 || actual!=8 ||
       descriptor[0]<18 || descriptor[1]!=1)goto fail;
    unsigned packet=descriptor[7];
    if(speed>=USB_SPEED_SUPER) {
        if(packet!=9)goto fail;
        packet=512;
    }
    if(usb_hcd_update_ep0(d->slot,(uint16_t)packet)<0)goto fail;
    if(control(d->slot,0x80,6,0x0100,0,descriptor,18,&actual)<0 || actual!=18 ||
       !descriptor[17])goto fail;
    if(control(d->slot,0x80,6,0x0200,0,config,9,&actual)<0 || actual!=9 ||
       config[0]<9 || config[1]!=2 || !config[5])goto fail;
    unsigned total=config[2]|(unsigned)config[3]<<8;
    if(total<9 || total>sizeof config ||
       control(d->slot,0x80,6,0x0200,0,config,(uint16_t)total,&actual)<0 ||
       actual!=total)goto fail;
    struct usb_hid_interface hid[INTERFACE_COUNT];
    int count=usb_hid_parse_configuration(config,total,hid,INTERFACE_COUNT);
    if(count<=0 || control(d->slot,0,9,config[5],0,NULL,0,&actual)<0)goto fail;
    for(int i=0;i<count;i++) {
        struct usb_hcd_endpoint ep;
        if(!endpoint_descriptor(config,total,&hid[i],&ep) ||
           (ep.max_packet_size&0x7ffU)<(hid[i].protocol==1?8U:3U))goto fail;
        /* SET_PROTOCOL is defined for boot interfaces. */
        if(control(d->slot,0x21,11,0,hid[i].interface_number,NULL,0,&actual)<0 ||
           usb_hcd_configure_endpoint(d->slot,&ep)<0)goto fail;
        struct hid_endpoint *e=&d->hid[d->count++];
        e->device=d;e->hid=hid[i];
        e->size=ep.max_packet_size&0x7ffU;
        if(e->size>sizeof e->report)e->size=sizeof e->report;
        if(usb_hcd_interrupt_submit(d->slot,hid[i].endpoint,e->report,e->size,
                                    report_done,e)<0)goto fail;
    }
    return true;
fail:
    d->failed=true;
    (void)detach(d);
    return false;
}
void usb_host_init(void) {
    if(initialized)return;
    initialized=true;
    unsigned n=0;
    for(size_t i=0;i<pci_device_count() && n<HOST_COUNT;i++) {
        const struct pci_device *p=pci_device_at(i);
        if(p->class_code!=0x0c || p->subclass!=3 || p->interface!=0x30)continue;
        struct usb_hcd *h=NULL;
        int rc=xhci_init(p,&h);
        if(rc<0) {
            /* A failed controller can still own DMA pages. Retain its handle. */
            if(h) {hosts[n].hcd=h;hosts[n].active=false;n++;}
            continue;
        }
        hosts[n].hcd=h;hosts[n].active=true;n++;
    }
}
void usb_host_poll(uint64_t ticks) {
    for(unsigned i=0;i<HOST_COUNT;i++) {
        struct host_controller *h=&hosts[i];
        if(!h->hcd || !h->active)continue;
        usb_hcd_poll(h->hcd);
        if(ticks<h->next_scan)continue;
        h->next_scan=ticks+SCAN_TICKS;
        unsigned ports=usb_hcd_port_count(h->hcd);
        if(ports>MAX_ROOT_PORTS)ports=MAX_ROOT_PORTS;
        for(unsigned j=0;j<DEVICE_COUNT;j++) {
            struct host_device *d=&h->devices[j];
            if(!d->slot)continue;
            struct usb_hcd_port_status status;
            if(d->failed || d->closing || usb_hcd_port_status(h->hcd,d->port,&status)<0 ||
               !status.connected)(void)detach(d);
        }
        /* Limit enumeration to one newly attached device per scan. */
        for(unsigned step=0;step<ports;step++) {
            unsigned port=(h->next_port+step)%ports+1;
            bool known=false;
            for(unsigned j=0;j<DEVICE_COUNT;j++)
                if(h->devices[j].slot && h->devices[j].port==port)known=true;
            if(known)continue;
            struct usb_hcd_port_status status;
            if(usb_hcd_port_status(h->hcd,port,&status)<0)continue;
            if(!status.connected) {h->retry_at[port-1]=0;continue;}
            if(status.speed==USB_SPEED_UNKNOWN || ticks<h->retry_at[port-1])continue;
            for(unsigned j=0;j<DEVICE_COUNT;j++)if(!h->devices[j].slot) {
                h->next_port=port%ports;
                if(!attach(h,&h->devices[j],port,status.speed))
                    h->retry_at[port-1]=ticks+RETRY_TICKS;
                return;
            }
        }
    }
}
