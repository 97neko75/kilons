#ifdef KILONS_FREETYPE
#include "font.h"
#endif
/* Software desktop and window compositor for the kilons local graphics protocol. */
#include "compositor.h"
#include "../kde/desktop_entry.h"
#include "../kde/color_scheme.h"
#include "../kde/breeze_icons.h"
#ifdef KG_HOST_TEST
/* The hosted TCP shim cannot carry Unix ancillary data. */
#define KWL_PATH_FDS 1
#endif
#define KWL_IMPLEMENTATION
#include "wayland_server.h"
#include "xwayland_session.h"
#include <sys/fb.h>
#include <sys/input_event.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#ifdef KG_HOST_TEST
#include <sys/stat.h>
#endif

#define TITLE_H 24
#define PANEL_H 32
#define EVENT_QUEUE 64
#ifndef KG_APP_DIR
#define KG_APP_DIR "/bin/"
#endif
struct client {
    int fd, closing, presented;
    struct kg_window win;
    struct kwl_surface *wl;
    int style,parent,offset_x,offset_y,origin_x,origin_y,anchor_x,anchor_y,anchor_w,anchor_h,anchor_edges;
    uint64_t z;
    struct kg_message header,events[EVENT_QUEUE];
    unsigned char payload[KG_PAYLOAD],reply[KG_CLIPBOARD_MAX];
    size_t have,body,first,count,sent;
};
static struct client clients[KG_WINDOWS];
static struct kwl_server *wayland;
static struct kxwl_session *xwayland;
static char wayland_path[108];
static struct kg_surface wl_cursor;
static int wl_cursor_hidden,wl_hot_x,wl_hot_y;
static struct kg_surface screen;
static struct kd_colors theme={0xff202c38,0xff354656,0xff28668b,0xffffffff};
static struct fb_var_screeninfo mode;
static struct fb_fix_screeninfo fixed;
static int fb=-1, input=-1, listener=-1, focus=-1, dragging=-1, dx,dy, socket_bound;
static pid_t bus_pid=-1,notify_pid=-1,watcher_pid=-1,host_pid=-1;
static const char *setup_stage="configuration";
static int hover=-1, pointer_grab=-1, resizing=-1, resize_x,resize_y,resize_w,resize_h;
static int resize_edges=10,resize_win_x,resize_win_y;
static int resize_goal_w,resize_goal_h;
static int mx,my,buttons,ctrl,alt,dirty=1,running=1,menu_open,failed;
static int menu_selected=-1;
static unsigned char consumed_keys[128];
static uint64_t top;
static unsigned char *rowbuf;
/* Optional shadow of the last frame sent to the device. */
static uint32_t *presented;
static int have_presented;
static int tile_received,tile_presented,input_reported;
static unsigned char clipboard[KG_CLIPBOARD_MAX];
static size_t clipboard_size;
static uint32_t clipboard_generation;
static struct kg_rect whole(void){return (struct kg_rect){0,0,screen.width,screen.height};}
static void close_client(int i);
static uint64_t milliseconds(void);
static int clamp(int,int,int);
static void queue_event(int i,unsigned type,int a,int b,int c,int d) {
    if(i<0 || i>=KG_WINDOWS)return;
    struct client *p=&clients[i];
    if(p->wl) {
        uint32_t time=(uint32_t)milliseconds();
        switch(type) {
        case KG_EVENT_FOCUS:kwl_keyboard_focus(wayland,a?p->wl:NULL);break;
        case KG_EVENT_CLOSE: {
            uint32_t id=kwl_xwayland_surface_id(p->wl);
            if(id) {if(xwayland)(void)kxwm_close_window(kxwl_wm(xwayland),id);}
            else kwl_surface_close(wayland,p->wl);
            break;
        }
        case KG_EVENT_ENTER:kwl_pointer_route(wayland,p->wl,a,b,time);break;
        case KG_EVENT_LEAVE:kwl_pointer_leave_root(wayland,p->wl);break;
        case KG_EVENT_POINTER:
            if(!d)kwl_pointer_route(wayland,p->wl,a,b,time);
            else for(unsigned n=0;n<5;n++)if((unsigned)d==(1u<<n))
                kwl_pointer_button(wayland,BTN_LEFT+n,!!(c&d),time);
            break;
        case KG_EVENT_WHEEL:kwl_pointer_axis(wayland,clamp(c,-120,120),time);break;
        case KG_EVENT_KEY:kwl_key_send(wayland,(uint32_t)a,b,time);break;
        default:break;
        }
        return;
    }
    if(p->fd<0)return;
    /* Replace an unsent motion event with the newest position. */
    if((type==KG_EVENT_POINTER || type==KG_EVENT_CONFIGURE) && p->count) {
        size_t last=(p->first+p->count-1)%EVENT_QUEUE;
        if(p->events[last].type==type && (p->count>1 || !p->sent) &&
           (type==KG_EVENT_CONFIGURE || (!d && !p->events[last].d && p->events[last].c==c))) {
            p->events[last]=(struct kg_message){KG_MAGIC,type,a,b,c,d,0};return;
        }
    }
    if(p->count==EVENT_QUEUE){p->closing=2;return;}
    p->events[(p->first+p->count)%EVENT_QUEUE]=(struct kg_message){KG_MAGIC,type,a,b,c,d,0};
    p->count++;
}
static void configure_window(int i) {
    struct kg_window *w=&clients[i].win;
    queue_event(i,KG_EVENT_CONFIGURE,w->x,w->y,w->surface.width,w->surface.height);
}
static void select_window(int i) {
    if(i==focus)return;
    if(focus>=0)queue_event(focus,KG_EVENT_FOCUS,0,0,0,0);
    focus=i;
    if(i>=0) {
        clients[i].z=++top;
        queue_event(i,KG_EVENT_FOCUS,1,0,0,0);
    }
    dirty=1;
}
static int top_at(int x,int y,int title) {
    int found=-1;
    for(int i=0;i<KG_WINDOWS;i++) {
        struct kg_window *w=&clients[i].win;
        int hit=kg_window_hit(w,x,y);
        if(hit && clients[i].wl && !kwl_surface_tree_accepts(clients[i].wl,x-w->x,y-w->y))hit=0;
        if(title && (!clients[i].wl || clients[i].style==0 || clients[i].style==3) && w->surface.pixels && x>=w->x && x<w->x+w->surface.width &&
           y>=w->y-TITLE_H && y<w->y)hit=1;
        if(hit && (found<0 || clients[i].z>clients[found].z))found=i;
    }
    return found;
}
static void close_client(int i) {
    struct client *p=&clients[i];
    if(p->fd>=0)close(p->fd);
    kg_window_destroy(&p->win);
    *p=(struct client){.fd=-1};
    if(dragging==i)dragging=-1;
    if(resizing==i)resizing=-1;
    if(hover==i)hover=-1;
    if(pointer_grab==i)pointer_grab=-1;
    if(focus==i) {
        focus=-1;
        for(int j=0;j<KG_WINDOWS;j++)
            if(clients[j].win.visible && (focus<0 || clients[j].z>clients[focus].z))focus=j;
        if(focus>=0)queue_event(focus,KG_EVENT_FOCUS,1,0,0,0);
    }
    dirty=1;
}
/* Wayland tokens are one-based indices in the same window table used by
 * native clients. The server owns the surface pointers. */
