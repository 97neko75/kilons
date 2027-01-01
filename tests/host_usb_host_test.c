/* Exercise HID enumeration and hotplug against a synthetic USB HCD. */
#include <kilons/usb_host.h>
#include <kilons/usb_hcd.h>
#include <kilons/input.h>
#include <kilons/keyboard.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct usb_hcd { int unused; };
struct usb_hcd_device {
    unsigned port;
    usb_hcd_complete_fn callback;
    void *context,*buffer;
    size_t size;
    bool active;
};
static struct usb_hcd controller;
static struct usb_hcd_device slots[3];
static const struct pci_device pci={.class_code=0x0c,.subclass=3,.interface=0x30};
static bool plugged[3]={false,true,true},broken,fail_disable;
static uint32_t changes[3];
static unsigned resets[3],disabled,scancodes,buttons;
static const uint8_t keyboard[]={
    9,2,34,0,1,1,0,0x80,50,9,4,0,0,1,3,1,1,0,
    9,0x21,0x11,1,0,1,0x22,63,0,7,5,0x81,3,8,0,10
};
static const uint8_t mouse[]={
    9,2,34,0,1,1,0,0x80,50,9,4,0,0,1,3,1,2,0,
    9,0x21,0x11,1,0,1,0x22,50,0,7,5,0x81,3,4,0,10
};
size_t pci_device_count(void) {return 1;}
const struct pci_device *pci_device_at(size_t n) {return n?NULL:&pci;}
int xhci_init(const struct pci_device *p,struct usb_hcd **out) {
    assert(p==&pci);*out=&controller;return 0;
}
unsigned usb_hcd_port_count(const struct usb_hcd *h) {assert(h==&controller);return 2;}
int usb_hcd_port_status(struct usb_hcd *h,unsigned p,struct usb_hcd_port_status *out) {
    assert(h==&controller && p>0 && p<=2);
    *out=(struct usb_hcd_port_status){.connected=plugged[p],.speed=USB_SPEED_FULL,
                                      .changes=changes[p]};changes[p]=0;return 0;
}
int usb_hcd_port_reset(struct usb_hcd *h,unsigned p) {assert(h==&controller);resets[p]++;return 0;}
int usb_hcd_enable_slot(struct usb_hcd *h,unsigned p,enum usb_speed speed,
                        struct usb_hcd_device **out) {
    assert(h==&controller && speed==USB_SPEED_FULL && !slots[p].active);
    slots[p]=(struct usb_hcd_device){.port=p,.active=true};*out=&slots[p];return 0;
}
int usb_hcd_enable_child(struct usb_hcd_device *p,unsigned n,enum usb_speed s,struct usb_hcd_device **out) {
    (void)p;(void)n;(void)s;(void)out;return -1;
}
int usb_hcd_set_hub(struct usb_hcd_device *p,unsigned n,bool multi,unsigned think) {
    (void)p;(void)n;(void)multi;(void)think;return -1;
}
int usb_hcd_address_device(struct usb_hcd_device *d) {assert(d->active);return 0;}
int usb_hcd_update_ep0(struct usb_hcd_device *d,uint16_t n) {assert(d->active && n==8);return 0;}
int usb_hcd_configure_endpoint(struct usb_hcd_device *d,const struct usb_hcd_endpoint *e) {
    assert(d->active && e->address==0x81);return 0;
}
int usb_hcd_control(struct usb_hcd_device *d,const struct usb_setup_packet *s,
                    void *buf,size_t n,size_t *actual,uint32_t timeout) {
    assert(d->active && timeout==1000);*actual=0;
    if(broken && d->port==1)return -1;
    if(s->request_type==0x81 && s->request==6 && s->value==0x2200)return -1; /* boot fallback */
    if(s->request_type==0x80 && s->request==6) {
        if(s->value==0x0100) {
            uint8_t desc[18]={18,1,0,2,0,0,0,8};desc[17]=1;
            assert(n<=sizeof desc);memcpy(buf,desc,n);
        } else {
            assert(s->value==0x0200 && n<=sizeof keyboard);
            memcpy(buf,d->port==1?keyboard:mouse,n);
        }
        *actual=n;
    } else assert((s->request_type==0 && s->request==9) ||
                  (s->request_type==0x21 && s->request==11));
    return 0;
}
int usb_hcd_interrupt_submit(struct usb_hcd_device *d,uint8_t ep,void *buf,size_t size,
                             usb_hcd_complete_fn cb,void *ctx) {
    assert(d->active && ep==0x81 && size==(d->port==1?8:4));
    d->callback=cb;d->context=ctx;d->buffer=buf;d->size=size;return 0;
}
int usb_hcd_bulk(struct usb_hcd_device *d,uint8_t ep,void *buf,size_t n,size_t *actual,uint32_t timeout) {
    (void)d;(void)ep;(void)buf;(void)n;(void)timeout;*actual=0;return -1;
}
int usb_hcd_disable_slot(struct usb_hcd_device *d) {
    assert(d->active);
    if(fail_disable && d->port==1)return -1;
    d->active=false;disabled++;
    if(d->callback)d->callback(d->context,-1,0);
    return 0;
}
void usb_hcd_poll(struct usb_hcd *h) {assert(h==&controller);}
void keyboard_feed_scancode(uint8_t sc) {
    if(scancodes==0)assert(sc==0x1e);
    else if(scancodes==1)assert(sc==0x9e);
    else assert(0);
    scancodes++;
}
void input_pointer_relative(int x,int y,unsigned b,int w) {
    (void)x;(void)y;(void)w;buttons=b;
}
int main(void) {
    usb_host_init();usb_host_init();
    usb_host_poll(0);usb_host_poll(10);
    assert(slots[1].active && slots[2].active);
    uint8_t key[8]={0,0,4},mouse_report[4]={1,3,2,0};
    memcpy(slots[1].buffer,key,8);slots[1].callback(slots[1].context,0,8);
    memcpy(slots[2].buffer,mouse_report,4);slots[2].callback(slots[2].context,0,4);
    assert(scancodes==1 && buttons==1);
    plugged[1]=plugged[2]=false;usb_host_poll(20);
    assert(disabled==2 && scancodes==2 && buttons==0);
    /* A failed device is backed off while the other port can still attach. */
    plugged[1]=plugged[2]=true;broken=true;usb_host_poll(30);
    usb_host_poll(40);assert(!slots[1].active && slots[2].active);
    unsigned attempts=resets[1];usb_host_poll(50);assert(resets[1]==attempts);
    broken=false;usb_host_poll(540);assert(slots[1].active);
    /* A device can be unplugged and replaced between two scans. The
     * controller still reports connected, but the old slot must be retired.
     * A failed disable must keep that slot quarantined until a later poll. */
    unsigned old_resets=resets[1],old_disabled=disabled;
    changes[1]=USB_PORT_CHANGE_CONNECT;fail_disable=true;
    usb_host_poll(550);assert(slots[1].active && resets[1]==old_resets);
    usb_host_poll(560);assert(resets[1]==old_resets && disabled==old_disabled);
    fail_disable=false;usb_host_poll(570);
    assert(slots[1].active && resets[1]==old_resets+1 && disabled==old_disabled+1);
    puts("USB host enumeration / hotplug / reconnect / failed teardown / retry PASS");
    return 0;
}
