#ifndef KILONS_USB_HID_H
#define KILONS_USB_HID_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* USB HID boot interfaces. The caller selects the configuration and sends
 * SET_PROTOCOL(Boot) before delivering interrupt-IN reports. */
struct usb_hid_interface {
    uint8_t interface_number,alternate,protocol,endpoint,interval;
    uint16_t max_packet;
};
struct usb_boot_keyboard { uint8_t modifiers,keys[6]; };
/* Returns interface count, or a negative error on malformed descriptors or
 * insufficient output space. Only alternate setting zero is selected. */
int usb_hid_parse_configuration(const uint8_t *,size_t,struct usb_hid_interface *,size_t);
/* Return false for malformed reports. Keyboard rollover reports leave the
 * previous state intact. Each interface must retain its own keyboard state. */
bool usb_hid_boot_keyboard(struct usb_boot_keyboard *,const uint8_t *,size_t);
bool usb_hid_boot_mouse(const uint8_t *,size_t);
#endif