static int wl_commit(void *unused,struct kwl_surface *surface,int token,
                     const uint32_t *pixels,int width,int height,const char *title,
                     int parent,int x,int y,int style,int origin_x,int origin_y) {
    (void)unused;
    int i=token-1;
    if(token) {
        if(i<0 || i>=KG_WINDOWS || clients[i].wl!=surface)return 0;
    } else {
        for(i=0;i<KG_WINDOWS;i++)if(clients[i].fd<0 && !clients[i].wl)break;
        if(i==KG_WINDOWS)return 0;
    }
    struct client *p=&clients[i];
    if(!token || p->win.surface.width!=width || p->win.surface.height!=height) {
        struct kg_message m={KG_MAGIC,token?KG_RESIZE:KG_CREATE,width,height,0,0,0};
        if(kg_window_apply(&p->win,m,NULL)<0)return 0;
    }
    if(!token) {
        p->wl=surface;p->parent=parent;p->style=style;
        size_t n=strlen(title);if(n>KG_TITLE)n=KG_TITLE;
        memcpy(p->win.title,title,n);p->win.title[n]=0;
        if(style==1 && parent>0 && parent<=KG_WINDOWS) {
            struct kg_window *w=&clients[parent-1].win;
            int64_t px=(int64_t)w->x+x,py=(int64_t)w->y+y;
            int maxx=screen.width>width?screen.width-width:0;
            int maxy=screen.height>height?screen.height-height:0;
            p->win.x=px<0?0:px>maxx?maxx:(int)px;
            p->win.y=py<0?0:py>maxy?maxy:(int)py;
        } else {
            p->win.x=style>=2?0:50+(i%5)*28;
            p->win.y=style==2?0:style==3?TITLE_H:65+(i%5)*28;
        }
        p->z=++top;
        select_window(i);
        fprintf(stderr,"kdesktop: window created %s\n",p->win.title);
    }
    if(token) {
        p->win.x+=p->origin_x-origin_x;
        p->win.y+=p->origin_y-origin_y;
    } else {
        p->win.x-=origin_x;p->win.y-=origin_y;
    }
    p->origin_x=origin_x;p->origin_y=origin_y;
    p->style=style;p->parent=parent;
    if(p->anchor_edges&4)p->win.x=p->anchor_x+p->anchor_w-width;
    if(p->anchor_edges&1)p->win.y=p->anchor_y+p->anchor_h-height;
    p->anchor_edges=0;
    if(style!=1) {
        p->win.x=clamp(p->win.x,0,screen.width>width?screen.width-width:0);
        int miny=style==2?0:TITLE_H;
        int maxy=screen.height-PANEL_H-height;
        p->win.y=clamp(p->win.y,miny,maxy>miny?maxy:miny);
    }
    memcpy(p->win.surface.pixels,pixels,(size_t)width*height*4);
    dirty=1;return i+1;
}
static void wl_unmap(void *unused,int token) {
    (void)unused;
    if(token>0 && token<=KG_WINDOWS && clients[token-1].wl)close_client(token-1);
}
static void wl_title(void *unused,int token,const char *title) {
    (void)unused;
    if(token<=0 || token>KG_WINDOWS || !clients[token-1].wl)return;
    size_t n=strlen(title);if(n>KG_TITLE)n=KG_TITLE;
    if(strlen(clients[token-1].win.title)!=n || strncmp(clients[token-1].win.title,title,n)) {
        memcpy(clients[token-1].win.title,title,n);clients[token-1].win.title[n]=0;
        fprintf(stderr,"kdesktop: window title %s\n",clients[token-1].win.title);
    }
    dirty=1;
}
static void wl_interactive(void *unused,int token,int resize,uint32_t edges) {
    (void)unused;
    if(token<=0 || token>KG_WINDOWS || !clients[token-1].wl)return;
    int i=token-1;struct kg_window *w=&clients[i].win;
    if(resize) {
        resizing=i;resize_x=mx;resize_y=my;resize_edges=(int)edges;
        resize_win_x=w->x;resize_win_y=w->y;
        resize_w=w->surface.width;resize_h=w->surface.height;
        resize_goal_w=resize_w;resize_goal_h=resize_h;
    } else {dragging=i;dx=mx-w->x;dy=my-w->y;}
}
static void wl_set_cursor(void *unused,const uint32_t *pixels,int width,int height,int hot_x,int hot_y) {
    (void)unused;
    free(wl_cursor.pixels);wl_cursor=(struct kg_surface){0};
    wl_cursor_hidden=width<0;wl_hot_x=hot_x;wl_hot_y=hot_y;
    if(pixels && width>0 && height>0) {
        size_t bytes=(size_t)width*height*4;
        uint32_t *copy=malloc(bytes);
        if(copy) {memcpy(copy,pixels,bytes);wl_cursor=(struct kg_surface){copy,width,height,width};}
    }
    dirty=1;
}
static int clamp(int v,int lo,int hi){return v<lo?lo:v>hi?hi:v;}
static void launch_app(const char *path) {
    pid_t pid=fork();
    if(pid==0) {
        char *args[]={(char *)path,NULL};
        execv(path,args);
        _exit(127);
    }
}
/* Start the session bus before applications inherit the session environment. */
#ifndef KG_HOST_TEST
static int start_session_bus(void) {
    const char *runtime=getenv("XDG_RUNTIME_DIR");
    char path[108],address[128];
    if(!runtime)return -1;
    int n=snprintf(path,sizeof path,"%s/bus",runtime);
    int m=snprintf(address,sizeof address,"unix:path=%s",path);
    if(n<0 || (size_t)n>=sizeof path || m<0 || (size_t)m>=sizeof address) {
        errno=ENAMETOOLONG;return -1;
    }
    if(unlink(path)<0 && errno!=ENOENT)return -1;
    if(setenv("DBUS_SESSION_BUS_ADDRESS",address,1)<0)return -1;
    bus_pid=fork();
    if(bus_pid==0) {
        char *args[]={KG_APP_DIR "kbus",path,NULL};
        execv(args[0],args);_exit(127);
    }
    if(bus_pid<0)return -1;
    for(unsigned i=0;i<100;i++) {
        struct stat st;
        if(lstat(path,&st)==0 && S_ISSOCK(st.st_mode))return 0;
        int status;
        if(waitpid(bus_pid,&status,WNOHANG)==bus_pid) {bus_pid=-1;break;}
        struct timespec delay={0,10000000};
        (void)nanosleep(&delay,NULL);
    }
    if(bus_pid>0){kill(bus_pid,SIGTERM);while(waitpid(bus_pid,NULL,0)<0 && errno==EINTR){}bus_pid=-1;}
    unsetenv("DBUS_SESSION_BUS_ADDRESS");return -1;
}
#endif
/* Services may be blocked in a read or poll. Bound shutdown so a stale
 * service cannot prevent returning to the console. */
