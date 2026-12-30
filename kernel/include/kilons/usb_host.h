#ifndef KILONS_USB_HOST_H
#define KILONS_USB_HOST_H
#include <kilons/pci.h>
/* Serialized by the bootstrap CPU. Poll from the dispatcher, never an IRQ. */
void usb_host_init(void);
void usb_host_poll(uint64_t ticks);
#endif
