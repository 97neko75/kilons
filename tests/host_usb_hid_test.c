#include <kilons/usb_hid.h>
#include <kilons/input.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned keys[32],count;
static int dx,dy,wheel;static unsigned buttons;
void keyboard_feed_scancode(uint8_t sc){assert(count<32);keys[count++]=sc;}
void input_pointer_relative(int x,int y,unsigned b,int w){dx=x;dy=y;buttons=b;wheel=w;}
int main(void) {
    const uint8_t config[]={
        9,2,50,0,2,1,0,0x80,50,
        9,4,0,0,1,3,1,1,0,9,0x21,0x11,1,0,1,0x22,63,0,7,5,0x81,3,8,0,10,
        9,4,1,0,1,3,1,2,0,7,5,0x82,3,4,0,8
    };
    struct usb_hid_interface interfaces[2];
    assert(usb_hid_parse_configuration(config,sizeof config,interfaces,2)==2);
    assert(interfaces[0].protocol==1 && interfaces[0].endpoint==0x81 && interfaces[0].max_packet==8);
    assert(interfaces[1].protocol==2 && interfaces[1].endpoint==0x82);
    assert(usb_hid_parse_configuration(config,sizeof config,interfaces,1)<0);
    assert(usb_hid_parse_configuration(config,sizeof config-1,interfaces,2)<0);
    uint8_t bad[sizeof config];memcpy(bad,config,sizeof bad);bad[9]=0;
    assert(usb_hid_parse_configuration(bad,sizeof bad,interfaces,2)<0);
    struct usb_hid_mux mux={0};
    struct usb_boot_keyboard s={0},other={0};
    uint8_t report[8]={2,0,4,0,0,0,0,0};
    assert(usb_hid_boot_keyboard(&mux,&s,report,8));
    assert(count==2 && keys[0]==0x2a && keys[1]==0x1e);
    report[0]=0;report[2]=1;
    assert(!usb_hid_boot_keyboard(&mux,&s,report,8) && s.keys[0]==4 && count==2);
    report[2]=0x4f;
    assert(usb_hid_boot_keyboard(&mux,&s,report,8));
    assert(count==6 && keys[2]==0x9e && keys[3]==0xaa && keys[4]==0xe0 && keys[5]==0x4d);
    uint8_t empty[8]={0},shared[8]={2,0,4,0,0,0,0,0};
    assert(usb_hid_boot_keyboard(&mux,&s,empty,8));
    count=0;
    assert(usb_hid_boot_keyboard(&mux,&s,shared,8));
    assert(usb_hid_boot_keyboard(&mux,&other,shared,8) && count==2);
    assert(usb_hid_boot_keyboard(&mux,&s,empty,8) && count==2);
    assert(usb_hid_boot_keyboard(&mux,&other,empty,8));
    assert(count==4 && keys[2]==0x9e && keys[3]==0xaa);
    struct usb_boot_mouse m={0},m2={0};
    uint8_t mouse[]={5,0xfe,3,0xff};
    assert(usb_hid_boot_mouse(&mux,&m,mouse,4) && dx==-2 && dy==3 && buttons==5 && wheel==-1);
    mouse[0]=0x19;
    assert(usb_hid_boot_mouse(&mux,&m,mouse,4) && buttons==0x19);
    assert(usb_hid_boot_mouse(&mux,&m2,mouse,4) && buttons==0x19);
    mouse[0]=0;
    assert(usb_hid_boot_mouse(&mux,&m,mouse,4) && buttons==0x19);
    assert(usb_hid_boot_mouse(&mux,&m2,mouse,4) && buttons==0);
    assert(!usb_hid_boot_mouse(&mux,&m,mouse,2));
    puts("USB HID descriptor and boot reports PASS");
}