#ifndef KG_HOST_TEST
static void stop_service(pid_t pid) {
    if(pid<=0)return;
    (void)kill(pid,SIGTERM);
    for(unsigned i=0;i<100;i++) {
        pid_t result=waitpid(pid,NULL,WNOHANG);
        if(result==pid || (result<0 && errno!=EINTR))return;
        struct timespec delay={0,10000000};(void)nanosleep(&delay,NULL);
    }
    (void)kill(pid,SIGKILL);
    while(waitpid(pid,NULL,0)<0 && errno==EINTR){}
}
#endif
static uint64_t milliseconds(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)<0 || t.tv_sec<0)return 0;
    return (uint64_t)t.tv_sec*1000U+(unsigned long)t.tv_nsec/1000000U;
}
static const struct {const char *name,*path;} builtin_apps[]={
    {"Terminal",KG_APP_DIR "kgterm"},{"Files",KG_APP_DIR "kgfiles"},{"Demo",KG_APP_DIR "kgdemo"},
    {"Sound",KG_APP_DIR "kgmixer"},
    {"3D scene",KG_APP_DIR "glscene"},
    {"Log out",NULL}
};
#define BUILTIN_COUNT (sizeof builtin_apps/sizeof builtin_apps[0])
#define MENU_W 224
#define MENU_ROW 28
static struct kd_catalog catalog;
static int menu_first;
static size_t menu_count(void) {return BUILTIN_COUNT+catalog.count;}
static int menu_rows(void) {
    int rows=(screen.height-PANEL_H-16)/MENU_ROW;
    if(rows<1)rows=1;
    return (size_t)rows>menu_count()?(int)menu_count():rows;
}
static int menu_top(void) {return screen.height-PANEL_H-menu_rows()*MENU_ROW-8;}
static const char *menu_name(size_t i) {
    return i<BUILTIN_COUNT?builtin_apps[i].name:catalog.entries[i-BUILTIN_COUNT].name;
}
static void menu_reveal(void) {
    int rows=menu_rows();
    if(menu_selected<menu_first)menu_first=menu_selected;
    if(menu_selected>=menu_first+rows)menu_first=menu_selected-rows+1;
    if(menu_first<0)menu_first=0;
}
static void menu_refresh(void) {
    const char *home=getenv("XDG_DATA_HOME"),*dirs=getenv("XDG_DATA_DIRS");
    char fallback[KD_PATH];
    if(!home || !*home) {
        const char *h=getenv("HOME");
        if(h && *h=='/') {
            int n=snprintf(fallback,sizeof fallback,"%s/.local/share",h);
            if(n>0 && (size_t)n<sizeof fallback)home=fallback;
        }
    }
#ifdef KG_HOST_TEST
    /* Host tests must not import the host desktop's application menu. */
    if(!getenv("KILONS_TEST_APPLICATIONS"))return;
#endif
    if(kd_catalog_load(&catalog,home,dirs,getenv("LANG"),"KDE:kilons")<0)
        fprintf(stderr,"kdesktop: cannot load desktop entries\n");
    /* The first five entries are built in and the final entry logs out. */
    size_t n=0;
    for(size_t i=0;i<catalog.count;i++) {
        const char *id=catalog.entries[i].id;
        if(!strcmp(id,"kilons-terminal.desktop") || !strcmp(id,"kilons-files.desktop") ||
           !strcmp(id,"kilons-sound.desktop"))continue;
        if(n!=i)catalog.entries[n]=catalog.entries[i];
        n++;
    }
    catalog.count=n;
}
static void menu_activate(int i) {
    if(i<0 || (size_t)i>=menu_count())return;
    if((size_t)i<BUILTIN_COUNT) {
        if(builtin_apps[i].path)launch_app(builtin_apps[i].path);
        else running=0;
    } else if(kd_entry_launch(&catalog.entries[i-BUILTIN_COUNT],NULL,NULL,KG_APP_DIR "kgterm")<0)
        fprintf(stderr,"kdesktop: cannot launch %s\n",menu_name((size_t)i));
}
/* Resolve decorations before client content so obscured windows never
 * receive pointer events. A pressed button keeps its target until release. */
