#ifndef KILONS_USB_HCD_H
#define KILONS_USB_HCD_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <kilons/pci.h>

/* Controller-independent interface. All calls use root port numbers starting
 * at 1. The caller serializes HCD calls. Callbacks run during poll, cancel,
 * slot disable or shutdown and may submit another interrupt transfer.
 * Defer slot and controller teardown until the callback returns. */
struct usb_hcd;
struct usb_hcd_device;
enum usb_speed {
    USB_SPEED_UNKNOWN=0, USB_SPEED_LOW, USB_SPEED_FULL, USB_SPEED_HIGH,
    USB_SPEED_SUPER, USB_SPEED_SUPER_PLUS
};
struct usb_hcd_port_status {
    bool connected,enabled,resetting;
    enum usb_speed speed;
    uint32_t changes; /* Latched PORTSC change bits, cleared when read here. */
};
/* USB setup packet, in host byte order. The HCD encodes it on the wire. */
struct usb_setup_packet {
    uint8_t request_type,request;
    uint16_t value,index,length;
};
/* Raw endpoint descriptor fields. max_packet_size includes the USB 2 high
 * bandwidth transaction bits. Only interrupt IN is supported beyond EP0.
 * max_burst is the SuperSpeed companion descriptor's bMaxBurst, or zero.
 * bytes_per_interval is its wBytesPerInterval, or zero if unavailable. */
struct usb_hcd_endpoint {
    uint8_t address,attributes,interval,max_burst;
    uint16_t max_packet_size,bytes_per_interval;
};
/* status is zero on success or a negative errno. actual may be short. */
typedef void (*usb_hcd_complete_fn)(void *context,int status,size_t actual);

/* On a failed start that cannot be halted, *out is a quarantined handle.
 * Retry xhci_shutdown on that handle to release its pinned DMA pages. */
int xhci_init(const struct pci_device *controller,struct usb_hcd **out);
int xhci_shutdown(struct usb_hcd *);
unsigned usb_hcd_port_count(const struct usb_hcd *);
int usb_hcd_port_status(struct usb_hcd *,unsigned port,struct usb_hcd_port_status *);
int usb_hcd_port_reset(struct usb_hcd *,unsigned port);
void usb_hcd_poll(struct usb_hcd *);
int usb_hcd_enable_slot(struct usb_hcd *,unsigned port,enum usb_speed,
                        struct usb_hcd_device **out);
int usb_hcd_address_device(struct usb_hcd_device *);
/* max_packet is the decoded byte count, including 512 for SuperSpeed. */
int usb_hcd_update_ep0(struct usb_hcd_device *,uint16_t max_packet);
int usb_hcd_configure_endpoint(struct usb_hcd_device *,const struct usb_hcd_endpoint *);
/* Synchronous control transfer. timeout_ms must be 1..30000. */
int usb_hcd_control(struct usb_hcd_device *,const struct usb_setup_packet *,
                    void *buffer,size_t length,size_t *actual,uint32_t timeout_ms);
/* One outstanding interrupt IN transfer per endpoint. Buffer stays owned by
 * the caller until its callback. Transfers are limited to 4096 bytes. */
int usb_hcd_interrupt_submit(struct usb_hcd_device *,uint8_t endpoint,
                             void *buffer,size_t length,usb_hcd_complete_fn,void *);
int usb_hcd_cancel(struct usb_hcd_device *,uint8_t endpoint);
int usb_hcd_disable_slot(struct usb_hcd_device *);
#endif
