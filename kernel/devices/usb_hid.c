#include <kilons/usb_hid.h>
#include <kilons/keyboard.h>
#include <kilons/input.h>
#include <kilons/kerrno.h>

/* HID usage page 0x07 to translated PS/2 set 1. Zero denotes an unsupported
 * usage. Bit 7 in this table denotes the E0 prefix, not the release bit. */
static const uint8_t scan[256]={
    [0x04]=0x1e,[0x05]=0x30,[0x06]=0x2e,[0x07]=0x20,[0x08]=0x12,
    [0x09]=0x21,[0x0a]=0x22,[0x0b]=0x23,[0x0c]=0x17,[0x0d]=0x24,
    [0x0e]=0x25,[0x0f]=0x26,[0x10]=0x32,[0x11]=0x31,[0x12]=0x18,
    [0x13]=0x19,[0x14]=0x10,[0x15]=0x13,[0x16]=0x1f,[0x17]=0x14,
    [0x18]=0x16,[0x19]=0x2f,[0x1a]=0x11,[0x1b]=0x2d,[0x1c]=0x15,[0x1d]=0x2c,
    [0x1e]=0x02,[0x1f]=0x03,[0x20]=0x04,[0x21]=0x05,[0x22]=0x06,
    [0x23]=0x07,[0x24]=0x08,[0x25]=0x09,[0x26]=0x0a,[0x27]=0x0b,
    [0x28]=0x1c,[0x29]=0x01,[0x2a]=0x0e,[0x2b]=0x0f,[0x2c]=0x39,
    [0x2d]=0x0c,[0x2e]=0x0d,[0x2f]=0x1a,[0x30]=0x1b,[0x31]=0x2b,
    [0x33]=0x27,[0x34]=0x28,[0x35]=0x29,[0x36]=0x33,[0x37]=0x34,[0x38]=0x35,
    [0x39]=0x3a,[0x3a]=0x3b,[0x3b]=0x3c,[0x3c]=0x3d,[0x3d]=0x3e,
    [0x3e]=0x3f,[0x3f]=0x40,[0x40]=0x41,[0x41]=0x42,[0x42]=0x43,
    [0x43]=0x44,[0x44]=0x57,[0x45]=0x58,[0x47]=0x46,
    [0x49]=0xd2,[0x4a]=0xc7,[0x4b]=0xc9,[0x4c]=0xd3,[0x4d]=0xcf,
    [0x4e]=0xd1,[0x4f]=0xcd,[0x50]=0xcb,[0x51]=0xd0,[0x52]=0xc8,
    [0x53]=0x45,[0x54]=0xb5,[0x55]=0x37,[0x56]=0x4a,[0x57]=0x4e,[0x58]=0x9c,
    [0x59]=0x4f,[0x5a]=0x50,[0x5b]=0x51,[0x5c]=0x4b,[0x5d]=0x4c,
    [0x5e]=0x4d,[0x5f]=0x47,[0x60]=0x48,[0x61]=0x49,[0x62]=0x52,[0x63]=0x53,
    [0x65]=0xdd,[0xe0]=0x1d,[0xe1]=0x2a,[0xe2]=0x38,[0xe3]=0xdb,
    [0xe4]=0x9d,[0xe5]=0x36,[0xe6]=0xb8,[0xe7]=0xdc
};
static void key(struct usb_hid_mux *mux,unsigned usage,bool down) {
    if(down) {
        if(mux->keys[usage]==UINT8_MAX)return;
        if(mux->keys[usage]++ != 0)return;
    } else {
        if(!mux->keys[usage] || --mux->keys[usage])return;
    }
    uint8_t s=scan[usage];
    if(!s)return;
    if(s&0x80U)keyboard_feed_scancode(0xe0);
    keyboard_feed_scancode((uint8_t)((s&0x7fU)|(down?0:0x80U)));
}
static bool contains(const uint8_t keys[6],uint8_t k) {
    for(unsigned i=0;i<6;i++)if(keys[i]==k)return true;
    return false;
}
bool usb_hid_boot_keyboard(struct usb_hid_mux *mux,struct usb_boot_keyboard *state,const uint8_t *r,size_t n) {
    if(!mux || !state || !r || n<8)return false;
    for(unsigned i=2;i<8;i++)if((r[i]>=1 && r[i]<=3) || r[i]>=0xe0)return false;
    for(unsigned i=0;i<6;i++)if(state->keys[i] && !contains(r+2,state->keys[i])) {
        bool duplicate=false;
        for(unsigned j=0;j<i;j++)if(state->keys[j]==state->keys[i])duplicate=true;
        if(!duplicate)key(mux,state->keys[i],false);
    }
    for(unsigned i=0;i<8;i++)if((state->modifiers^r[0])&(1u<<i))
        key(mux,0xe0+i,(r[0]&(1u<<i))!=0);
    for(unsigned i=2;i<8;i++) {
        uint8_t k=r[i];
        if(k && !contains(state->keys,k)) {
            bool duplicate=false;
            for(unsigned j=2;j<i;j++)if(r[j]==k)duplicate=true;
            if(!duplicate)key(mux,k,true);
        }
    }
    state->modifiers=r[0];
    for(unsigned i=0;i<6;i++)state->keys[i]=r[i+2];
    return true;
}
bool usb_hid_boot_mouse(struct usb_hid_mux *mux,struct usb_boot_mouse *state,const uint8_t *r,size_t n) {
    if(!mux || !state || !r || n<3)return false;
    /* Boot mice have three standard buttons. Some also report buttons
       four and five in the remaining bits of the first byte. */
    unsigned next=r[0]&31U,combined=0;
    for(unsigned i=0;i<5;i++) {
        unsigned bit=1U<<i;
        if((next^state->buttons)&bit) {
            if(next&bit) {if(mux->buttons[i]!=UINT8_MAX)mux->buttons[i]++;}
            else if(mux->buttons[i])mux->buttons[i]--;
        }
        if(mux->buttons[i])combined|=bit;
    }
    state->buttons=(uint8_t)next;
    input_pointer_relative((int8_t)r[1],(int8_t)r[2],combined,n>=4?(int8_t)r[3]:0);
    return true;
}
int usb_hid_parse_configuration(const uint8_t *p,size_t n,struct usb_hid_interface *out,size_t cap) {
    if(!p || n<9 || p[0]<9 || p[1]!=2 || (!out && cap))return -K_EINVAL;
    size_t total=(size_t)p[2]|(size_t)p[3]<<8;
    if(total<p[0] || total>n)return -K_EINVAL;
    size_t count=0;bool candidate=false,found=false;
    struct usb_hid_interface cur={0};
    for(size_t pos=0;pos<total;) {
        if(total-pos<2 || p[pos]<2 || p[pos]>total-pos)return -K_EINVAL;
        const uint8_t *d=p+pos;unsigned len=d[0],type=d[1];
        if(type==4) {
            if(len<9)return -K_EINVAL;
            candidate=d[3]==0 && d[5]==3 && (d[6]==0 || (d[6]==1 && d[7]<=2));
            found=false;
            if(candidate)cur=(struct usb_hid_interface){.interface_number=d[2],
                .alternate=d[3],.protocol=d[7],.subclass=d[6]};
        } else if(type==0x21 && candidate && !found) {
            if(len<6 || (unsigned)d[5]*3U+6U>len)return -K_EINVAL;
            for(unsigned i=0;i<d[5];i++)if(d[6+3*i]==0x22)
                cur.report_length=(uint16_t)(d[7+3*i]|(uint16_t)d[8+3*i]<<8);
        } else if(type==5 && candidate && !found) {
            if(len<7)return -K_EINVAL;
            uint16_t packet=(uint16_t)(d[4]|(uint16_t)d[5]<<8);
            if((d[2]&0x80U) && (d[2]&15U) && (d[3]&3U)==3 && (packet&0x7ffU)) {
                if(count==cap)return -K_ENOSPC;
                cur.endpoint=d[2];cur.interval=d[6];cur.max_packet=packet&0x7ffU;
                out[count++]=cur;found=true;
            }
        }
        pos+=len;
    }
    return (int)count;
}

