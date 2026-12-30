#ifdef KILONS_FREETYPE
#include "font.h"
#endif
/* Interactive graphical demo using the public client API. */
#include "app.h"
#include <poll.h>
#include <stdio.h>
#include <errno.h>
int main(void) {
#ifdef KILONS_FREETYPE
    (void)kg_font_init("/usr/share/fonts/DejaVuSans.ttf",16);
#endif

    struct kg_client client;
    struct kg_surface s={0};
    if(kg_app_size(&s,400,240)<0)return 1;
    if(kg_client_open(&client,"Graphics demo",s.width,s.height)<0) {
        fprintf(stderr,"kgdemo: start kdesktop first\n");free(s.pixels);return 1;
    }
    int clicks=0,pressed=0,key=0,dirty=1;
    for(;;) {
        struct kg_rect all={0,0,s.width,s.height},button={24,150,160,40};
        if(dirty) {
            kg_fill(s,all,0xffe4eaf0);
            kg_fill(s,(struct kg_rect){0,0,s.width,48},0xff28668b);
            kg_text(s,24,15,"kilons graphics",0xffffffff,all);
            kg_text(s,24,64,"Window compositor and input",0xff182838,all);
            char text[64];snprintf(text,sizeof text,"Clicks: %d   Key code: %d",clicks,key);
            kg_text(s,24,96,text,0xff182838,all);
            kg_fill(s,button,pressed?0xff16435c:0xff28668b);
            kg_text(s,40,162,"Click here",0xffffffff,button);
            kg_text(s,24,207,"Close with the title bar X.",0xff354656,all);
            if(kg_client_present(&client,s,all)<0)break;
            dirty=0;
        }
        struct pollfd p={client.fd,POLLIN,0};
        int n=poll(&p,1,-1);
        if(n<0 && errno==EINTR)continue;
        if(n<0 || (p.revents&(POLLERR|POLLNVAL)))break;
        struct kg_message m;int rc;
        while((rc=kg_client_event(&client,&m))>0) {
            if(m.type==KG_EVENT_CLOSE)goto done;
            if(m.type==KG_EVENT_CONFIGURE && kg_app_size(&s,m.c,m.d)==0)dirty=1;
            if(m.type==KG_EVENT_KEY && m.b) {key=m.a;dirty=1;}
            if(m.type==KG_EVENT_POINTER) {
                int inside=m.a>=button.x && m.a<button.x+button.w &&
                           m.b>=button.y && m.b<button.y+button.h;
                int down=!!(m.c&1);
                if(down && inside && !pressed){pressed=1;dirty=1;}
                if(!down && pressed){
                    if(inside){
                        clicks++;
#ifdef KG_HOST_TEST
                        fprintf(stderr,"test: demo clicked\n");
#endif
                    }
                    pressed=0;dirty=1;
                }
            }
        }
        if(rc<0 || (p.revents&POLLHUP))break;
    }
done:
    kg_client_close(&client);free(s.pixels);return 0;
}
