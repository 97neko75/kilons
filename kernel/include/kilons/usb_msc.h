#ifndef KILONS_USB_MSC_H
#define KILONS_USB_MSC_H
#include <kilons/usb_hcd.h>

/* USB Mass Storage Bulk-Only Transport, SCSI transparent, LUN 0. */
struct usb_msc_interface {
    uint8_t number,in,out;
};
struct usb_msc {
    struct usb_hcd_device *device;
    struct usb_msc_interface interface;
    uint32_t tag;
    unsigned sector_size,busy;
    int disk;
    bool online,writable;
};
/* Return 1 for a supported interface, 0 if absent, negative on malformed
 * descriptors. Endpoint packet information is obtained by the HCD caller. */
int usb_msc_parse(const uint8_t *config,size_t size,struct usb_msc_interface *);
/* Configure both bulk endpoints before calling attach. */
int usb_msc_attach(struct usb_msc *,struct usb_hcd_device *,
                   const struct usb_msc_interface *);
void usb_msc_detach(struct usb_msc *);
#endif
