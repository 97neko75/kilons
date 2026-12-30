#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <kilons/console.h>
#include <kilons/version.h>
#include <kilons/serial.h>
#include <kilons/limine.h>
#include <kilons/framebuffer.h>
#include "console_font.h"

#define MAX_COLS 320u
#define MAX_ROWS 120u
#define MAX_CELLS (MAX_COLS * MAX_ROWS)
#define LOG_SIZE 32768u
struct fb_response { uint64_t revision, count; struct framebuffer_view **buffers; };
__attribute__((used, aligned(8), section(".limine_requests")))
static volatile struct {
    uint64_t id[4], revision;
    struct fb_response *response;
} fb_request = {{LIMINE_COMMON_MAGIC, 0x9d5827dcd881dd75ULL, 0xa3148604f6fab11bULL}, 0, 0};

static struct framebuffer_view fb;
static unsigned pixel_bytes, requested_scale, scale=1, width=KILONS_CONSOLE_COLS, height=KILONS_CONSOLE_ROWS;
static size_t row, col, cursor, xoff, yoff;
static char cells[MAX_CELLS];
static uint8_t colors[MAX_CELLS], attr=7;
static bool screen_ready, was_graphics, boot_screen, bold;
static unsigned csi_state, nparams, params[8], value;
static bool has_value, csi_discard;
static char boot_log[LOG_SIZE];
static size_t log_len, log_start;
static const uint32_t palette[16]={
    0x101820,0xc64545,0x50ae70,0xd2a94f,0x568bd5,0xad70c6,0x49aeb8,0xc9d3dd,
    0x677787,0xff6666,0x78df92,0xffd479,0x82b4ff,0xd89bf0,0x71dce5,0xffffff
};
static uint32_t pixel(uint32_t rgb) {
    return (((rgb>>16)&255u)<<fb.red_shift) | (((rgb>>8)&255u)<<fb.green_shift) |
           ((rgb&255u)<<fb.blue_shift);
}
static void paint(size_t index, bool underline) {
    if(!screen_ready || framebuffer_owned() || index>=width*height)return;
    unsigned ch=(unsigned char)cells[index];
    if(ch<32 || ch>126)ch='?';
    uint32_t fg=pixel(palette[colors[index]&15]), bg=pixel(palette[colors[index]>>4]);
    size_t x=xoff+(index%width)*8*scale, y=yoff+(index/width)*16*scale;
    for(unsigned gy=0;gy<16;gy++)for(unsigned sy=0;sy<scale;sy++) {
        unsigned bits=underline && gy==15?255:glyphs[ch-32][gy];
        volatile uint8_t *dst=fb.address+(y+gy*scale+sy)*fb.pitch+x*pixel_bytes;
        for(unsigned gx=0;gx<8;gx++) {
            uint32_t p=(bits&(128u>>gx))?fg:bg;
            for(unsigned sx=0;sx<scale;sx++)
                for(unsigned b=0;b<pixel_bytes;b++)*dst++=(uint8_t)(p>>(8*b));
        }
    }
}
static void cursor_update(void) {
    paint(cursor,false);
    cursor=row*width+(col<width?col:width-1);
    paint(cursor,true);
}
static void repaint(void) {
    for(size_t i=0;i<(size_t)width*height;i++)paint(i,false);
    cursor_update();
}
void console_get_winsize(unsigned short size[4]) {
    size[0]=(unsigned short)height; size[1]=(unsigned short)width;
    size[2]=screen_ready?(unsigned short)(fb.width>65535?65535:fb.width):0;
    size[3]=screen_ready?(unsigned short)(fb.height>65535?65535:fb.height):0;
}
void console_clear(void) {
    if(!screen_ready)return;
    for(size_t i=0;i<(size_t)width*height;i++){cells[i]=' ';colors[i]=attr;}
    row=col=cursor=0;
    repaint();
}
/* Zero selects the resolution-based default. Set before console_init(). */
void console_set_scale(unsigned value) {
    requested_scale=value<=3?value:0;
}
void console_init(void) {
    screen_ready=false; width=KILONS_CONSOLE_COLS; height=KILONS_CONSOLE_ROWS;
    scale=1; xoff=yoff=row=col=cursor=0; attr=7;bold=false;
    csi_state=nparams=value=0;has_value=csi_discard=false;
    framebuffer_configure(NULL);
    struct fb_response *reply=fb_request.response;
    if(!reply || !reply->count || !reply->buffers || !reply->buffers[0])return;
    fb=*reply->buffers[0];
    if(!fb.address || fb.width<320 || fb.height<160 || fb.width>8192 || fb.height>4320 || fb.model!=1 ||
       (fb.bpp!=32 && fb.bpp!=24) || fb.red_size!=8 || fb.green_size!=8 ||
       fb.blue_size!=8 || fb.red_shift>fb.bpp-8 || fb.green_shift>fb.bpp-8 ||
       fb.blue_shift>fb.bpp-8)return;
    pixel_bytes=fb.bpp/8;
    if(fb.pitch/pixel_bytes<fb.width || fb.pitch>SIZE_MAX/fb.height ||
       (uintptr_t)fb.address>UINTPTR_MAX-fb.pitch*fb.height)return;
    uint32_t r=255u<<fb.red_shift,g=255u<<fb.green_shift,b=255u<<fb.blue_shift;
    if((r&g)||(r&b)||(g&b))return;
    /* Preserve the useful text density of a traditional high-resolution
     * console. At 4K double the glyphs to keep text readable. */
    if(fb.width>=3840 && fb.height>=2160)scale=2;
    if(requested_scale && fb.width/(8u*requested_scale)>=40 &&
       fb.height/(16u*requested_scale)>=10)scale=requested_scale;
    uint64_t cols=fb.width/(8*scale),rows=fb.height/(16*scale);
    width=(unsigned)(cols>MAX_COLS?MAX_COLS:cols);
    height=(unsigned)(rows>MAX_ROWS?MAX_ROWS:rows);
    xoff=(size_t)(fb.width-width*8*scale)/2;
    yoff=(size_t)(fb.height-height*16*scale)/2;
    framebuffer_configure(&fb);
    screen_ready=true;
    /* Clear letterbox margins using the same background as the cells. */
    uint32_t bg=pixel(palette[0]);
    for(size_t y=0;y<fb.height;y++) {
        volatile uint8_t *dst=fb.address+y*fb.pitch;
        if(pixel_bytes==4 && !((uintptr_t)dst&3u)) {
            volatile uint32_t *words=(volatile uint32_t *)dst;
            for(size_t x=0;x<fb.width;x++)words[x]=bg;
        } else {
            for(size_t x=0;x<fb.width;x++)
                for(unsigned i=0;i<pixel_bytes;i++)*dst++=(uint8_t)(bg>>(8*i));
        }
    }
    console_clear();
}
/* Scroll the text area while retaining the shadow cells for graphics restore. */
static void scroll_pixels(void) {
    if(!screen_ready || framebuffer_owned())return;
    size_t dy=16u*scale, rows=(size_t)height*dy;
    size_t bytes=(size_t)width*8u*scale*pixel_bytes;
    for(size_t y=0;y<rows-dy;y++) {
        volatile uint8_t *dst=fb.address+(yoff+y)*fb.pitch+xoff*pixel_bytes;
        volatile uint8_t *src=dst+dy*fb.pitch;
        if(pixel_bytes==4 && !((uintptr_t)dst&3u) && !(fb.pitch&3u)) {
            volatile uint32_t *d=(volatile uint32_t *)dst,*s=(volatile uint32_t *)src;
            for(size_t x=0;x<bytes/4;x++)d[x]=s[x];
        } else for(size_t x=0;x<bytes;x++)dst[x]=src[x];
    }
    for(size_t i=(size_t)(height-1)*width;i<(size_t)height*width;i++)paint(i,false);
}
static void newline(void) {
    col=0;
    if(++row<height)return;
    paint(cursor,false);
    size_t line=width,total=(size_t)width*height;
    for(size_t i=0;i<total-line;i++){cells[i]=cells[i+line];colors[i]=colors[i+line];}
    for(size_t i=total-line;i<total;i++){cells[i]=' ';colors[i]=attr;}
    row=height-1;
    cursor=total;
    scroll_pixels();
}
static void putc_screen(char ch) {
    if(ch=='\n')newline();
    else if(ch=='\r')col=0;
    else if(ch=='\b') {
        if(col)--col;
        else if(row){--row;col=width-1;}
        cells[row*width+col]=' ';colors[row*width+col]=attr;
        paint(row*width+col,false);
    } else if(ch=='\t') {
        unsigned spaces=4-(unsigned)(col%4);
        while(spaces--)putc_screen(' ');
        return;
    } else if((unsigned char)ch>=32 && (unsigned char)ch!=127) {
        if(col==width)newline();
        size_t i=row*width+col;
        cells[i]=ch;colors[i]=(uint8_t)(attr | (bold && (attr&15)<8?8:0));paint(i,false);++col;
    }
    cursor_update();
}
static void erase_range(size_t start,size_t end) {
    for(size_t i=start;i<end;i++){cells[i]=' ';colors[i]=attr;paint(i,false);}
}
static void move_linear(unsigned n,bool right) {
    size_t pos=row*width+(col<width?col:width-1),last=(size_t)width*height-1;
    if(right)pos+=n>last-pos?last-pos:n;
    else pos-=n>pos?pos:n;
    row=pos/width;col=pos%width;
}
static void sgr(unsigned p) {
    if(p==0){attr=7;bold=false;}
    else if(p==1)bold=true;
    else if(p==22)bold=false;
    else if(p>=30 && p<=37)attr=(uint8_t)((attr&0xf0)|(p-30));
    else if(p>=90 && p<=97)attr=(uint8_t)((attr&0xf0)|(p-90+8));
    else if(p==39)attr=(uint8_t)((attr&0xf0)|7);
    else if(p>=40 && p<=47)attr=(uint8_t)((attr&15)|((p-40)<<4));
    else if(p>=100 && p<=107)attr=(uint8_t)((attr&15)|((p-100+8)<<4));
    else if(p==49)attr&=15;
}
static void csi_apply(char ch) {
    unsigned p=nparams?params[0]:0, n=p?p:1;
    size_t pos=row*width+(col<width?col:width-1), total=(size_t)width*height;
    if(ch=='m') {for(unsigned i=0;i<nparams;i++)sgr(params[i]);}
    else if(ch=='H' || ch=='f') {
        unsigned r=p?p:1,c=nparams>1 && params[1]?params[1]:1;
        row=r>height?height-1:r-1;col=c>width?width-1:c-1;
    } else if(ch=='G')col=n>width?width-1:n-1;
    else if(ch=='A')row-=n>row?row:n;
    else if(ch=='B')row+=n>=height-row?height-row-1:n;
    else if(ch=='C') {
        if(col==width)col--;
        col+=n>=width-col?width-1-col:n;
    } else if(ch=='D'){if(col==width)col--;col-=n>col?col:n;}
    else if(ch=='J') {
        if(p==0)erase_range(pos,total);
        else if(p==1)erase_range(0,pos+1);
        else if(p==2)erase_range(0,total);
    } else if(ch=='K') {
        size_t start=row*width;
        if(p==0)erase_range(pos,start+width);
        else if(p==1)erase_range(start,pos+1);
        else if(p==2)erase_range(start,start+width);
    }
    cursor_update();
}
static void screen_char(char ch) {
    if(csi_state==1) {
        csi_state=ch=='['?2:0;nparams=value=0;has_value=csi_discard=false;return;
    }
    if(csi_state==2) {
        if(csi_discard) {
            if(ch>=0x40 && ch<=0x7e)csi_state=0;
            return;
        }
        if(ch>=0x20 && ch<=0x3f && !(ch>='0' && ch<='9') && ch!=';') {
            csi_discard=true;return;
        }
        if(ch>='0' && ch<='9') {
            if(value<1000)value=value*10+(unsigned)(ch-'0');
            has_value=true;return;
        }
        if(ch==';') {
            if(nparams<8)params[nparams++]=value;
            value=0;has_value=false;return;
        }
        if(nparams<8 && (has_value || !nparams))params[nparams++]=value;
        csi_state=0;
        if(ch>=0x40 && ch<=0x7e)csi_apply(ch);
        return;
    }
    if(ch==27){csi_state=1;return;}
    putc_screen(ch);
}
static void restore_text_screen(void) {
    if(!was_graphics || framebuffer_owned())return;
    was_graphics=false;
    if(screen_ready)repaint();
}
void console_tty_putc(char ch) {
    if(framebuffer_owned())was_graphics=true;
    else {if(framebuffer_take_text_restore())was_graphics=true;restore_text_screen();}
    if(ch=='\b')serial_write("\b \b");
    else {char s[2]={ch,0};serial_write(s);}
    if(screen_ready && !boot_screen)screen_char(ch);
}
void console_putc(char ch) {
    if(log_len<sizeof boot_log) {
        boot_log[(log_start+log_len)%sizeof boot_log]=ch;log_len++;
    } else {
        boot_log[log_start]=ch;log_start=(log_start+1)%sizeof boot_log;
    }
    console_tty_putc(ch);
}
void console_write(const char *text) {while(*text)console_putc(*text++);}
void console_screen_putc(char ch) {if(screen_ready)screen_char(ch);}
void console_cursor_left(void) {if(screen_ready){move_linear(1,false);cursor_update();}}
void console_cursor_right(void) {if(screen_ready){move_linear(1,true);cursor_update();}}
static void screen_text(const char *s) {while(*s)screen_char(*s++);}
void console_boot_begin(bool verbose) {
    if(!screen_ready)return;
    if(verbose){for(size_t i=0;i<log_len;i++)screen_char(boot_log[(log_start+i)%sizeof boot_log]);return;}
    boot_screen=true;
    screen_text("\033[1;36mkilons\033[0m  " KILONS_VERSION_STRING "  amd64\n");
    char geometry[48];unsigned values[2]={width,height},at=0;
    const char *label="Console ";
    while(*label)geometry[at++]=*label++;
    for(unsigned k=0;k<2;k++) {
        char digits[10];unsigned n=0,v=values[k];
        do {digits[n++]=(char)('0'+v%10);v/=10;}while(v);
        while(n)geometry[at++]=digits[--n];
        if(!k)geometry[at++]='x';
    }
    geometry[at++]='\n';geometry[at++]='\n';geometry[at]=0;
    screen_text(geometry);
}
void console_boot_stage(const char *name) {
    if(!boot_screen)return;
    screen_text("\033[1;32m[  OK  ]\033[0m ");
    screen_text(name);screen_text("\n");
}
void console_boot_finish(void) {
    if(!boot_screen)return;
    screen_text("\n\033[1;36mStarting user space\033[0m\n\n");
    boot_screen=false;
}
void console_boot_abort(void) {
    if(!boot_screen)return;
    boot_screen=false;
    screen_text("\n\033[1;31mBoot failed\033[0m\n\n");
    for(size_t i=0;i<log_len;i++)screen_char(boot_log[(log_start+i)%sizeof boot_log]);
}
size_t console_log_read(size_t offset,char *out,size_t capacity) {
    if(!out || offset>=log_len)return 0;
    size_t n=log_len-offset;if(n>capacity)n=capacity;
    for(size_t i=0;i<n;i++)out[i]=boot_log[(log_start+offset+i)%sizeof boot_log];
    return n;
}
