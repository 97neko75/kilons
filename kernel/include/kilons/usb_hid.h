#ifndef KILONS_USB_HID_H
#define KILONS_USB_HID_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* USB HID boot interfaces. The caller selects the configuration and sends
 * SET_PROTOCOL(Boot) before delivering interrupt-IN reports. */
struct usb_hid_interface {
    uint8_t interface_number,alternate,protocol,endpoint,interval;
    uint16_t max_packet,report_length;
    uint8_t subclass;
};
struct usb_boot_keyboard { uint8_t modifiers,keys[6]; };
struct usb_boot_mouse { uint8_t buttons; };
/* Aggregate state across USB interfaces. A release on one keyboard or mouse
 * must not release the same control held on another device. */
struct usb_hid_mux { uint8_t keys[256],buttons[5]; };
/* Returns interface count, or a negative error on malformed descriptors or
 * insufficient output space. Only alternate setting zero is selected. */
int usb_hid_parse_configuration(const uint8_t *,size_t,struct usb_hid_interface *,size_t);
/* Return false for malformed reports. Keyboard rollover reports leave the
 * previous state intact. Each interface must retain its own keyboard state. */
bool usb_hid_boot_keyboard(struct usb_hid_mux *,struct usb_boot_keyboard *,const uint8_t *,size_t);
bool usb_hid_boot_mouse(struct usb_hid_mux *,struct usb_boot_mouse *,const uint8_t *,size_t);
/* Bounded HID report descriptor parser. Offsets exclude the report ID byte.
 * Unknown usages are skipped while their bits still count toward the report. */
#define USB_HID_FIELDS 96U
#define USB_HID_REPORTS 8U
struct usb_hid_field {
    uint16_t bit, count, usage_min, usage_max;
    uint8_t size, id, kind, array, usage_count;
    uint16_t usages[16];
    int32_t logical_min;
};
struct usb_hid_layout {
    struct usb_hid_field fields[USB_HID_FIELDS];
    uint16_t bits[256];
    uint8_t ids[USB_HID_REPORTS],key_state[USB_HID_REPORTS][32],buttons[USB_HID_REPORTS];
    unsigned fields_count,report_count;
    bool numbered;
};
bool usb_hid_parse_report(struct usb_hid_layout *,const uint8_t *,size_t);
bool usb_hid_report(struct usb_hid_mux *,struct usb_hid_layout *,const uint8_t *,size_t);
void usb_hid_release(struct usb_hid_mux *,struct usb_hid_layout *);
#endif
