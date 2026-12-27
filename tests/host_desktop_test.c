/* Exercise the actual desktop event routing and renderer on host devices. */
#define _GNU_SOURCE
#define main kilons_desktop_main
#include "../system/gui/kdesktop.c"
#undef main
#include <assert.h>
#include <stdlib.h>

static void reset_desktop(void) {
    for(int i=0;i<KG_WINDOWS;i++)clients[i]=(struct client){.fd=-1};
    screen=(struct kg_surface){calloc(640*480,4),640,480,640};
    assert(screen.pixels);
    presented=calloc(640*480,4);assert(presented);have_presented=0;
    mode=(struct fb_var_screeninfo){.xres=640,.yres=480,.bits_per_pixel=32,
        .red={16,8,0},.green={8,8,0},.blue={0,8,0}};
    fixed=(struct fb_fix_screeninfo){.line_length=640*4};
    rowbuf=malloc(fixed.line_length);assert(rowbuf);
    char name[]="/tmp/kilons-desktop-XXXXXX";
    fb=mkstemp(name);assert(fb>=0);unlink(name);
    focus=hover=pointer_grab=dragging=resizing=-1;
    mx=320;my=240;buttons=ctrl=alt=menu_open=failed=0;running=dirty=1;top=0;
}
static void create_window(int i,int width,int height) {
    int pair[2];assert(socketpair(AF_UNIX,SOCK_STREAM,0,pair)==0);
    clients[i].fd=pair[0];
    clients[i].header=(struct kg_message){KG_MAGIC,KG_CREATE,width,height,0,0,4};
    memcpy(clients[i].payload,"Test",4);
    assert(apply_message(i)==0);
    close(pair[1]);
}
static void event_at(unsigned type,unsigned code,int value) {
    handle_input((struct kilons_input_event){0,type,code,value});
}
int main(void) {
    reset_desktop();
    create_window(0,1024,768);
    assert(clients[0].win.surface.width==640 && clients[0].win.surface.height==424);
    assert(clients[0].win.x==0 && clients[0].win.y==TITLE_H && focus==0);
    create_window(1,200,100);
    assert(focus==1 && clients[1].z>clients[0].z);
    struct kg_window *w=&clients[1].win;
    mx=w->x+30;my=w->y+30;
    update_hover();assert(hover==1);
    size_t before=clients[1].count;
    event_at(EV_KEY,BTN_LEFT,1);
    assert(pointer_grab==1 && buttons==1 && clients[1].count>before);
    event_at(EV_REL,REL_X,4096);
    assert(mx==639 && pointer_grab==1);
    event_at(EV_KEY,BTN_LEFT,0);
    assert(pointer_grab==-1 && buttons==0);
    mx=w->x+30;my=w->y+30;update_hover();
    before=clients[1].count;
    event_at(EV_REL,REL_WHEEL,1);
    assert(clients[1].count==before+1);
    assert(clients[1].events[(clients[1].first+before)%EVENT_QUEUE].type==KG_EVENT_WHEEL);
    event_at(EV_KEY,BTN_SIDE,1);
    assert(pointer_grab==1 && buttons==8);
    event_at(EV_KEY,BTN_SIDE,0);
    assert(pointer_grab==-1 && buttons==0);
    event_at(EV_KEY,KINPUT_KEY_LEFTCTRL,1);
    event_at(EV_KEY,56,1);
    event_at(EV_KEY,KINPUT_KEY_ESC,1);
    assert(!running);running=1;
    clients[1].header=(struct kg_message){KG_MAGIC,KG_RESIZE,1024,768,0,0,0};
    assert(apply_message(1)==0);
    assert(w->surface.width==640 && w->surface.height==424 && w->y==TITLE_H);
    render();assert(running && !dirty);
    unsigned char pixel[4];assert(pread(fb,pixel,4,0)==4);
    assert(pixel[0] || pixel[1] || pixel[2]);
    assert(have_presented);
    render();assert(running && !dirty);
    mx=100;my=100;render();assert(running && !dirty);
    close_client(1);assert(focus==0);
    close_client(0);close(fb);free(presented);free(rowbuf);free(screen.pixels);
    puts("Desktop window bounds, focus, pointer grab, logout and framebuffer rendering PASS");
}
