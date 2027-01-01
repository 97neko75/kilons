/* Native X11 client for the desktop's rootless Xwayland session. */
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <string.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
int main(void) {
    
    Display *d=NULL;
    for(int attempt=0;attempt<100 && !d;attempt++) {
        d=XOpenDisplay(NULL);
        if(!d)usleep(100000);
    }
    if(!d){fprintf(stderr,"x11-smoke: XOpenDisplay failed\n");return 1;}
    int screen=DefaultScreen(d);
    Window w=XCreateSimpleWindow(d,RootWindow(d,screen),32,32,360,200,1,
                                 BlackPixel(d,screen),WhitePixel(d,screen));
    XStoreName(d,w,"X11 smoke test");
    XMapWindow(d,w);
    GC gc=XCreateGC(d,w,0,NULL);
    XSetForeground(d,gc,BlackPixel(d,screen));
    XFillRectangle(d,w,gc,24,24,200,80);
    XSync(d,False);
    puts("x11-smoke: connected and mapped");fflush(stdout);
    sleep(5);
    XFreeGC(d,gc);XDestroyWindow(d,w);XSync(d,False);XCloseDisplay(d);
    return 0;
}