static void update_hover(void) {
    int i=pointer_grab;
    if(i<0) {
        i=top_at(mx,my,1);
        if(i>=0 && !kg_window_hit(&clients[i].win,mx,my))i=-1;
    }
    if(i==hover)return;
    if(hover>=0)queue_event(hover,KG_EVENT_LEAVE,0,0,0,0);
    hover=i;
    if(i>=0) {
        struct kg_window *w=&clients[i].win;
        queue_event(i,KG_EVENT_ENTER,mx-w->x,my-w->y,buttons,0);
    }
}
static void pointer_event(int i,int changed) {
    if(i<0)return;
    struct kg_window *w=&clients[i].win;
    queue_event(i,KG_EVENT_POINTER,mx-w->x,my-w->y,buttons,changed);
}
static void handle_input(struct kilons_input_event e) {
    if(e.type==EV_SYN && e.code==SYN_DROPPED) {
        if(wayland) {
            for(unsigned k=0;k<256;k++)kwl_key_state(wayland,k,0);
            if(hover>=0 && clients[hover].wl)kwl_pointer_leave(wayland,clients[hover].wl);
            hover=-1;
        }
        buttons=ctrl=alt=0;dragging=resizing=pointer_grab=-1;
        memset(consumed_keys,0,sizeof consumed_keys);
        update_hover();return;
    }
    if(e.type==EV_REL) {
        if(e.code==REL_WHEEL) {
            update_hover();
            if(hover>=0) {
                struct kg_window *w=&clients[hover].win;
                queue_event(hover,KG_EVENT_WHEEL,mx-w->x,my-w->y,e.value,0);
            }
            return;
        }
        if(e.code==REL_X)mx=clamp(mx+clamp(e.value,-4096,4096),0,screen.width-1);
        if(e.code==REL_Y)my=clamp(my+clamp(e.value,-4096,4096),0,screen.height-1);
        if(dragging>=0) {
            struct kg_window *w=&clients[dragging].win;
            w->x=clamp(mx-dx,0,screen.width-w->surface.width>0?screen.width-w->surface.width:0);
            w->y=clamp(my-dy,TITLE_H,screen.height-PANEL_H> TITLE_H?screen.height-PANEL_H:TITLE_H);
            configure_window(dragging);
        } else if(resizing>=0) {
            struct kg_window *w=&clients[resizing].win;
            int delta_x=mx-resize_x,delta_y=my-resize_y;
            int width=clamp(resize_w+(resize_edges&4?-delta_x:resize_edges&8?delta_x:0),48,KG_MAX_W);
            int height=clamp(resize_h+(resize_edges&1?-delta_y:resize_edges&2?delta_y:0),32,KG_MAX_H);
            int maxw=resize_edges&4?resize_win_x+resize_w:screen.width-resize_win_x;
            int maxh=resize_edges&1?resize_win_y+resize_h-TITLE_H:screen.height-PANEL_H-resize_win_y;
            if(width>maxw)width=maxw;
            if(height>maxh)height=maxh;
            if(width>=48 && height>=32 && (width!=w->surface.width || height!=w->surface.height)) {
                if(clients[resizing].wl) {
                    struct client *p=&clients[resizing];
                    p->anchor_x=resize_win_x;p->anchor_y=resize_win_y;
                    p->anchor_w=resize_w;p->anchor_h=resize_h;p->anchor_edges=resize_edges;
                    resize_goal_w=width;resize_goal_h=height;
                    uint32_t id=kwl_xwayland_surface_id(p->wl);
                    if(id && xwayland)(void)kxwm_resize_window(kxwl_wm(xwayland),id,(unsigned)width,(unsigned)height);
                    else kwl_surface_configure(wayland,p->wl,width,height,1);
                } else {
                    struct kg_message m={KG_MAGIC,KG_RESIZE,width,height,0,0,0};
                    if(kg_window_apply(w,m,NULL)==0)configure_window(resizing);
                }
            }
        } else {
            update_hover();pointer_event(hover,0);
        }
        dirty=1;return;
    }
    if(e.type!=EV_KEY)return;
    if(e.code<256)kwl_key_state(wayland,e.code,e.value);
    if(!input_reported && e.code<128 && e.value) {
        input_reported=1;
        fprintf(stderr,"kdesktop: keyboard input received\n");
    }
    if(e.code>=BTN_LEFT && e.code<=BTN_EXTRA) {
        int bit=1<<(e.code-BTN_LEFT);
        if(e.value)buttons|=bit;else buttons&=~bit;
        if(e.code==BTN_LEFT && e.value && pointer_grab<0) {
            if(menu_open && mx<MENU_W+8 && my>=menu_top() && my<screen.height-PANEL_H) {
                int slot=menu_first+(my-menu_top()-4)/MENU_ROW;
                menu_activate(slot);
                menu_open=0;menu_selected=-1;dirty=1;return;
            }
            if(my>=screen.height-PANEL_H) {
                if(mx<112){menu_open=!menu_open;menu_selected=-1;
                    if(menu_open){menu_first=0;menu_refresh();}}
                else {
                    int slot=(mx-112)/144,n=0;
                    for(int i=0;i<KG_WINDOWS;i++)if(clients[i].win.visible && n++==slot){select_window(i);break;}
                    menu_open=0;
                }
                dirty=1;return;
            }
            menu_open=0;
            int i=top_at(mx,my,1);select_window(i);
            if(i<0)return;
            struct kg_window *w=&clients[i].win;
            if(my<w->y && (!clients[i].wl || clients[i].style==0 || clients[i].style==3)) {
                if(mx>=w->x+w->surface.width-TITLE_H) {
                    queue_event(i,KG_EVENT_CLOSE,0,0,0,0);
                } else {dragging=i;dx=mx-w->x;dy=my-w->y;}
                return;
            }
            if(!clients[i].wl && mx>=w->x+w->surface.width-12 && my>=w->y+w->surface.height-12) {
                resizing=i;resize_x=mx;resize_y=my;resize_edges=10;
                resize_win_x=w->x;resize_win_y=w->y;
                resize_w=w->surface.width;resize_h=w->surface.height;return;
            }
        }
        if(dragging>=0 || resizing>=0) {
            if(e.code==BTN_LEFT && !e.value) {
                if(resizing>=0 && clients[resizing].wl && !kwl_xwayland_surface_id(clients[resizing].wl))
                    kwl_surface_configure(wayland,clients[resizing].wl,
                        resize_goal_w,resize_goal_h,0);
                if(pointer_grab>=0 && clients[pointer_grab].wl)
                    kwl_pointer_button(wayland,e.code,0,(uint32_t)milliseconds());
                dragging=resizing=pointer_grab=-1;update_hover();
            }
            dirty=1;return;
        }
        if(e.value && pointer_grab<0) {
            update_hover();
            if(hover>=0)pointer_grab=hover;
        }
        if(pointer_grab>=0)pointer_event(pointer_grab,bit);
        if(!buttons) {pointer_grab=-1;update_hover();}
        dirty=1;return;
    }
    if(e.code<sizeof consumed_keys && !e.value && consumed_keys[e.code]) {
        consumed_keys[e.code]=0;return;
    }
    if(e.code==KINPUT_KEY_LEFTCTRL || e.code==KINPUT_KEY_RIGHTCTRL) {
        int bit=e.code==KINPUT_KEY_LEFTCTRL?1:2;
        if(e.value)ctrl|=bit;else ctrl&=~bit;
    }
    if(e.code==56 || e.code==100) {
        int bit=e.code==56?1:2;
        if(e.value)alt|=bit;else alt&=~bit;
    }
    if(e.value && (e.code==125 || e.code==126)) {
        menu_open=!menu_open;menu_selected=menu_open?0:-1;
        if(menu_open){menu_first=0;menu_refresh();}
        consumed_keys[e.code]=1;dirty=1;return;
    }
    if(menu_open && e.value && (e.code==KINPUT_KEY_UP || e.code==KINPUT_KEY_DOWN ||
       e.code==KINPUT_KEY_ENTER || e.code==96 || e.code==KINPUT_KEY_ESC)) {
        consumed_keys[e.code]=1;
        if(e.code==KINPUT_KEY_UP || e.code==KINPUT_KEY_DOWN) {
            int direction=e.code==KINPUT_KEY_UP?-1:1;
            if(menu_selected<0)menu_selected=direction<0?(int)menu_count()-1:0;
            else menu_selected=(menu_selected+direction+(int)menu_count())%(int)menu_count();
            menu_reveal();
        } else {
            if(e.code!=KINPUT_KEY_ESC && menu_selected>=0) {
                menu_activate(menu_selected);
            }
            menu_open=0;menu_selected=-1;
        }
        dirty=1;return;
    }
    if(ctrl && alt && e.code==KINPUT_KEY_ESC && e.value){
        fprintf(stderr,"kdesktop: ending session\n");running=0;return;
    }
    if(e.code==KINPUT_KEY_ESC && e.value && menu_open){menu_open=0;dirty=1;return;}
    if(alt && e.code==15 && e.value) {
        int start=focus;
        for(int n=1;n<=KG_WINDOWS;n++) {
            int i=(start+n)%KG_WINDOWS;
            if(clients[i].win.visible){select_window(i);break;}
        }
        return;
    }
    if(alt && e.code==62 && e.value && focus>=0) {
        queue_event(focus,KG_EVENT_CLOSE,0,0,0,0);return;
    }
    if(focus>=0)queue_event(focus,KG_EVENT_KEY,e.code,e.value,!!ctrl,!!alt);
}
static uint32_t color_pixel(uint32_t c) {
    return (((c>>16)&255)<<mode.red.offset)|(((c>>8)&255)<<mode.green.offset)|((c&255)<<mode.blue.offset);
}
static void render(void) {
    struct kg_rect all=whole();
    for(int y=0;y<screen.height;y++) {
        unsigned t=(unsigned)(y*24/screen.height);
        uint32_t c=0xff000000U|((19+t/2)<<16)|((35+t)<<8)|(57+t);
        for(int x=0;x<screen.width;x++)screen.pixels[y*screen.stride+x]=c;
    }
    kg_text(screen,24,20,"kilons Desktop",0xffd6e7f5,all);
    uint64_t previous=0;
    for(int n=0;n<KG_WINDOWS;n++) {
        int i=-1;
        for(int j=0;j<KG_WINDOWS;j++)if(clients[j].win.visible && clients[j].z>previous &&
           (i<0 || clients[j].z<clients[i].z))i=j;
        if(i<0)break;
        struct kg_window *w=&clients[i].win;previous=clients[i].z;
        if(!clients[i].wl || clients[i].style==0 || clients[i].style==3) {
        kg_fill(screen,(struct kg_rect){w->x-2,w->y-TITLE_H-2,w->surface.width+4,w->surface.height+TITLE_H+4},0xff101923);
        kg_fill(screen,(struct kg_rect){w->x,w->y-TITLE_H,w->surface.width,TITLE_H},
                i==focus?theme.accent:theme.button);
        kg_text(screen,w->x+8,w->y-TITLE_H+4,w->title,0xffffffff,
                (struct kg_rect){w->x,w->y-TITLE_H,w->surface.width-TITLE_H,TITLE_H});
        kg_fill(screen,(struct kg_rect){w->x+w->surface.width-TITLE_H,w->y-TITLE_H,TITLE_H,TITLE_H},0xffa64c50);
        kg_text(screen,w->x+w->surface.width-16,w->y-TITLE_H+4,"x",0xffffffff,all);
        }
        kg_blit(screen,w->x,w->y,w->surface,(struct kg_rect){0,0,w->surface.width,w->surface.height},clients[i].wl!=NULL);
    }
    if(menu_open) {
        int y=menu_top();
        kg_fill(screen,(struct kg_rect){4,y,MENU_W,menu_rows()*MENU_ROW+8},theme.panel);
        for(int row=0;row<menu_rows();row++) {
            size_t i=(size_t)(menu_first+row);
            int ay=y+4+row*MENU_ROW;
            kg_fill(screen,(struct kg_rect){8,ay,MENU_W-8,MENU_ROW-2},
                    (int)i==menu_selected?theme.accent:theme.button);
            const char *icon_name=NULL;
            if(i==0)icon_name="utilities-terminal";
            else if(i==1)icon_name="system-file-manager";
            else if(i==3)icon_name="audio-volume-high";
            else if(i>=BUILTIN_COUNT)icon_name=catalog.entries[i-BUILTIN_COUNT].icon;
            struct kg_surface icon=kd_breeze_icon(icon_name);
            if(icon.pixels)kg_blit(screen,12,ay+1,icon,(struct kg_rect){0,0,24,24},1);
            kg_text(screen,icon.pixels?42:16,ay+5,menu_name(i),theme.foreground,all);
        }
    }
    int py=screen.height-PANEL_H;
    kg_fill(screen,(struct kg_rect){0,py,screen.width,PANEL_H},theme.panel);
    kg_fill(screen,(struct kg_rect){4,py+3,104,PANEL_H-6},theme.accent);
    kg_text(screen,12,py+8,"Applications",0xffffffff,all);
    int slot=0;
    for(int i=0;i<KG_WINDOWS;i++)if(clients[i].win.visible) {
        int x=112+slot++*144;
        if(x+140>screen.width-80)break;
        kg_fill(screen,(struct kg_rect){x,py+3,140,PANEL_H-6},i==focus?theme.accent:theme.button);
        kg_text(screen,x+5,py+8,clients[i].win.title,0xffffffff,(struct kg_rect){x,py,136,PANEL_H});
    }
    struct timespec real;struct tm tm;char clock_text[16];
    if(clock_gettime(CLOCK_REALTIME,&real)==0) {
        time_t sec=real.tv_sec;
        if(localtime_r(&sec,&tm)) {
            snprintf(clock_text,sizeof clock_text,"%02d:%02d",tm.tm_hour,tm.tm_min);
            kg_text(screen,screen.width-48,py+8,clock_text,0xffffffff,all);
        }
    }
    /* Draw the client cursor when supplied, otherwise the desktop pointer. */
    if(wl_cursor.pixels && !wl_cursor_hidden)
        kg_blit(screen,mx-wl_hot_x,my-wl_hot_y,wl_cursor,
                (struct kg_rect){0,0,wl_cursor.width,wl_cursor.height},1);
    if(!wl_cursor.pixels && !wl_cursor_hidden)
    for(int y=0;y<15;y++)for(int x=0;x<=y/2 && x<8;x++) {
        int px=mx+x,py2=my+y;
        if(px<screen.width && py2<screen.height)
            screen.pixels[py2*screen.stride+px]=(x==0 || x==y/2 || y==14)?0xff101010:0xffffffff;
    }
    unsigned bytes=mode.bits_per_pixel/8;
    for(int y=0;y<screen.height;y++) {
        int first=0,last=screen.width;
        uint32_t *src=screen.pixels+(size_t)y*screen.stride;
        uint32_t *old=presented?presented+(size_t)y*screen.width:NULL;
        if(have_presented && old) {
            while(first<last && src[first]==old[first])first++;
            while(last>first && src[last-1]==old[last-1])last--;
        }
        if(first==last)continue;
        for(int x=first;x<last;x++) {
            uint32_t p=color_pixel(src[x]);
            for(unsigned b=0;b<bytes;b++)rowbuf[(size_t)(x-first)*bytes+b]=(unsigned char)(p>>(8*b));
        }
        if(lseek(fb,(off_t)y*fixed.line_length+(off_t)first*bytes,SEEK_SET)<0){
            fprintf(stderr,"kdesktop: framebuffer seek failed (errno %d)\n",errno);
            failed=1;running=0;return;
        }
        size_t done=0;
        size_t length=(size_t)(last-first)*bytes;
        while(done<length) {
            ssize_t n=write(fb,rowbuf+done,length-done);
            if(n<0 && errno==EINTR)continue;
            if(n<=0){
                fprintf(stderr,"kdesktop: framebuffer write failed (errno %d)\n",n<0?errno:EIO);
                failed=1;running=0;return;
            }
            done+=(size_t)n;
        }
        if(old)memcpy(old+first,src+first,(size_t)(last-first)*sizeof *old);
    }
    have_presented=presented!=NULL;
    if(tile_received && !tile_presented) {
        tile_presented=1;
        fprintf(stderr,"kdesktop: first client tile presented\n");
    }
    dirty=0;
}
static int apply_message(int i) {
    struct client *p=&clients[i];struct kg_message h=p->header;
    if((h.type==KG_CLIPBOARD_GET || h.type==KG_CLIPBOARD_SET) && !p->win.surface.pixels) {
        if(h.type==KG_CLIPBOARD_GET && h.bytes)return -1;
        if(h.type==KG_CLIPBOARD_SET) {
            if(h.bytes>KG_CLIPBOARD_MAX)return -1;
            memcpy(clipboard,p->payload,h.bytes);clipboard_size=h.bytes;
            clipboard_generation++;
            for(int j=0;j<KG_WINDOWS;j++)
                if(clients[j].win.visible)queue_event(j,KG_EVENT_CLIPBOARD,(int32_t)clipboard_generation,0,0,0);
        }
        size_t n=h.type==KG_CLIPBOARD_GET?clipboard_size:0;
        if(n)memcpy(p->reply,clipboard,n);
        queue_event(i,KG_CLIPBOARD_REPLY,(int32_t)clipboard_generation,0,0,0);
        p->events[p->first].bytes=(uint32_t)n;
        p->closing=1;return 0;
    }
    if(h.type==KG_QUERY && !h.bytes && !p->win.surface.pixels) {
        queue_event(i,KG_EVENT_SCREEN,screen.width,screen.height,0,0);p->closing=1;return 0;
    }
    if(h.type==KG_ACTIVATE && !h.bytes && p->win.surface.pixels) {
        select_window(i);return 0;
    }
    if(h.type==KG_MOVE && !h.bytes && p->win.surface.pixels) {
        int maxx=screen.width-p->win.surface.width;
        int maxy=screen.height-PANEL_H-p->win.surface.height;
        p->win.x=clamp(h.a,0,maxx>0?maxx:0);
        p->win.y=clamp(h.b,TITLE_H,maxy>TITLE_H?maxy:TITLE_H);
        configure_window(i);dirty=1;return 0;
    }
    int create=h.type==KG_CREATE,resize=h.type==KG_RESIZE;
    /* Keep the decorations and content reachable on small displays.
       Validate protocol bounds before applying the screen limits. */
    if(create || resize) {
        if(h.a<1 || h.b<1 || h.a>KG_MAX_W || h.b>KG_MAX_H)return -1;
        h.a=clamp(h.a,1,screen.width);
        h.b=clamp(h.b,1,screen.height-PANEL_H-TITLE_H);
    }
    int rc=kg_window_apply(&p->win,h,p->payload);
    if(rc<0)return -1;
    if(rc>0){p->closing=2;return 0;}
    if(h.type==KG_TILE) {
        tile_received=1;
        if(!p->presented) {
            p->presented=1;
            if(!strcmp(p->win.title,"3D scene"))
                fprintf(stderr,"kdesktop: 3D scene frame received\n");
        }
    }
    if(create) {
#ifdef KG_HOST_TEST
        fprintf(stderr,"test: window created %s\n",p->win.title);
#else
        fprintf(stderr,"kdesktop: window created %s\n",p->win.title);
#endif
        int roomx=screen.width-p->win.surface.width,roomy=screen.height-PANEL_H-p->win.surface.height;
        p->win.x=clamp(50+(i%5)*28,0,roomx>0?roomx:0);
        p->win.y=clamp(65+(i%5)*28,TITLE_H,roomy>TITLE_H?roomy:TITLE_H);
        p->z=++top;configure_window(i);select_window(i);
    }
    if(resize) {
        int maxx=screen.width-p->win.surface.width;
        int maxy=screen.height-PANEL_H-p->win.surface.height;
        p->win.x=clamp(p->win.x,0,maxx);
        p->win.y=clamp(p->win.y,TITLE_H,maxy);
        configure_window(i);
    }
    dirty=1;return 0;
}
static int receive_client(int i) {
    struct client *p=&clients[i];unsigned budget=64;
    while(budget--) {
        unsigned char *dest;size_t need;
        if(p->have<sizeof p->header) {dest=(unsigned char *)&p->header+p->have;need=sizeof p->header-p->have;}
        else {dest=p->payload+p->body;need=p->header.bytes-p->body;}
        if(need) {
            ssize_t n=recv(p->fd,dest,need,MSG_DONTWAIT);
            if(n<0 && errno==EINTR)continue;
            if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK))return 0;
            if(n<=0)return -1;
            if(p->have<sizeof p->header)p->have+=(size_t)n;else p->body+=(size_t)n;
        }
        if(p->have==sizeof p->header) {
            if(p->header.magic!=KG_MAGIC || p->header.bytes>KG_PAYLOAD)return -1;
            if(p->body==p->header.bytes) {
                if(apply_message(i)<0)return -1;
                p->have=p->body=0;
                if(p->closing)return 0;
            }
        }
    }
    return 0;
}
static int flush_client(int i) {
    struct client *p=&clients[i];
    while(p->count) {
        struct kg_message *event=&p->events[p->first];
        size_t total=sizeof(*event)+event->bytes;
        const unsigned char *data=p->sent<sizeof(*event)?
            (const unsigned char *)event:p->reply;
        size_t offset=p->sent<sizeof(*event)?p->sent:p->sent-sizeof(*event);
        size_t left=p->sent<sizeof(*event)?sizeof(*event)-p->sent:total-p->sent;
        ssize_t n=send(p->fd,data+offset,left,MSG_DONTWAIT|MSG_NOSIGNAL);
        if(n<0 && errno==EINTR)continue;
        if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK))return 0;
        if(n<=0)return -1;
        p->sent+=(size_t)n;
        if(p->sent==total){p->sent=0;p->first=(p->first+1)%EVENT_QUEUE;p->count--;}
    }
    return p->closing?-1:0;
}
static int setup(void) {
    for(int i=0;i<KG_WINDOWS;i++)clients[i].fd=-1;
#ifdef KG_HOST_TEST
    const char *fb_path=getenv("KILONS_TEST_FB"),*input_path=getenv("KILONS_TEST_INPUT");
    if(!fb_path || !input_path){errno=EINVAL;return -1;}
#else
    const char *fb_path="/dev/fb0",*input_path="/dev/input/event0";
#endif
    setup_stage=fb_path;
    fb=open(fb_path,O_RDWR|O_CLOEXEC);
    if(fb<0)return -1;
#ifdef KG_HOST_TEST
    setup_stage="framebuffer file information";
    struct stat st;
    if(fstat(fb,&st)<0)return -1;
    if(st.st_size!=640*480*4){errno=EINVAL;return -1;}
    mode=(struct fb_var_screeninfo){.xres=640,.yres=480,.bits_per_pixel=32,
        .red={16,8,0},.green={8,8,0},.blue={0,8,0}};
    fixed=(struct fb_fix_screeninfo){.line_length=640*4};
#else
    setup_stage="framebuffer variable information";
    if(ioctl(fb,FBIOGET_VSCREENINFO,&mode)<0)return -1;
    setup_stage="framebuffer fixed information";
    if(ioctl(fb,FBIOGET_FSCREENINFO,&fixed)<0)return -1;
#endif
    setup_stage="framebuffer format";
    if(mode.xres<640 || mode.yres<480 || mode.xres>2560 || mode.yres>1600 ||
       (mode.bits_per_pixel!=24 && mode.bits_per_pixel!=32) ||
       fixed.line_length<mode.xres*(mode.bits_per_pixel/8) || fixed.line_length>32768 ||
       mode.red.length!=8 || mode.green.length!=8 || mode.blue.length!=8 ||
       mode.red.offset>mode.bits_per_pixel-8 || mode.green.offset>mode.bits_per_pixel-8 ||
       mode.blue.offset>mode.bits_per_pixel-8){errno=EINVAL;return -1;}
    setup_stage="display buffers";
    screen=(struct kg_surface){calloc((size_t)mode.xres*mode.yres,4),(int)mode.xres,(int)mode.yres,(int)mode.xres};
    /* Large displays may exhaust the anonymous arena. Rendering remains
       available without the shadow, using full-row writes. */
    presented=calloc((size_t)mode.xres*mode.yres,sizeof *presented);
    have_presented=0;
    rowbuf=malloc(fixed.line_length);
    if(!screen.pixels || !rowbuf){errno=ENOMEM;return -1;}
    setup_stage=input_path;
    input=open(input_path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if(input<0)return -1;
    setup_stage="local socket";
    listener=socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(listener<0)return -1;
    struct sockaddr_un addr={0};addr.sun_family=AF_UNIX;
    const char *path=kg_socket_path();
    if(strlen(path)>=sizeof addr.sun_path){errno=ENAMETOOLONG;return -1;}
    memcpy(addr.sun_path,path,strlen(path)+1);
    /* A running desktop already owns the exclusive framebuffer and input. */
    setup_stage="remove stale display socket";
    if(unlink(path)<0 && errno!=ENOENT)return -1;
    setup_stage="bind display socket";
    if(bind(listener,(struct sockaddr *)&addr,sizeof addr)<0)return -1;
    socket_bound=1;
    setup_stage="listen on display socket";
    if(listen(listener,KG_WINDOWS)<0)return -1;
    setup_stage="Wayland runtime directory";
    char runtime[80];
#ifdef KG_HOST_TEST
    const char *test_runtime=getenv("KILONS_TEST_RUNTIME");
    if(test_runtime && strlen(test_runtime)<sizeof runtime)strcpy(runtime,test_runtime);
    else
#endif
    {
        int n=snprintf(runtime,sizeof runtime,"/tmp/kilons-runtime-%lu",(unsigned long)getuid());
        if(n<0 || (size_t)n>=sizeof runtime)return -1;
        if(mkdir(runtime,0700)<0 && errno!=EEXIST)return -1;
    }
    struct stat runtime_stat;
    if(lstat(runtime,&runtime_stat)<0 || !S_ISDIR(runtime_stat.st_mode) ||
       runtime_stat.st_uid!=getuid() || (runtime_stat.st_mode&077)) {errno=EACCES;return -1;}
    int pathlen=snprintf(wayland_path,sizeof wayland_path,"%s/wayland-0",runtime);
    if(pathlen<0 || (size_t)pathlen>=sizeof wayland_path) {errno=ENAMETOOLONG;return -1;}
    setup_stage="Wayland server";
    if(setenv("XDG_RUNTIME_DIR",runtime,1)<0 || setenv("WAYLAND_DISPLAY","wayland-0",1)<0)return -1;
    const struct kwl_ops ops={wl_commit,wl_unmap,wl_title,wl_interactive,wl_set_cursor};
    wayland=kwl_server_create(&ops,NULL,screen.width,screen.height);
    if(!wayland)return -1;
    if(unlink(wayland_path)<0 && errno!=ENOENT)return -1;
    if(kwl_server_listen(wayland,wayland_path)<0)return -1;
    mx=screen.width/2;my=screen.height/2;return 0;
}
int main(void) {
#ifdef KILONS_FREETYPE
    (void)kg_font_init("/usr/share/fonts/DejaVuSans.ttf",16);
#endif

    const char *scheme=getenv("KILONS_COLOR_SCHEME");
#ifndef KG_HOST_TEST
    if(!scheme || !*scheme)scheme="/usr/share/color-schemes/BreezeDark.colors";
#endif
    if(scheme && *scheme && kd_colors_load(scheme,&theme)<0)
        fprintf(stderr,"kdesktop: cannot read color scheme %s\n",scheme);
    if(setup()<0) {fprintf(stderr,"kdesktop: setup failed at %s (errno %d)\n",setup_stage,errno);goto out;}
#ifndef KG_HOST_TEST
    if(start_session_bus()<0)fprintf(stderr,"kdesktop: session bus unavailable\n");
    else {
        notify_pid=fork();
        if(notify_pid==0) {
            char *args[]={KG_APP_DIR "knotify",NULL};
            execv(args[0],args);_exit(127);
        }
        if(notify_pid<0)fprintf(stderr,"kdesktop: cannot start notifications\n");
        watcher_pid=fork();
        if(watcher_pid==0) {
            char *args[]={KG_APP_DIR "kstatuswatcher",NULL};
            execv(args[0],args);_exit(127);
        }
        if(watcher_pid<0)fprintf(stderr,"kdesktop: cannot start status watcher\n");
        host_pid=fork();
        if(host_pid==0) {
            char *args[]={KG_APP_DIR "kstatushost",NULL};
            execv(args[0],args);_exit(127);
        }
        if(host_pid<0)fprintf(stderr,"kdesktop: cannot start status host\n");
    }
    const char *xexe=getenv("KILONS_XWAYLAND");
    if(!xexe) {
        if(access("/bin/Xwayland",X_OK)==0)xexe="/bin/Xwayland";
        else if(access("/bin/Xwayland",F_OK)==0)
            fprintf(stderr,"kdesktop: Xwayland not executable (errno %d)\n",errno);
    }
    if(xexe && *xexe) {
        const char *cookie=getenv("KILONS_XWAYLAND_COOKIE");
        xwayland=kxwl_start(wayland,xexe,cookie,getenv("XDG_RUNTIME_DIR"),0);
        if(!xwayland)fprintf(stderr,"kdesktop: Xwayland startup failed (errno %d)\n",errno);
        else {
            fprintf(stderr,"kdesktop: Xwayland session spawned\n");
            /* An opt-in guest fixture runs the X11 client without keyboard timing. */
            if(access("/usr/share/kilons/xwayland-smoke-on-boot",F_OK)==0)
                launch_app("/bin/x11-smoke");
        }
    }
#endif
    menu_refresh();
    launch_app(KG_APP_DIR "kgterm");
    uint64_t last_frame=0,last_second=UINT64_MAX;
    while(running) {
        uint64_t now=milliseconds(),second=now/1000;
        if(second!=last_second){last_second=second;dirty=1;}
        int delay=dirty?(now-last_frame<33?(int)(33-(now-last_frame)):0):100;
        struct pollfd fds[3+KG_WINDOWS+KWL_POLL_COUNT];
        fds[0]=(struct pollfd){listener,POLLIN,0};fds[1]=(struct pollfd){input,POLLIN,0};
        for(int i=0;i<KG_WINDOWS;i++)fds[i+2]=(struct pollfd){clients[i].fd,
            (short)(POLLIN|(clients[i].count?POLLOUT:0)),0};
        kwl_server_pollfds(wayland,fds+2+KG_WINDOWS);
        const int xfd=2+KG_WINDOWS+KWL_POLL_COUNT;
        fds[xfd]=kxwm_pollfd(kxwl_wm(xwayland));
        int n=poll(fds,xfd+1,delay);
        if(n<0 && errno!=EINTR)break;
        kwl_server_dispatch(wayland,fds+2+KG_WINDOWS);
        if(xwayland && kxwm_dispatch(kxwl_wm(xwayland),fds[xfd].revents)<0) {
            fprintf(stderr,"kdesktop: Xwayland connection lost\n");
            kxwl_stop(xwayland);xwayland=NULL;
        }
        if(fds[0].revents&POLLIN) {
            int fd=accept4(listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
            if(fd>=0) {
                int i=0;while(i<KG_WINDOWS && (clients[i].fd>=0 || clients[i].wl))i++;
                if(i==KG_WINDOWS)close(fd);else clients[i]=(struct client){.fd=fd};
            }
        }
        if(fds[1].revents&POLLIN) {
            struct kilons_input_event events[32];
            ssize_t bytes=read(input,events,sizeof events);
            if(bytes>0)for(size_t j=0;j<(size_t)bytes/sizeof events[0];j++)handle_input(events[j]);
        }
        for(int i=0;i<KG_WINDOWS;i++)if(clients[i].fd>=0 && fds[i+2].fd==clients[i].fd) {
            short ev=fds[i+2].revents;
            if(clients[i].closing==2 || (ev&(POLLERR|POLLNVAL)) ||
               ((ev&POLLIN) && !clients[i].closing && receive_client(i)<0) ||
               ((ev&POLLOUT) && flush_client(i)<0) ||
               ((ev&POLLHUP) && !(ev&POLLIN)))close_client(i);
        }
        now=milliseconds();
        if(dirty && running && (now-last_frame>=33 || !last_frame)) {
            render();last_frame=milliseconds();
        }
        if(!dirty)kwl_server_present(wayland,(uint32_t)last_frame);
        int status;pid_t reaped;
        while((reaped=waitpid(-1,&status,WNOHANG))>0) {
            if(reaped==notify_pid){notify_pid=-1;fprintf(stderr,"kdesktop: notifications exited\n");}
            if(reaped==watcher_pid){watcher_pid=-1;fprintf(stderr,"kdesktop: status watcher exited\n");}
            if(reaped==host_pid){host_pid=-1;fprintf(stderr,"kdesktop: status host exited\n");}
            if(reaped==bus_pid){bus_pid=-1;fprintf(stderr,"kdesktop: session bus exited\n");}
            if(reaped==kxwl_pid(xwayland)) {
                fprintf(stderr,"kdesktop: Xwayland exited (status %d)\n",status);
                kxwl_stop(xwayland);xwayland=NULL;
            }
        }
    }
out:
    if(xwayland){kxwl_stop(xwayland);xwayland=NULL;}
#ifndef KG_HOST_TEST
    stop_service(host_pid);
    stop_service(watcher_pid);
    stop_service(notify_pid);
    stop_service(bus_pid);
#endif
    if(wayland) {kwl_server_destroy(wayland);wayland=NULL;}
    for(int i=0;i<KG_WINDOWS;i++)if(clients[i].fd>=0)close_client(i);
    if(listener>=0)close(listener);
    if(socket_bound)unlink(kg_socket_path());
    if(input>=0)close(input);
    if(fb>=0)close(fb);
    kd_catalog_free(&catalog);free(wl_cursor.pixels);free(presented);free(rowbuf);free(screen.pixels);return (failed || running)?1:0;
}
