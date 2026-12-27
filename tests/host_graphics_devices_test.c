#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <kilons/framebuffer.h>
#include <kilons/input.h>
#include <kilons/vfs.h>
#include <kilons/ramfs.h>
#include <kilons/identity.h>
#include <kilons/kerrno.h>
#include <sys/fb.h>
#include <sys/input_event.h>
int main(void) {
    unsigned char pixels[2*32]={0};
    struct framebuffer_view v={pixels,6,2,32,32,1,8,16,8,8,8,0};
    framebuffer_configure(&v);
    assert(framebuffer_available() && framebuffer_size()==64);
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    assert(framebuffer_info(FBIOGET_VSCREENINFO,&var) && var.xres==6 && var.red.offset==16);
    assert(framebuffer_info(FBIOGET_FSCREENINFO,&fix) && fix.line_length==32 && fix.smem_len==64);
    assert(!framebuffer_info(0,&fix));
    ramfs_init();vfs_init();
    struct vfs_info info;
    assert(vfs_stat("/dev/fb0",&info)==0 && info.uid==KILONS_SESSION_UID &&
           info.gid==KILONS_SESSION_GID && (info.mode&0777)==0660);
    assert(vfs_stat("/dev/input/event0",&info)==0 && info.uid==KILONS_SESSION_UID &&
           info.gid==KILONS_SESSION_GID && (info.mode&0777)==0660);
    vfs_set_credentials(2000,2000);
    assert(vfs_open("/dev/fb0",VFS_READ|VFS_WRITE,0)<0 && vfs_errno()==K_EACCES);
    assert(vfs_open("/dev/input/event0",VFS_READ,0)<0 && vfs_errno()==K_EACCES);
    vfs_set_credentials(KILONS_SESSION_UID,KILONS_SESSION_GID);
    int fb=vfs_open("/dev/fb0",VFS_READ|VFS_WRITE,0);
    assert(fb>=0 && framebuffer_owned());
    assert(vfs_open("/dev/fb0",VFS_WRITE,0)<0);
    unsigned val=0xff123456;
    assert(vfs_seek(fb,32)==0 && vfs_write(fb,&val,sizeof val)==4);
    assert(!memcmp(pixels+32,&val,4) && pixels[31]==0);
    assert(vfs_retain(fb)==0 && vfs_close(fb)==0 && framebuffer_owned());
    assert(vfs_close(fb)==0 && !framebuffer_owned());
    int input=vfs_open("/dev/input/event0",VFS_READ,0);
    assert(input>=0 && input_grabbed() && !input_ready());
    assert(vfs_open("/dev/input/event0",VFS_READ,0)<0);
    struct kilons_input_event e[16];
    assert(vfs_read(input,e,sizeof e)<0 && vfs_errno()==11);
    input_set_ticks(7);input_key_scancode(0xe0);input_key_scancode(0x48);
    input_mouse_byte(0x19);input_mouse_byte(0xfe);input_mouse_byte(2);
    int n=vfs_read(input,e,sizeof e);
    assert(n==6*(int)sizeof e[0]);
    assert(e[0].type==EV_KEY && e[0].code==KINPUT_KEY_UP && e[0].value==1);
    assert(e[1].type==EV_SYN);
    assert(e[2].type==EV_REL && e[2].code==REL_X && e[2].value==-2);
    assert(e[3].code==REL_Y && e[3].value==-2);
    assert(e[4].type==EV_KEY && e[4].code==BTN_LEFT && e[5].type==EV_SYN);
    assert(e[0].time_ns==70000000ULL);
    const unsigned char pause[]={0xe1,0x1d,0x45,0xe1,0x9d,0xc5};
    for(unsigned i=0;i<sizeof pause;i++)input_key_scancode(pause[i]);
    assert(!input_ready());
    input_key_scancode(0x1e);
    assert(vfs_read(input,e,sizeof e)==2*(int)sizeof e[0]);
    assert(e[0].type==EV_KEY && e[0].code==30 && e[0].value==1);
    input_mouse_mode(4);
    input_mouse_byte(0x08);input_mouse_byte(0);input_mouse_byte(0);input_mouse_byte(0x1f);
    assert(vfs_read(input,e,sizeof e)==3*(int)sizeof e[0]);
    assert(e[0].type==EV_REL && e[0].code==REL_WHEEL && e[0].value==1);
    assert(e[1].type==EV_KEY && e[1].code==BTN_SIDE && e[1].value==1);
    input_mouse_mode(0);
    assert(vfs_close(input)==0 && !input_grabbed());
    assert(vfs_mksocket_from((struct vfs_base){0},"/tmp/kilons-display.sock",0777)==0);
    assert(vfs_stat("/tmp/kilons-display.sock",&info)==0 &&
           (info.mode&0170000U)==0140000U && info.uid==KILONS_SESSION_UID);
    assert(vfs_unlink("/tmp/kilons-display.sock")==0);
    vfs_set_credentials(0,0);
    fb=vfs_open("/dev/fb0",VFS_READ|VFS_WRITE,0);
    assert(fb>=0 && vfs_close(fb)==0);
    v.green_shift=16;framebuffer_configure(&v);assert(!framebuffer_available());
    puts("Framebuffer / session permissions / socket / device lifetime / PS2 events PASS");
}