enum { HID_KEY=1,HID_BUTTON,HID_X,HID_Y,HID_WHEEL };
struct hid_global {uint32_t page,size,count;int32_t min;uint8_t id;};
static uint32_t item_u(const uint8_t *p,unsigned n) {
    uint32_t v=0;for(unsigned i=0;i<n;i++)v|=(uint32_t)p[i]<<(8*i);return v;
}
static int32_t item_s(uint32_t v,unsigned n) {
    if(n && n<4 && (v&(1U<<(n*8-1))))v|=UINT32_MAX<<(n*8);
    return (int32_t)v;
}
static bool report_id(struct usb_hid_layout *l,uint8_t id) {
    for(unsigned i=0;i<l->report_count;i++)if(l->ids[i]==id)return true;
    if(l->report_count==USB_HID_REPORTS)return false;
    l->ids[l->report_count++]=id;return true;
}
static bool field_add(struct usb_hid_layout *l,const struct hid_global *g,
                      const uint16_t *us,unsigned nu,uint16_t lo,uint16_t hi,
                      unsigned kind,bool array) {
    if(l->fields_count==USB_HID_FIELDS || g->size>32 || g->count>256)return false;
    struct usb_hid_field *f=&l->fields[l->fields_count++];
    *f=(struct usb_hid_field){.bit=l->bits[g->id],.count=g->count,.size=g->size,
        .id=g->id,.kind=kind,.array=array,.usage_min=lo,.usage_max=hi,
        .logical_min=g->min,.usage_count=nu};
    for(unsigned i=0;i<nu;i++)f->usages[i]=us[i];
    return true;
}
/* Parse short items, including global push/pop and nested collections. */
bool usb_hid_parse_report(struct usb_hid_layout *l,const uint8_t *p,size_t n) {
    if(!l || !p || !n || n>4096)return false;
    *l=(struct usb_hid_layout){0};
    struct hid_global g={0},stack[8];unsigned sp=0,depth=0;
    uint16_t usages[16],lo=0,hi=0;unsigned nu=0;
    bool keyboard=false,mouse=false,app[16]={0};unsigned kind[16]={0};
    for(size_t pos=0;pos<n;) {
        uint8_t prefix=p[pos++];
        if(prefix==0xfe) {
            if(n-pos<2 || p[pos]>n-pos-2)return false;
            pos+=2+p[pos];continue;
        }
        unsigned sz=prefix&3U;if(sz==3)sz=4;
        if(sz>n-pos)return false;
        uint32_t val=item_u(p+pos,sz);pos+=sz;
        unsigned type=(prefix>>2)&3U,tag=prefix>>4;
        if(type==1) {
            switch(tag) {
            case 0:g.page=val;break;
            case 1:g.min=item_s(val,sz);break;
            case 7:g.size=val;break;
            case 8:
                if(!val || val>255 || l->bits[0])return false;
                g.id=(uint8_t)val;l->numbered=true;break;
            case 9:g.count=val;break;
            case 10:if(sp==8)return false;stack[sp++]=g;break;
            case 11:if(!sp)return false;g=stack[--sp];break;
            default:break;
            }
        } else if(type==2) {
            if(tag==0) {
                if(nu==16 || val>65535)return false;
                usages[nu++]=(uint16_t)val;
            } else if(tag==1) {if(val>65535)return false;lo=(uint16_t)val;}
            else if(tag==2) {if(val>65535)return false;hi=(uint16_t)val;}
        } else if(type==0) {
            if(tag==10) {
                if(depth==16)return false;
                unsigned parent=depth?kind[depth-1]:0;
                bool in=depth?app[depth-1]:false;
                unsigned k=parent;
                if((val&255)==1 && g.page==1 && nu) {
                    k=usages[0]==6?HID_KEY:usages[0]==2?HID_X:0;
                    in=k!=0;
                }
                app[depth]=in;kind[depth++]=k;
            } else if(tag==12) {if(!depth)return false;depth--;}
            else if(tag==8) {
                if(!g.size || !g.count || g.size>32 || g.count>256 ||
                   (uint64_t)l->bits[g.id]+(uint64_t)g.size*g.count>4096 ||
                   !report_id(l,g.id))return false;
                bool constant=(val&1)!=0,variable=(val&2)!=0,relative=(val&4)!=0;
                unsigned active=depth?kind[depth-1]:0;
                if(!constant && active==HID_KEY && g.page==7) {
                    keyboard=true;
                    if(!field_add(l,&g,usages,nu,lo,hi,HID_KEY,!variable))return false;
                } else if(!constant && active==HID_X && g.page==9 && variable) {
                    mouse=true;
                    if(!field_add(l,&g,usages,nu,lo,hi,HID_BUTTON,false))return false;
                } else if(!constant && active==HID_X && g.page==1 && variable && relative) {
                    /* Axis usages may share a single main item. */
                    for(unsigned i=0;i<g.count;i++) {
                        unsigned u=i<nu?usages[i]:(hi>=lo && lo && i<=(unsigned)(hi-lo)?lo+i:0);
                        unsigned k=u==0x30?HID_X:u==0x31?HID_Y:u==0x38?HID_WHEEL:0;
                        if(!k)continue;
                        struct hid_global one=g;one.count=1;
                        uint16_t saved=l->bits[g.id];l->bits[g.id]=(uint16_t)(saved+i*g.size);
                        if(!field_add(l,&one,0,0,0,0,k,false))return false;
                        l->bits[g.id]=saved;mouse=true;
                    }
                }
                l->bits[g.id]+=(uint16_t)(g.size*g.count);
            }
            nu=0;lo=hi=0;
        }
    }
    return !depth && !sp && (keyboard || mouse) && l->report_count &&
        (!l->numbered || !l->bits[0]);
}
static uint32_t bits_at(const uint8_t *p,unsigned bit,unsigned size) {
    uint32_t v=0;for(unsigned i=0;i<size;i++)v|=(uint32_t)((p[(bit+i)/8]>>((bit+i)%8))&1U)<<i;
    return v;
}
static unsigned field_usage(const struct usb_hid_field *f,unsigned i) {
    if(i<f->usage_count)return f->usages[i];
    if(f->usage_min && f->usage_max>=f->usage_min && i<=(unsigned)(f->usage_max-f->usage_min))
        return f->usage_min+i;
    return 0;
}
bool usb_hid_report(struct usb_hid_mux *mux,struct usb_hid_layout *l,const uint8_t *p,size_t n) {
    if(!mux || !l || !p)return false;
    uint8_t id=0;if(l->numbered){if(!n)return false;id=*p++;n--;}
    unsigned slot=0;while(slot<l->report_count && l->ids[slot]!=id)slot++;
    if(slot==l->report_count || n<(l->bits[id]+7U)/8U)return false;
    uint8_t keys[32]={0};unsigned buttons=0;int x=0,y=0,wheel=0;bool has_mouse=false,has_keys=false;
    for(unsigned k=0;k<l->fields_count;k++) {
        struct usb_hid_field *f=&l->fields[k];if(f->id!=id)continue;
        for(unsigned i=0;i<f->count;i++) {
            uint32_t v=bits_at(p,f->bit+i*f->size,f->size);
            unsigned u=f->array?v:field_usage(f,i);
            if(f->kind==HID_KEY) {
                has_keys=true;
                if(f->array && u>=1 && u<=3)return false; /* rollover */
                if(u && u<256 && (f->array || v))keys[u/8]|=(uint8_t)(1U<<(u%8));
            } else if(f->kind==HID_BUTTON) {
                has_mouse=true;if(v && u>=1 && u<=5)buttons|=1U<<(u-1);
            } else {
                int32_t value=f->logical_min<0 && f->size<32 && (v&(1U<<(f->size-1)))?
                    (int32_t)(v|(UINT32_MAX<<f->size)):(int32_t)v;
                has_mouse=true;
                if(f->kind==HID_X)x=value;else if(f->kind==HID_Y)y=value;else wheel=value;
            }
        }
    }
    if(has_keys) {
        for(unsigned u=1;u<256;u++) {
            bool before=(l->key_state[slot][u/8]>>(u%8))&1U,after=(keys[u/8]>>(u%8))&1U;
            if(before!=after)key(mux,u,after);
        }
        for(unsigned i=0;i<32;i++)l->key_state[slot][i]=keys[i];
    }
    if(has_mouse) {
        unsigned combined=0;
        for(unsigned i=0;i<5;i++) {
            unsigned bit=1U<<i;
            if((buttons^l->buttons[slot])&bit) {
                if(buttons&bit){if(mux->buttons[i]!=UINT8_MAX)mux->buttons[i]++;}
                else if(mux->buttons[i])mux->buttons[i]--;
            }
            if(mux->buttons[i])combined|=bit;
        }
        l->buttons[slot]=(uint8_t)buttons;input_pointer_relative(x,y,combined,wheel);
    }
    return true;
}
void usb_hid_release(struct usb_hid_mux *mux,struct usb_hid_layout *l) {
    if(!mux || !l)return;
    for(unsigned slot=0;slot<l->report_count;slot++) {
        for(unsigned u=1;u<256;u++)
            if(l->key_state[slot][u/8]&(1U<<(u%8)))key(mux,u,false);
        for(unsigned i=0;i<5;i++)
            if((l->buttons[slot]&(1U<<i)) && mux->buttons[i])mux->buttons[i]--;
    }
    unsigned combined=0;for(unsigned i=0;i<5;i++)if(mux->buttons[i])combined|=1U<<i;
    if(combined || l->fields_count)input_pointer_relative(0,0,combined,0);
    *l=(struct usb_hid_layout){0};
}
