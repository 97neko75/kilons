#include <kilons/usb_host.h>
#include <kilons/usb_hcd.h>
#include <kilons/usb_hid.h>
#include <kilons/usb_msc.h>
#include <kilons/kerrno.h>

/* Directly attached boot-protocol keyboards and mice. The xHCI controller
 * owns DMA; this layer owns descriptors, class state and report buffers. */
#define HOST_COUNT 2
#define DEVICE_COUNT 16
#define INTERFACE_COUNT 4
#define CONFIG_BYTES 4096
#define REPORT_BYTES 512
#define HID_DESCRIPTOR_BYTES 1024
#define SCAN_TICKS 10
#define RETRY_TICKS 500
#define MAX_ROOT_PORTS 255
struct host_device;
struct hid_endpoint {
    struct host_device *device;
    struct usb_hid_interface hid;
    struct usb_boot_keyboard keys;
    struct usb_boot_mouse mouse;
    struct usb_hid_layout layout;
    bool parsed;
    uint8_t report[REPORT_BYTES];
    size_t size;
};
struct host_device {
    struct usb_hcd_device *slot;
    unsigned port, count;
    struct host_device *parent;
    unsigned hub_ports,hub_type;
    uint64_t hub_ready;
    struct {uint64_t retry;bool resetting;} downstream[15];
    bool failed, closing;
    struct hid_endpoint hid[INTERFACE_COUNT];
    struct usb_msc storage;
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
static struct usb_hid_mux hid_mux;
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
    if(ep->parsed)(void)usb_hid_report(&hid_mux,&ep->layout,ep->report,actual);
    else if(ep->hid.protocol==1)(void)usb_hid_boot_keyboard(&hid_mux,&ep->keys,ep->report,actual);
    else (void)usb_hid_boot_mouse(&hid_mux,&ep->mouse,ep->report,actual);
    if(usb_hcd_interrupt_submit(d->slot,ep->hid.endpoint,ep->report,ep->size,
                                report_done,ep)<0)d->failed=true;
}
static bool endpoint_descriptor(const uint8_t *buf,size_t n,unsigned interface,
                                unsigned address,unsigned transfer_type,
                                struct usb_hcd_endpoint *out) {
    bool selected=false;
    for(size_t pos=0;pos+2<=n;) {
        unsigned len=buf[pos],type=buf[pos+1];
        if(len<2 || len>n-pos)return false;
        const uint8_t *p=buf+pos;
        if(type==4)selected=len>=9 && p[2]==interface && p[3]==0;
        if(type==5 && selected && len>=7 && p[2]==address && (p[3]&3)==transfer_type) {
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
static struct host_controller *owner(struct host_device *d) {
    for(unsigned i=0;i<HOST_COUNT;i++)for(unsigned j=0;j<DEVICE_COUNT;j++)
        if(&hosts[i].devices[j]==d)return &hosts[i];
    return NULL;
}
static bool detach(struct host_device *d) {
    if(!d->slot)return true;
    d->closing=true;
    struct host_controller *h=owner(d);
    if(h)for(unsigned i=0;i<DEVICE_COUNT;i++)
        if(h->devices[i].slot && h->devices[i].parent==d && !detach(&h->devices[i]))return false;
    usb_msc_detach(&d->storage);
    for(unsigned i=0;i<d->count;i++) {
        struct hid_endpoint *ep=&d->hid[i];
        if(ep->parsed)usb_hid_release(&hid_mux,&ep->layout);
        else if(ep->hid.protocol==1) {
            const uint8_t released[8]={0};
            (void)usb_hid_boot_keyboard(&hid_mux,&ep->keys,released,sizeof released);
        } else {
            const uint8_t released[3]={0};
            (void)usb_hid_boot_mouse(&hid_mux,&ep->mouse,released,sizeof released);
        }
    }
    d->count=0;
    if(usb_hcd_disable_slot(d->slot)<0)return false;
    clear(d,sizeof *d);return true;
}
static bool attach(struct host_controller *h,struct host_device *d,unsigned port,
                   enum usb_speed speed,struct host_device *parent,uint64_t ticks) {
    if(parent) {
        if(usb_hcd_enable_child(parent->slot,port,speed,&d->slot)<0)return false;
    } else {
        if(usb_hcd_port_reset(h->hcd,port)<0)return false;
        if(usb_hcd_enable_slot(h->hcd,port,speed,&d->slot)<0)return false;
    }
    d->port=port;d->parent=parent;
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
    struct usb_msc_interface storage={0};
    int mass=usb_msc_parse(config,total,&storage);
    bool hub=descriptor[4]==9;unsigned hub_interface=0;
    for(unsigned pos=0;pos+2<=total;) {
        unsigned len=config[pos];if(len<2 || len>total-pos)goto fail;
        if(config[pos+1]==4 && len>=9 && !config[pos+3] && config[pos+5]==9) {
            hub=true;hub_interface=config[pos+2];
        }
        pos+=len;
    }
    if(count<0 || mass<0 || (!count && !mass && !hub) ||
       control(d->slot,0,9,config[5],0,NULL,0,&actual)<0)goto fail;
    if(hub) {
        uint8_t hd[32];unsigned type=speed>=USB_SPEED_SUPER?0x2a:0x29;
        if(control(d->slot,0xa0,6,(uint16_t)(type<<8),0,hd,7,&actual)<0 ||
           actual<7 || hd[1]!=type || !hd[2] || hd[2]>15)goto fail;
        unsigned ports=hd[2],think=(hd[3]>>5)&3;
        bool multi=descriptor[6]==2 && speed==USB_SPEED_HIGH;
        if(multi && control(d->slot,1,11,1,hub_interface,NULL,0,&actual)<0)multi=false;
        if(usb_hcd_set_hub(d->slot,ports,multi,think)<0)goto fail;
        if(speed>=USB_SPEED_SUPER && parent &&
           control(d->slot,0x20,12,0,0,NULL,0,&actual)<0)goto fail;
        d->hub_ports=ports;d->hub_type=type;
        for(unsigned portno=1;portno<=ports;portno++)
            if(control(d->slot,0x23,3,8,(uint16_t)portno,NULL,0,&actual)<0)goto fail;
        d->hub_ready=ticks+((unsigned)hd[5]*2U+9U)/10U+1;
    }
    if(mass) {
        struct usb_hcd_endpoint in,out;
        if(!endpoint_descriptor(config,total,storage.number,storage.in,2,&in) ||
           !endpoint_descriptor(config,total,storage.number,storage.out,2,&out) ||
           usb_hcd_configure_endpoint(d->slot,&in)<0 ||
           usb_hcd_configure_endpoint(d->slot,&out)<0 ||
           usb_msc_attach(&d->storage,d->slot,&storage)<0)goto fail;
    }
    for(int i=0;i<count;i++) {
        struct usb_hcd_endpoint ep;
        if(!endpoint_descriptor(config,total,hid[i].interface_number,hid[i].endpoint,3,&ep))
            goto fail;
        struct hid_endpoint *e=&d->hid[d->count++];
        e->device=d;e->hid=hid[i];
        uint8_t desc[HID_DESCRIPTOR_BYTES];
        if(hid[i].report_length && hid[i].report_length<=sizeof desc &&
           control(d->slot,0x81,6,0x2200,hid[i].interface_number,desc,
                   hid[i].report_length,&actual)==0 && actual==hid[i].report_length)
            e->parsed=usb_hid_parse_report(&e->layout,desc,actual);
        if(e->parsed) {
            unsigned max=0;
            for(unsigned j=0;j<e->layout.report_count;j++) {
                unsigned bytes=(e->layout.bits[e->layout.ids[j]]+7U)/8U+e->layout.numbered;
                if(bytes>max)max=bytes;
            }
            if(!max || max>sizeof e->report)goto fail;
            e->size=max;
            /* Report protocol is the default after configuration. */
        } else {
            unsigned minimum=hid[i].protocol==1?8U:3U;
            if(hid[i].subclass!=1 || (hid[i].protocol!=1 && hid[i].protocol!=2) ||
               (ep.max_packet_size&0x7ffU)<minimum ||
               control(d->slot,0x21,11,0,hid[i].interface_number,NULL,0,&actual)<0)goto fail;
            e->size=ep.max_packet_size&0x7ffU;
        }
        if(e->size>sizeof e->report || e->size>(ep.max_packet_size&0x7ffU) ||
           usb_hcd_configure_endpoint(d->slot,&ep)<0)goto fail;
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
static struct host_device *at_port(struct host_controller *h,struct host_device *parent,unsigned port) {
    for(unsigned i=0;i<DEVICE_COUNT;i++)
        if(h->devices[i].slot && h->devices[i].parent==parent && h->devices[i].port==port)
            return &h->devices[i];
    return NULL;
}
static struct host_device *free_device(struct host_controller *h) {
    for(unsigned i=0;i<DEVICE_COUNT;i++)if(!h->devices[i].slot)return &h->devices[i];
    return NULL;
}
static bool hub_status(struct host_device *hub,unsigned port,uint16_t *status,uint16_t *change) {
    uint8_t b[4];size_t n;
    if(control(hub->slot,0xa3,0,0,(uint16_t)port,b,4,&n)<0 || n!=4)return false;
    *status=(uint16_t)(b[0]|b[1]<<8);*change=(uint16_t)(b[2]|b[3]<<8);
    return true;
}
static bool hub_feature(struct host_device *hub,unsigned port,unsigned feature,bool set) {
    return control(hub->slot,0x23,set?3:1,(uint16_t)feature,(uint16_t)port,NULL,0,NULL)>=0;
}
/* A reset is completed on a later poll. This keeps the controller and other
 * devices serviceable while a downstream port is stabilizing. */
static bool hub_scan(struct host_controller *h,struct host_device *hub,uint64_t ticks) {
    if(ticks<hub->hub_ready)return false;
    for(unsigned port=1;port<=hub->hub_ports;port++) {
        unsigned i=port-1;uint16_t status,change;
        if(!hub_status(hub,port,&status,&change))continue;
        struct host_device *child=at_port(h,hub,port);
        if(change&1U) {
            (void)hub_feature(hub,port,16,false);
            if(child && detach(child))child=NULL;
            hub->downstream[i].resetting=false;
        }
        for(unsigned bit=1;bit<=4;bit++)
            if(change&(1U<<bit))(void)hub_feature(hub,port,16+bit,false);
        if(!(status&1U)) {
            if(child)(void)detach(child);
            hub->downstream[i].resetting=false;hub->downstream[i].retry=0;continue;
        }
        if(child)continue;
        if(ticks<hub->downstream[i].retry)continue;
        if(!hub->downstream[i].resetting) {
            if(hub_feature(hub,port,4,true)) {
                hub->downstream[i].resetting=true;
                hub->downstream[i].retry=ticks+10;
            } else hub->downstream[i].retry=ticks+RETRY_TICKS;
            continue;
        }
        if(status&0x10U){hub->downstream[i].retry=ticks+10;continue;}
        hub->downstream[i].resetting=false;
        if(!(status&2U)){hub->downstream[i].retry=ticks+RETRY_TICKS;continue;}
        enum usb_speed speed=hub->hub_type==0x2a?USB_SPEED_SUPER:
            (status&(1U<<10))?USB_SPEED_HIGH:(status&(1U<<9))?USB_SPEED_LOW:USB_SPEED_FULL;
        /* USB 2 hub wPortStatus uses bit 9 for low speed, bit 10 for high. */
        struct host_device *free=free_device(h);if(!free)return false;
        if(!attach(h,free,port,speed,hub,ticks))hub->downstream[i].retry=ticks+RETRY_TICKS;
        return true;
    }
    return false;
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
            if(d->failed || d->closing){(void)detach(d);continue;}
            if(d->parent)continue;
            struct usb_hcd_port_status status;
            /* A disconnect and reconnect can occur between scans. The
             * connection-change bit identifies the old device even when
             * the port is already connected again. Retain a failed teardown
             * in its slot until the controller confirms it is disabled. */
            if(usb_hcd_port_status(h->hcd,d->port,&status)<0 || !status.connected ||
               (status.changes&USB_PORT_CHANGE_CONNECT))
                (void)detach(d);
        }
        bool scanned_hub=false;
        for(unsigned j=0;j<DEVICE_COUNT;j++) {
            struct host_device *d=&h->devices[j];
            if(d->slot && !d->closing && d->hub_ports && hub_scan(h,d,ticks)) {
                scanned_hub=true;break;
            }
        }
        if(scanned_hub)continue;
        for(unsigned step=0;step<ports;step++) {
            unsigned port=(h->next_port+step)%ports+1;
            if(at_port(h,NULL,port))continue;
            struct usb_hcd_port_status status;
            if(usb_hcd_port_status(h->hcd,port,&status)<0)continue;
            if(!status.connected){h->retry_at[port-1]=0;continue;}
            if(status.speed==USB_SPEED_UNKNOWN || ticks<h->retry_at[port-1])continue;
            struct host_device *free=free_device(h);if(!free)break;
            h->next_port=port%ports;
            if(!attach(h,free,port,status.speed,NULL,ticks))h->retry_at[port-1]=ticks+RETRY_TICKS;
            break;
        }
    }
}
