#include <kilons/input.h>
#include <kilons/kerrno.h>
#include <kilons/irq_guard.h>
#define EVENTS 512U
static struct kilons_input_event queue[EVENTS];
static unsigned head,tail;
static bool grabbed,extended,dropped;
static uint8_t packet[4];static unsigned packet_pos,buttons,usb_buttons,pause_left,mouse_id;
static uint64_t now;
void input_set_ticks(uint64_t ticks) {now=ticks>UINT64_MAX/10000000ULL?UINT64_MAX:ticks*10000000ULL;}
bool input_open(void) {
    uint64_t f=kilons_irq_save();bool ok=!grabbed;
    if(ok){grabbed=true;head=tail=0;dropped=false;extended=false;packet_pos=buttons=usb_buttons=pause_left=0;}
    kilons_irq_restore(f);return ok;
}
void input_close(void) {
    uint64_t f=kilons_irq_save();grabbed=false;head=tail=0;dropped=false;
    kilons_irq_restore(f);
}
bool input_grabbed(void) {return grabbed;}
bool input_ready(void) {return grabbed && (head!=tail || dropped);}
void input_mouse_mode(unsigned id) {
    mouse_id=(id==3 || id==4)?id:0;
    packet_pos=buttons=0;
}
static void event(unsigned type,unsigned code,int value) {
    if(!grabbed)return;
    unsigned next=(head+1U)%EVENTS;
    if(next==tail){tail=head;dropped=true;}
    queue[head]=(struct kilons_input_event){now,(uint16_t)type,(uint16_t)code,value};
    head=next;
}
void input_pointer_relative(int dx,int dy,unsigned next,int wheel) {
    uint64_t flags=kilons_irq_save();
    unsigned old=buttons|usb_buttons;
    usb_buttons=next&31U;
    unsigned combined=buttons|usb_buttons;
    if(dx)event(EV_REL,REL_X,dx);
    if(dy)event(EV_REL,REL_Y,dy);
    if(wheel)event(EV_REL,REL_WHEEL,wheel);
    for(unsigned i=0;i<5;i++)if((old^combined)&(1U<<i))
        event(EV_KEY,BTN_LEFT+i,(combined>>i)&1U);
    event(EV_SYN,SYN_REPORT,0);
    kilons_irq_restore(flags);
}
int input_read(void *dst,size_t size) {
    if(!dst || size<sizeof(queue[0]))return -K_EINVAL;
    uint64_t f=kilons_irq_save();size_t count=size/sizeof(queue[0]),n=0;
    struct kilons_input_event *out=dst;
    if(dropped && n<count) {
        out[n++]=(struct kilons_input_event){now,EV_SYN,SYN_DROPPED,0};dropped=false;
    }
    while(n<count && tail!=head){out[n++]=queue[tail];tail=(tail+1U)%EVENTS;}
    kilons_irq_restore(f);
    return n?(int)(n*sizeof(queue[0])):-K_EAGAIN;
}
static unsigned extended_code(unsigned code) {
    switch(code) {
    case 0x1c:return 96;case 0x1d:return KINPUT_KEY_RIGHTCTRL;case 0x35:return 98;
    case 0x37:return 99;case 0x38:return 100;case 0x47:return KINPUT_KEY_HOME;
    case 0x48:return KINPUT_KEY_UP;case 0x49:return 104;case 0x4b:return KINPUT_KEY_LEFT;
    case 0x4d:return KINPUT_KEY_RIGHT;case 0x4f:return KINPUT_KEY_END;case 0x50:return KINPUT_KEY_DOWN;
    case 0x51:return 109;case 0x52:return 110;case 0x53:return KINPUT_KEY_DELETE;
    case 0x5b:return 125;case 0x5c:return 126;case 0x5d:return 127;
    default:return 0;
    }
}
void input_key_scancode(uint8_t sc) {
    /* The Pause sequence contains a second E1 byte. Consume it as part
       of the original sequence before interpreting any new prefixes. */
    if(pause_left){pause_left--;return;}
    if(sc==0xe0){extended=true;return;}
    /* Ignore the six-byte Pause sequence, which has no release code. */
    if(sc==0xe1){pause_left=5;extended=false;return;}
    unsigned code=sc&0x7fU;
    if(extended){code=extended_code(code);extended=false;}
    if(!code)return;
    event(EV_KEY,code,(sc&0x80U)?0:1);event(EV_SYN,SYN_REPORT,0);
}
void input_mouse_byte(uint8_t byte) {
    if(!packet_pos && !(byte&8U))return;
    packet[packet_pos++]=byte;
    if(packet_pos<(mouse_id?4u:3u))return;
    packet_pos=0;
    unsigned next=packet[0]&7U;
    /* Overflow indicates an unreliable delta, while button state remains valid. */
    if(!(packet[0]&0xc0U)) {
        int dx=(int)packet[1]-((packet[0]&0x10U)?256:0);
        int dy=(int)packet[2]-((packet[0]&0x20U)?256:0);
        if(dx)event(EV_REL,REL_X,dx);
        if(dy)event(EV_REL,REL_Y,-dy);
        if(mouse_id) {
            int wheel=mouse_id==4?((packet[3]&15)^8)-8:(int)(int8_t)packet[3];
            if(wheel)event(EV_REL,REL_WHEEL,-wheel);
        }
    }
    if(mouse_id==4)next|=(unsigned)(packet[3]&0x30U)>>1;
    unsigned old=buttons|usb_buttons,combined=next|usb_buttons;
    for(unsigned i=0;i<5;i++)if((combined^old)&(1U<<i))
        event(EV_KEY,BTN_LEFT+i,(combined>>i)&1U);
    buttons=next;
    event(EV_SYN,SYN_REPORT,0);
}
