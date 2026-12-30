/* Session notification service. The public interface is
 * org.freedesktop.Notifications, with a native kilons popup window. */
#include "../../kernel/include/kilons/version.h"
#include "../kde/dbus_wire.h"
#include "../kde/notification.h"
#include "../gui/app.h"
#include <sys/input_event.h>
#include <poll.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define NAME "org.freedesktop.Notifications"
#define PATH "/org/freedesktop/Notifications"
static struct kn_note notes[KN_SLOTS];
static uint32_t next_id=1;
static int bus=-1,stop,active=-1;
static struct kg_client client={.fd=-1};
static struct kg_surface surface;
static unsigned char incoming[KW_MAX];
static struct kw_buf output;
static void stopping(int sig){(void)sig;stop=1;}
static uint64_t now_ms(void) {
    struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t)<0 || t.tv_sec<0)return 0;
    return (uint64_t)t.tv_sec*1000+(unsigned long)t.tv_nsec/1000000;
}
static int reply_begin(const struct kw_message *m,const char *sig,const char *error,size_t *body) {
    if(m->flags&1)return 0;
    kw_start(&output,error?3:2,kw_serial());kw_field_u32(&output,5,m->serial);
    kw_field(&output,6,'s',m->sender);
    if(error)kw_field(&output,4,'s',error);
    kw_field(&output,8,'g',error?"s":sig);
    *body=kw_header_end(&output);return 1;
}
static int send_body(size_t body) {
    return kw_finish(&output,body)<0?-1:kw_send(bus,&output);
}
static int error_reply(const struct kw_message *m,const char *name,const char *text) {
    size_t body;if(!reply_begin(m,"s",name,&body))return 0;
    kw_string(&output,text,0);return send_body(body);
}
static int signal_start(const char *member,const char *sig,size_t *body) {
    kw_start(&output,4,kw_serial());kw_field(&output,1,'o',PATH);
    kw_field(&output,2,'s',NAME);kw_field(&output,3,'s',member);
    kw_field(&output,8,'g',sig);*body=kw_header_end(&output);return 0;
}
static void remove_note(int i,unsigned reason) {
    uint32_t id=notes[i].id;if(!id)return;
    memset(&notes[i],0,sizeof notes[i]);
    size_t body;signal_start("NotificationClosed","uu",&body);
    kw_u32(&output,id);kw_u32(&output,reason);(void)send_body(body);
}
static void invoke(int i,unsigned action) {
    if(i<0 || action>=notes[i].action_count)return;
    size_t body;signal_start("ActionInvoked","us",&body);
    kw_u32(&output,notes[i].id);kw_string(&output,notes[i].actions[action][0],0);
    (void)send_body(body);remove_note(i,2);
}
static int find(uint32_t id) {
    if(id)for(int i=0;i<KN_SLOTS;i++)if(notes[i].id==id)return i;
    return -1;
}
static uint32_t allocate_id(void) {
    for(unsigned n=0;n<=KN_SLOTS;n++) {
        uint32_t id=next_id++;if(!next_id)next_id=1;
        if(id && find(id)<0)return id;
    }
    return 0;
}
static int handle(struct kw_message *m) {
    if(m->type!=1)return 0;
    if(strcmp(m->path,PATH))return error_reply(m,"org.freedesktop.DBus.Error.UnknownObject","Unknown object");
    if(!strcmp(m->interface,"org.freedesktop.DBus.Peer") && !strcmp(m->member,"Ping")) {
        size_t body;if(reply_begin(m,"",NULL,&body))return send_body(body);return 0;
    }
    if(!strcmp(m->interface,"org.freedesktop.DBus.Introspectable") && !strcmp(m->member,"Introspect")) {
        static const char xml[]="<node><interface name=\"" NAME "\">"
          "<method name=\"GetCapabilities\"><arg direction=\"out\" type=\"as\"/></method>"
          "<method name=\"GetServerInformation\"><arg direction=\"out\" type=\"s\"/><arg direction=\"out\" type=\"s\"/><arg direction=\"out\" type=\"s\"/><arg direction=\"out\" type=\"s\"/></method>"
          "<method name=\"Notify\"><arg direction=\"in\" type=\"s\"/><arg direction=\"in\" type=\"u\"/><arg direction=\"in\" type=\"s\"/><arg direction=\"in\" type=\"s\"/><arg direction=\"in\" type=\"s\"/><arg direction=\"in\" type=\"as\"/><arg direction=\"in\" type=\"a{sv}\"/><arg direction=\"in\" type=\"i\"/><arg direction=\"out\" type=\"u\"/></method>"
          "<method name=\"CloseNotification\"><arg direction=\"in\" type=\"u\"/></method>"
          "<signal name=\"NotificationClosed\"><arg type=\"u\"/><arg type=\"u\"/></signal>"
          "<signal name=\"ActionInvoked\"><arg type=\"u\"/><arg type=\"s\"/></signal></interface></node>";
        size_t body;if(!reply_begin(m,"s",NULL,&body))return 0;
        kw_string(&output,xml,0);return send_body(body);
    }
    if(strcmp(m->interface,NAME))return error_reply(m,"org.freedesktop.DBus.Error.UnknownMethod","Unknown interface");
    size_t body;
    if(!strcmp(m->member,"GetCapabilities") && !*m->signature) {
        if(!reply_begin(m,"as",NULL,&body))return 0;
        kw_u32(&output,0);size_t len=output.pos-4,start=output.pos;
        kw_string(&output,"body",0);kw_string(&output,"actions",0);
        uint32_t n=(uint32_t)(output.pos-start);
        for(unsigned j=0;j<4;j++)output.data[len+j]=(unsigned char)(n>>(8*j));
        return send_body(body);
    }
    if(!strcmp(m->member,"GetServerInformation") && !*m->signature) {
        if(!reply_begin(m,"ssss",NULL,&body))return 0;
        kw_string(&output,"kilons notifications",0);kw_string(&output,"kilons",0);
        kw_string(&output,KILONS_VERSION_STRING,0);kw_string(&output,"1.3",0);return send_body(body);
    }
    if(!strcmp(m->member,"CloseNotification") && !strcmp(m->signature,"u")) {
        uint32_t id;if(kw_read_u32(&m->body,&id)<0)return -1;
        int i=find(id);
        if(i<0)return error_reply(m,"org.freedesktop.Notifications.Error.InvalidNotification","Unknown notification");
        if(reply_begin(m,"",NULL,&body) && send_body(body)<0)return -1;
        remove_note(i,3);return 0;
    }
    if(!strcmp(m->member,"Notify") && !strcmp(m->signature,"susssasa{sv}i")) {
        struct kn_note note;
        if(kn_parse_notify(&note,&m->body,now_ms())<0)
            return error_reply(m,"org.freedesktop.DBus.Error.InvalidArgs","Invalid notification");
        int slot=find(note.id);
        if(slot<0) {
            for(int i=0;i<KN_SLOTS;i++)if(!notes[i].id){slot=i;break;}
            if(slot<0){slot=0;remove_note(slot,4);}
            note.id=allocate_id();
        }
        if(!note.id)return error_reply(m,"org.freedesktop.DBus.Error.LimitsExceeded","No notification IDs");
        notes[slot]=note;active=slot;
#ifdef KILONS_DBUS_HOST_TEST
        fprintf(stderr,"knotify: received %s\n",note.summary);
#endif
        if(!reply_begin(m,"u",NULL,&body))return 0;
        kw_u32(&output,note.id);return send_body(body);
    }
    return error_reply(m,"org.freedesktop.DBus.Error.UnknownMethod","Unknown method");
}
static int register_name(void) {
    static const char dest[]="org.freedesktop.DBus",path[]="/org/freedesktop/DBus";
    for(int step=0;step<2;step++) {
        uint32_t seq=kw_serial();
        kw_start(&output,1,seq);kw_field(&output,1,'o',path);kw_field(&output,2,'s',dest);
        kw_field(&output,3,'s',step?"RequestName":"Hello");kw_field(&output,6,'s',dest);
        kw_field(&output,8,'g',step?"su":"");size_t body=kw_header_end(&output);
        if(step){kw_string(&output,NAME,0);kw_u32(&output,4);}
        if(kw_finish(&output,body)<0 || kw_send(bus,&output)<0)return -1;
        for(;;) {
            struct kw_message m;if(kw_receive(bus,incoming,sizeof incoming,&m)<0)return -1;
            if(m.reply!=seq)continue;
            if(m.type!=2)return -1;
            if(step){uint32_t result;if(kw_read_u32(&m.body,&result)<0 || result!=1)return -1;}
            break;
        }
    }
    return 0;
}
static void text(struct kg_rect clip,int x,int y,const char *s,uint32_t color) {
    /* Wrap at word boundaries. UTF-8 is left intact at byte boundaries. */
    int row=0;
    while(*s && y+row*18<clip.y+clip.h-16) {
        char line[64];size_t n=0,last=0;
        while(s[n] && s[n]!='\n' && n<48 && n+1<sizeof line){if(s[n]==' ')last=n;n++;}
        if(s[n] && s[n]!='\n' && last)n=last;
        memcpy(line,s,n);line[n]=0;kg_text(surface,x,y+row*18,line,color,clip);
        s+=n;if(*s==' ' || *s=='\n')s++;row++;
    }
}
static int draw(void) {
    if(active<0 || !notes[active].id) {
        active=-1;for(int i=0;i<KN_SLOTS;i++)if(notes[i].id){active=i;break;}
    }
    if(active<0) {
        if(client.fd>=0)kg_client_close(&client);
        free(surface.pixels);surface=(struct kg_surface){0};return 0;
    }
    if(client.fd<0) {
        if(kg_app_size(&surface,420,200)<0 || kg_client_open(&client,"Notifications",420,200)<0)return -1;
    }
    struct kg_rect all={0,0,surface.width,surface.height};
    struct kn_note *n=&notes[active];
    kg_fill(surface,all,0xff202c38);
    kg_fill(surface,(struct kg_rect){0,0,surface.width,29},0xff28668b);
    kg_text(surface,10,5,n->app[0]?n->app:"Notifications",0xffffffff,all);
    text((struct kg_rect){8,33,404,42},10,35,n->summary,0xffffffff);
    text((struct kg_rect){8,77,404,90},10,78,n->body,0xffdce9ed);
    for(unsigned i=0;i<n->action_count;i++) {
        char label[80];snprintf(label,sizeof label,"%u: %s",i+1,n->actions[i][1]);
        kg_text(surface,10+(int)(i%3)*136,168+(int)(i/3)*12,label,0xff8ae3a6,all);
    }
    return kg_client_present(&client,surface,all);
}
int main(void) {
    struct sigaction action={0};
    action.sa_handler=stopping;sigemptyset(&action.sa_mask);
    sigaction(SIGTERM,&action,NULL);sigaction(SIGINT,&action,NULL);signal(SIGPIPE,SIG_IGN);
    bus=kw_connect();if(bus<0 || register_name()<0){fprintf(stderr,"knotify: bus registration failed\n");return 1;}
    int dirty=0;
    while(!stop) {
        if(dirty){if(draw()<0)break;dirty=0;}
        uint64_t now=now_ms(),nearest=UINT64_MAX;
        for(int i=0;i<KN_SLOTS;i++)if(notes[i].id && notes[i].deadline) {
            if(notes[i].deadline<=now){remove_note(i,1);dirty=1;}
            else if(notes[i].deadline<nearest)nearest=notes[i].deadline;
        }
        if(dirty)continue;
        int timeout=nearest==UINT64_MAX?-1:nearest-now>2147483647U?2147483647:(int)(nearest-now);
        struct pollfd fds[]={{bus,POLLIN,0},{client.fd,POLLIN,0}};
        int n=poll(fds,2,timeout);
        if(n<0){if(errno==EINTR)continue;break;}
        if(fds[0].revents&(POLLERR|POLLHUP|POLLNVAL))break;
        if(fds[0].revents&POLLIN) {
            struct kw_message m;
            if(kw_receive(bus,incoming,sizeof incoming,&m)<0 || handle(&m)<0)break;
            dirty=1;
        }
        if(fds[1].revents&(POLLERR|POLLHUP|POLLNVAL)) {
            if(active>=0)remove_note(active,2);
            kg_client_close(&client);dirty=1;
        }
        if(fds[1].revents&POLLIN) {
            struct kg_message e;int rc;
            while((rc=kg_client_event(&client,&e))>0) {
                if(active<0 || !notes[active].id)continue;
                if(e.type==KG_EVENT_CLOSE || (e.type==KG_EVENT_KEY && e.b && e.a==1)) {
                    remove_note(active,2);dirty=1;
                } else if(e.type==KG_EVENT_POINTER && (e.d&1) && (e.c&1) && e.b>=160) {
                    unsigned a=(unsigned)(e.b-160)/12*3+(unsigned)(e.a<0?0:e.a)/136;
                    invoke(active,a);dirty=1;
                } else if(e.type==KG_EVENT_KEY && e.b && e.a>=2 && e.a<=10) {
                    invoke(active,(unsigned)(e.a-2));dirty=1;
                }
            }
            if(rc<0){if(active>=0)remove_note(active,2);kg_client_close(&client);dirty=1;}
        }
    }
    kg_client_close(&client);free(surface.pixels);if(bus>=0)close(bus);return stop?0:1;
}
