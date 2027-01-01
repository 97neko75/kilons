#include <kilons/usb_hid.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned scans[32],count,buttons;static int dx,dy,wheel;
void keyboard_feed_scancode(uint8_t s){assert(count<32);scans[count++]=s;}
void input_pointer_relative(int x,int y,unsigned b,int w){dx=x;dy=y;buttons=b;wheel=w;}
int main(void) {
    /* Report 1 keyboard with 8 modifier bits and six array entries. */
    const uint8_t keyboard[]={
        0x05,1,0x09,6,0xa1,1,0x85,1,0x05,7,0x19,0xe0,0x29,0xe7,
        0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,0x75,8,0x95,1,0x81,1,
        0x19,0,0x29,0x65,0x15,0,0x25,0x65,0x75,8,0x95,6,0x81,0,0xc0};
    struct usb_hid_layout l;struct usb_hid_mux m={0};
    assert(usb_hid_parse_report(&l,keyboard,sizeof keyboard));
    uint8_t r[]={1,2,0,4,0,0,0,0,0};
    assert(usb_hid_report(&m,&l,r,sizeof r) && count==2 && scans[0]==0x1e && scans[1]==0x2a);
    r[3]=1;assert(!usb_hid_report(&m,&l,r,sizeof r) && count==2);
    usb_hid_release(&m,&l);assert(count==4 && !m.keys[4] && !m.keys[0xe1]);
    /* Report 2 mouse, packed buttons and signed 12-bit axes. */
    const uint8_t mouse[]={0x05,1,0x09,2,0xa1,1,0x85,2,0x09,1,0xa1,0,
        0x05,9,0x19,1,0x29,3,0x15,0,0x25,1,0x75,1,0x95,3,0x81,2,
        0x75,5,0x95,1,0x81,1,0x05,1,0x09,0x30,0x09,0x31,
        0x16,0,0xf8,0x26,0xff,7,0x75,12,0x95,2,0x81,6,0xc0,0xc0};
    assert(usb_hid_parse_report(&l,mouse,sizeof mouse));
    const uint8_t mr[]={2,5,0xfe,0x3f,0}; /* x=-2, y=3 */
    assert(usb_hid_report(&m,&l,mr,sizeof mr) && dx==-2 && dy==3 && buttons==5 && wheel==0);
    assert(!usb_hid_report(&m,&l,mr,sizeof mr-1));
    usb_hid_release(&m,&l);assert(!buttons);
    for(size_t i=0;i<sizeof mouse;i++) {
        struct usb_hid_layout tmp;
        (void)usb_hid_parse_report(&tmp,mouse,i);
    }
    puts("USB HID report IDs / packed axes / rollover / release PASS");
}
