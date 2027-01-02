#include <stdint.h>
#include <kilons/io.h>
#include <kilons/keyboard.h>
#include <kilons/input.h>
#include <kilons/irq_guard.h>
/* Controller translation turns keyboard set 2 into the set 1 stream below. */
enum {
    DATA = 0x60, STATUS = 0x64, COMMAND = 0x64,
    OUTPUT_FULL = 1, INPUT_FULL = 2, AUX_DATA = 0x20, RX_ERROR = 0xc0
};

/* IRQs and PIT are still disabled. Bound every hardware handshake. */
static int send_byte(unsigned port, uint8_t value) {
    for (unsigned poll = 0; poll < 100000; ++poll) {
        uint8_t status = inb(STATUS);
        if (status == 0xff) return 0;
        if (!(status & INPUT_FULL)) {
            outb(port, value);
            return 1;
        }
        __asm__ volatile("pause");
    }
    return 0;
}

static int receive_byte(uint8_t *value) {
    for (unsigned poll = 0; poll < 100000; ++poll) {
        uint8_t status = inb(STATUS);
        if (status == 0xff) return 0;
        if (status & OUTPUT_FULL) {
            uint8_t byte = inb(DATA);
            if (!(status & (AUX_DATA | RX_ERROR))) {
                *value = byte;
                return 1;
            }
        }
        __asm__ volatile("pause");
    }
    return 0;
}

static int keyboard_command(uint8_t command) {
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        uint8_t reply;
        if (!send_byte(DATA, command) || !receive_byte(&reply)) return 0;
        if (reply == 0xfa) return 1;
        if (reply != 0xfe) return 0;
    }
    return 0;
}

static int write_config(uint8_t config) {
    return send_byte(COMMAND, 0x60) && send_byte(DATA, config);
}

static int port_ready,mouse_ready;
int keyboard_mouse_ready(void){return mouse_ready;}
static int mouse_command(uint8_t command) {
    for(unsigned attempt=0;attempt<3;attempt++) {
        if(!send_byte(COMMAND,0xd4) || !send_byte(DATA,command))return 0;
        for(unsigned poll=0;poll<100000;poll++) {
            uint8_t status=inb(STATUS);
            if(status==0xff)return 0;
            if(status&OUTPUT_FULL) {
                uint8_t reply=inb(DATA);
                if(!(status&AUX_DATA))continue;
                if(status&RX_ERROR)return 0;
                if(reply==0xfa)return 1;
                if(reply==0xfe)break;
                return 0;
            }
            __asm__ volatile("pause");
        }
    }
    return 0;
}
static int mouse_read_data(uint8_t *id) {
    for(unsigned poll=0;poll<100000;poll++) {
        uint8_t status=inb(STATUS);
        if(status==0xff)return 0;
        if(status&OUTPUT_FULL) {
            uint8_t byte=inb(DATA);
            if(status&AUX_DATA) {
                if(status&RX_ERROR)return 0;
                *id=byte;return 1;
            }
        }
        __asm__ volatile("pause");
    }
    return 0;
}
static int mouse_read_id(uint8_t *id) {
    return mouse_command(0xf2) && mouse_read_data(id);
}
static int mouse_reset(void) {
    uint8_t bat,id;
    return mouse_command(0xff) && mouse_read_data(&bat) && bat==0xaa &&
           mouse_read_data(&id) && id==0;
}
static int mouse_rates(uint8_t a,uint8_t b,uint8_t c) {
    return mouse_command(0xf3) && mouse_command(a) &&
           mouse_command(0xf3) && mouse_command(b) &&
           mouse_command(0xf3) && mouse_command(c);
}

