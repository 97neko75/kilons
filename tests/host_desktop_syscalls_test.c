/* Exercise the real VFS and POSIX syscall boundary as the boot session user.
 * Hardware and user-page checks are simulated in this hosted test. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <kilons/framebuffer.h>
#include <kilons/input.h>
#include <kilons/identity.h>
#include <kilons/posix.h>
#include <kilons/process.h>
#include <kilons/ramfs.h>
#include <kilons/vfs.h>
#include <sys/fb.h>
#include <sys/input_event.h>
#include "../include/fcntl_flags.h"
#include "../include/local_socket.h"
#include "../include/terminal.h"

bool vm_user_check(uint64_t p,uint64_t n,bool write){(void)n;(void)write;return p!=0;}
uint64_t interrupt_ticks(void){return 0;}
void console_putc(char ch){(void)ch;}
void console_write(const char *s){(void)s;}
void console_clear(void){}
int keyboard_available(void){return 0;}
char keyboard_poll(void){return 0;}
int ring3_wait_status(uint32_t p,int c,int *s){(void)p;(void)c;(void)s;return -10;}
uint32_t memory_free_pages(void){return 1000;}
static long call(long n,uint64_t a,uint64_t b,uint64_t c){return posix_dispatch(n,a,b,c);}
#define PTR(p) ((uint64_t)(uintptr_t)(p))

int main(void){
    static unsigned char pixels[640*480*4];
    struct framebuffer_view view={pixels,640,480,640*4,32,1,8,16,8,8,8,0};
    framebuffer_configure(&view);
    ramfs_init();vfs_init();
    assert(process_create_child(1,0) && process_start(1));
    assert(posix_task_begin(1) && posix_effective_uid()==KILONS_SESSION_UID);
    int fb=(int)call(2,PTR("/dev/fb0"),O_RDWR|O_CLOEXEC,0);
    assert(fb>=0);
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    assert(call(KILONS_SYS_TTY,fb,FBIOGET_VSCREENINFO,PTR(&var))==0);
    assert(call(KILONS_SYS_TTY,fb,FBIOGET_FSCREENINFO,PTR(&fix))==0);
    assert(var.xres==640 && var.yres==480 && fix.line_length==640*4);
    uint32_t pixel=0xff123456;
    assert(call(8,fb,16,0)==16 && call(1,fb,PTR(&pixel),4)==4);
    assert(!memcmp(pixels+16,&pixel,4));
    int input=(int)call(2,PTR("/dev/input/event0"),O_RDONLY|O_NONBLOCK|O_CLOEXEC,0);
    assert(input>=0);
    struct kilons_input_event events[4];
    input_key_scancode(0x1e);
    assert(call(0,input,PTR(events),sizeof events)==2*(long)sizeof events[0]);
    assert(events[0].type==EV_KEY && events[0].code==30);
    struct {unsigned short family;char path[108];} addr={AF_UNIX,"/tmp/kilons-display.sock"};
    int server=posix_socket_call(KILONS_SYS_SOCKET,AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0,0,0);
    int client=posix_socket_call(KILONS_SYS_SOCKET,AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,0,0);
    assert(server>=0 && client>=0);
    assert(posix_socket_call(KILONS_SYS_BIND,server,PTR(&addr),sizeof addr,0,0)==0);
    assert(posix_socket_call(KILONS_SYS_LISTEN,server,8,0,0,0)==0);
    assert(posix_socket_call(KILONS_SYS_CONNECT,client,PTR(&addr),sizeof addr,0,0)==0);
    int peer=posix_socket_call(KILONS_SYS_ACCEPT4,server,0,0,SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    assert(peer>=0 && call(1,client,PTR(&pixel),4)==4);
    uint32_t received=0;
    assert(call(0,peer,PTR(&received),4)==4 && received==pixel);
    assert(call(3,peer,0,0)==0 && call(3,client,0,0)==0 && call(3,server,0,0)==0);
    assert(call(87,PTR(addr.path),0,0)==0);
    assert(call(3,input,0,0)==0 && call(3,fb,0,0)==0);
    assert(!framebuffer_owned() && !input_grabbed());
    posix_task_end();
    puts("Desktop session UID: framebuffer ioctl/write, input and Unix socket syscalls PASS");
}