const char *keyboard_init(void) {
    port_ready = mouse_ready = 0;
    if (amd64_i8042_presence() == 0) return "absent according to firmware";
    if (!send_byte(COMMAND, 0xad) || !send_byte(COMMAND, 0xa7))
        return "controller did not accept port disable";
    for (unsigned i = 0; i < 64 && (inb(STATUS) & OUTPUT_FULL); ++i)
        (void)inb(DATA);
    if (inb(STATUS) & OUTPUT_FULL) return "output buffer did not drain";

    uint8_t config;
    if (!send_byte(COMMAND, 0x20) || !receive_byte(&config))
        return "cannot read controller configuration";
    /* Preserve unrelated flags while initializing the keyboard first. */
    config = (config | 0x30u) & ~0x43u;
    if (!write_config(config) || !send_byte(COMMAND, 0xae))
        return "cannot enable keyboard port";
    if (!keyboard_command(0xf5) || !keyboard_command(0xf0) || !keyboard_command(2))
        return "keyboard did not acknowledge scan-set selection";
    if (!write_config((config & ~0x10u) | 0x41u) || !keyboard_command(0xf4))
        return "cannot enable translation, IRQ1 or keyboard scanning";
    port_ready = 1;
    /* Negotiate wheel and extra buttons when supported. Restore standard
       packets if negotiation fails. */
    uint8_t mouse_id=0;
    int mouse_ok=send_byte(COMMAND,0xa8) && mouse_command(0xf6);
    if(mouse_ok) {
        int negotiated=mouse_rates(200,100,80) && mouse_read_id(&mouse_id);
        if(negotiated && mouse_id==3) {
            uint8_t id;
            negotiated=mouse_rates(200,200,80) && mouse_read_id(&id);
            if(negotiated && (id==3 || id==4))mouse_id=id;
            else negotiated=0;
        }
        if(!negotiated || (mouse_id!=0 && mouse_id!=3 && mouse_id!=4)) {
            mouse_ok=mouse_reset();mouse_id=0;
        }
        input_mouse_mode(mouse_id);
    }
    if(mouse_ok && mouse_command(0xf4) &&
       write_config(((config & ~0x30u) | 0x43u)))mouse_ready=1;
    else {
        (void)send_byte(COMMAND,0xa7);
        (void)write_config((config & ~0x10u)|0x61u);
    }
    return 0;
}

static const char normal[128] = {
    [0x01]=27,[0x02]='1',[0x03]='2',[0x04]='3',[0x05]='4',[0x06]='5',
    [0x07]='6',[0x08]='7',[0x09]='8',[0x0a]='9',[0x0b]='0',[0x0c]='-',
    [0x0d]='=',[0x0e]='\b',[0x0f]='\t',[0x10]='q',[0x11]='w',
    [0x12]='e',[0x13]='r',[0x14]='t',[0x15]='y',[0x16]='u',[0x17]='i',
    [0x18]='o',[0x19]='p',[0x1a]='[',[0x1b]=']',[0x1c]='\n',
    [0x1e]='a',[0x1f]='s',[0x20]='d',[0x21]='f',[0x22]='g',[0x23]='h',
    [0x24]='j',[0x25]='k',[0x26]='l',[0x27]=';',[0x28]='\'',
    [0x29]='`',[0x2b]='\\',[0x2c]='z',[0x2d]='x',[0x2e]='c',
    [0x2f]='v',[0x30]='b',[0x31]='n',[0x32]='m',[0x33]=',',
    [0x34]='.',[0x35]='/',[0x39]=' '
};
static const char shifted_digits[13] = {0}; /* shifted punctuation handled explicitly */
static uint8_t shift, caps, extended, ctrl, pause_left;
/* Consume typematic D repeats until the physical D key is released. */
static uint8_t eof_latched;
static char decode(uint8_t sc) {
    if(pause_left){pause_left--;return 0;}
    if(sc==0xe1){pause_left=5;extended=0;return 0;}
    if (sc == 0xe0) { extended = 1; return 0; }
    /* Each Control key owns one bit, including the E0-prefixed right key. */
    if ((sc & 0x7f) == 0x1d) {
        unsigned bit = extended ? 2u : 1u;
        if (sc & 0x80) ctrl &= ~bit;
        else ctrl |= bit;
        extended = 0;
        return 0;
    }
    if (extended) {
        extended=0;
        switch(sc) {
        case 0x48:return (char)KEY_UP;
        case 0x50:return (char)KEY_DOWN;
        case 0x4b:return (char)KEY_LEFT;
        case 0x4d:return (char)KEY_RIGHT;
        case 0x47:return (char)KEY_HOME;
        case 0x4f:return (char)KEY_END;
        case 0x53:return (char)KEY_DELETE;
        case 0x49:return (char)KEY_PAGEUP;
        case 0x51:return (char)KEY_PAGEDOWN;
        default:return 0;
        }
    }
    if ((sc & 0x7f) == 0x2a || (sc & 0x7f) == 0x36) {
        unsigned bit = (sc & 0x7f) == 0x2a ? 1u : 2u;
        if (sc & 0x80) shift &= ~bit;
        else shift |= bit;
        return 0;
    }
    if (sc == 0x3a) { caps ^= 1; return 0; }
    if (sc == 0xa0) {
        eof_latched = 0;
        return 0;
    }
    if (sc & 0x80) return 0;
    if (sc == 0x20) {
        if (eof_latched) return 0;
        if (ctrl) {
            eof_latched = 1;
            return 4;
        }
    }
    /* Deliver ASCII control characters to terminal applications. Ctrl-D
     * remains latched above so typematic repeats cannot produce extra EOFs. */
    if(ctrl) {
        unsigned char key=(unsigned char)normal[sc];
        if(key>='a' && key<='z')return (char)(key-'a'+1);
        if(key=='[')return 27;
        if(key=='\\')return 28;
        if(key==']')return 29;
        if(key=='6' && shift)return 30;
        if(key=='-' && shift)return 31;
    }
    char ch = normal[sc];
    if (ch >= 'a' && ch <= 'z') { if (!!shift ^ caps) ch = (char)(ch - 'a' + 'A'); }
    else if (shift) {
        switch (ch) {
            case '1': ch='!'; break; case '2': ch='@'; break;
            case '3': ch='#'; break; case '4': ch='$'; break;
            case '5': ch='%'; break; case '6': ch='^'; break;
            case '7': ch='&'; break; case '8': ch='*'; break;
            case '9': ch='('; break; case '0': ch=')'; break;
            case '-': ch='_'; break; case '=': ch='+'; break;
            case '[': ch='{'; break; case ']': ch='}'; break;
            case ';': ch=':'; break; case '\'': ch='"'; break;
            case '`': ch='~'; break; case '\\': ch='|'; break;
            case ',': ch='<'; break; case '.': ch='>'; break;
            case '/': ch='?'; break;
        }
    }
    (void)shifted_digits;
    return ch;
}

/* IRQ and dispatcher polling share this producer on the UP kernel. */
#define KB_SIZE 128u
static volatile unsigned head, tail;
static char buffer[KB_SIZE];
void keyboard_feed_scancode(uint8_t sc) {
    uint64_t flags=kilons_irq_save();
    input_key_scancode(sc);
    char ch=decode(sc);
    if(ch && !input_grabbed()) {
        unsigned next=(head+1u)%KB_SIZE;
        if(next!=tail){buffer[head]=ch;head=next;}
    }
    kilons_irq_restore(flags);
}
void keyboard_service(void) {
    if (!port_ready) return;
    uint64_t flags = kilons_irq_save();
    /* Always consume pending hardware bytes, even if the software queue fills.
     * A stuck controller must not monopolize an interrupt handler. */
    for (unsigned count = 0; count < 16; ++count) {
        uint8_t status = inb(STATUS);
        if (status == 0xff || !(status & OUTPUT_FULL)) break;
        uint8_t sc = inb(DATA);
        if (status & AUX_DATA) {
            if(!(status&RX_ERROR) && mouse_ready)input_mouse_byte(sc);
            continue;
        }
        if (status & RX_ERROR) {
            extended = shift = ctrl = eof_latched = pause_left = 0;
            continue;
        }
        keyboard_feed_scancode(sc);
    }
    kilons_irq_restore(flags);
}
int keyboard_available(void){return tail!=head;}
char keyboard_poll(void) {
    if (tail == head) return 0;
    char ch = buffer[tail];
    tail = (tail + 1u) % KB_SIZE;
    return ch;
}
