/* StatusNotifierWatcher on the session bus. Tracks owners and removes stale
 * registrations when a bus name disappears. */
#include "../kde/service.h"
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define NAME "org.kde.StatusNotifierWatcher"
#define ALT "org.freedesktop.StatusNotifierWatcher"
#define PATH "/StatusNotifierWatcher"
#define IFACE "org.kde.StatusNotifierWatcher"
#define PROPS "org.freedesktop.DBus.Properties"
#define LIMIT 64
struct registration {char name[256],owner[256],path[256];int host;};
static struct registration items[LIMIT];
static struct kw_buf out;
static unsigned char in[KW_MAX];
static int fd=-1;
static volatile sig_atomic_t quit;
static void stop(int sig){(void)sig;quit=1;}
static void start_reply(const struct kw_message *m,const char *sig,const char *error,size_t *body) {
    kw_start(&out,error?3:2,kw_serial());kw_field_u32(&out,5,m->serial);
    kw_field(&out,6,'s',m->sender);if(error)kw_field(&out,4,'s',error);
    kw_field(&out,8,'g',error?"s":sig);*body=kw_header_end(&out);
    if(error)kw_string(&out,"Invalid or unavailable registration",0);
}
static int send_body(size_t body) {
    return kw_finish(&out,body)<0?-1:kw_send(fd,&out);
}
static int reply(const struct kw_message *m,const char *error) {
    if(m->flags&1)return 0;
    size_t body;start_reply(m,"",error,&body);return send_body(body);
}
static void emit(const char *member,const char *name) {
    kw_start(&out,4,kw_serial());kw_field(&out,1,'o',PATH);kw_field(&out,2,'s',IFACE);
    kw_field(&out,3,'s',member);kw_field(&out,8,'g',name?"s":"");
    size_t body=kw_header_end(&out);if(name)kw_string(&out,name,0);
    (void)send_body(body);
}
static unsigned count_host(void) {
    unsigned n=0;for(int i=0;i<LIMIT;i++)if(items[i].name[0] && items[i].host)n++;return n;
}
static void remove_slot(int i) {
    struct registration old=items[i];memset(&items[i],0,sizeof items[i]);
    if(!old.host)emit("StatusNotifierItemUnregistered",old.name);
}
static int register_item(struct kw_message *m,int host) {
    char name[256],owner[256],path[256]="/StatusNotifierItem";
    if(kw_read_string(&m->body,name,sizeof name,0)<0 || m->body.pos!=m->body.size || !*name)
        return reply(m,"org.freedesktop.DBus.Error.InvalidArgs");
    if(name[0]=='/') {
        if(host || strlen(name)>=sizeof path)return reply(m,"org.freedesktop.DBus.Error.InvalidArgs");
        strcpy(path,name);strcpy(name,m->sender);
    }
    /* Verify ownership of well-known names. Unique sender names are trusted
       only when they match the authenticated sender. */
    if(name[0]==':') {
        if(strcmp(name,m->sender))return reply(m,"org.freedesktop.DBus.Error.AccessDenied");
        strcpy(owner,name);
    } else {
        /* A separate connection avoids consuming pending method calls on
         * the service connection while the bus answers GetNameOwner. */
        int query=kw_connect();
        int valid=query>=0 && kw_bus_method(query,"Hello","",NULL,NULL,NULL)==0 &&
                  kw_bus_owner(query,name,owner)==0 && !strcmp(owner,m->sender);
        if(query>=0)close(query);
        if(!valid)return reply(m,"org.freedesktop.DBus.Error.AccessDenied");
    }
    char key[256];
    if(!host && strcmp(path,"/StatusNotifierItem")) {
        int n=snprintf(key,sizeof key,"%s%s",name,path);
        if(n<0 || (size_t)n>=sizeof key)return reply(m,"org.freedesktop.DBus.Error.InvalidArgs");
    } else strcpy(key,name);
    int slot=-1;
    for(int i=0;i<LIMIT;i++) {
        if(items[i].name[0] && items[i].host==host && !strcmp(items[i].name,key))return reply(m,NULL);
        if(!items[i].name[0] && slot<0)slot=i;
    }
    if(slot<0)return reply(m,"org.freedesktop.DBus.Error.LimitsExceeded");
    unsigned hosts=count_host();
    strcpy(items[slot].name,key);strcpy(items[slot].owner,owner);strcpy(items[slot].path,path);
    items[slot].host=host;
    int rc=reply(m,NULL);
    if(host){if(!hosts)emit("StatusNotifierHostRegistered",NULL);}
    else emit("StatusNotifierItemRegistered",key);
    return rc;
}
static void variant(struct kw_buf *b,const char *property) {
    if(!strcmp(property,"IsStatusNotifierHostRegistered")) {
        kw_string(b,"b",1);kw_u32(b,count_host()!=0);
    } else if(!strcmp(property,"ProtocolVersion")) {
        kw_string(b,"i",1);kw_u32(b,0);
    } else {
        kw_string(b,"as",1);kw_u32(b,0);
        size_t len=b->pos-4,begin=b->pos;
        for(int i=0;i<LIMIT;i++)if(items[i].name[0] && !items[i].host)kw_string(b,items[i].name,0);
        uint32_t n=(uint32_t)(b->pos-begin);
        if(b->ok)for(unsigned j=0;j<4;j++)b->data[len+j]=(unsigned char)(n>>(8*j));
    }
}
static int known(const char *p) {
    return !strcmp(p,"RegisteredStatusNotifierItems") ||
        !strcmp(p,"IsStatusNotifierHostRegistered") || !strcmp(p,"ProtocolVersion");
}
static int properties(struct kw_message *m) {
    char iface[256],property[256];size_t body;
    if(kw_read_string(&m->body,iface,sizeof iface,0)<0 ||
       (strcmp(iface,IFACE) && strcmp(iface,ALT)))
        return reply(m,"org.freedesktop.DBus.Error.InvalidArgs");
    if(!strcmp(m->member,"Get")) {
        if(kw_read_string(&m->body,property,sizeof property,0)<0 || !known(property))
            return reply(m,"org.freedesktop.DBus.Error.UnknownProperty");
        if(m->flags&1)return 0;
        start_reply(m,"v",NULL,&body);variant(&out,property);return send_body(body);
    }
    if(!strcmp(m->member,"GetAll")) {
        if(m->flags&1)return 0;
        start_reply(m,"a{sv}",NULL,&body);kw_u32(&out,0);
        size_t len=out.pos-4;kw_align(&out,8);size_t begin=out.pos;
        const char *props[]={"RegisteredStatusNotifierItems","IsStatusNotifierHostRegistered","ProtocolVersion"};
        for(unsigned i=0;i<3;i++){kw_align(&out,8);kw_string(&out,props[i],0);variant(&out,props[i]);}
        uint32_t n=(uint32_t)(out.pos-begin);
        if(out.ok)for(unsigned j=0;j<4;j++)out.data[len+j]=(unsigned char)(n>>(8*j));
        return send_body(body);
    }
    return reply(m,"org.freedesktop.DBus.Error.UnknownMethod");
}
static int dispatch(struct kw_message *m) {
    if(m->type==4 && !strcmp(m->sender,"org.freedesktop.DBus") &&
       !strcmp(m->interface,"org.freedesktop.DBus") &&
       !strcmp(m->member,"NameOwnerChanged")) {
        char name[256],old[256],now[256];
        if(kw_read_string(&m->body,name,sizeof name,0)==0 &&
           kw_read_string(&m->body,old,sizeof old,0)==0 &&
           kw_read_string(&m->body,now,sizeof now,0)==0 && *old && strcmp(old,now)) {
            for(int i=0;i<LIMIT;i++)if(items[i].name[0] &&
                ((!strcmp(name,items[i].owner) && !*now) ||
                 (!strcmp(name,items[i].name) && !strcmp(old,items[i].owner))))remove_slot(i);
        }
        return 0;
    }
    if(m->type!=1)return 0;
    if(strcmp(m->path,PATH))return reply(m,"org.freedesktop.DBus.Error.UnknownObject");
    if(!strcmp(m->interface,PROPS))return properties(m);
    if(!strcmp(m->interface,"org.freedesktop.DBus.Peer") && !strcmp(m->member,"Ping"))return reply(m,NULL);
    if(!strcmp(m->interface,"org.freedesktop.DBus.Introspectable") && !strcmp(m->member,"Introspect")) {
        static const char xml[]="<node><interface name=\"" IFACE "\">"
          "<method name=\"RegisterStatusNotifierItem\"><arg direction=\"in\" type=\"s\"/></method>"
          "<method name=\"RegisterStatusNotifierHost\"><arg direction=\"in\" type=\"s\"/></method>"
          "<property name=\"RegisteredStatusNotifierItems\" type=\"as\" access=\"read\"/>"
          "<property name=\"IsStatusNotifierHostRegistered\" type=\"b\" access=\"read\"/>"
          "<property name=\"ProtocolVersion\" type=\"i\" access=\"read\"/>"
          "<signal name=\"StatusNotifierItemRegistered\"><arg type=\"s\"/></signal>"
          "<signal name=\"StatusNotifierItemUnregistered\"><arg type=\"s\"/></signal>"
          "<signal name=\"StatusNotifierHostRegistered\"/></interface></node>";
        if(m->flags&1)return 0;
        size_t body;start_reply(m,"s",NULL,&body);kw_string(&out,xml,0);return send_body(body);
    }
    if((!strcmp(m->interface,IFACE) || !strcmp(m->interface,ALT)) && !strcmp(m->signature,"s")) {
        if(!strcmp(m->member,"RegisterStatusNotifierItem"))return register_item(m,0);
        if(!strcmp(m->member,"RegisterStatusNotifierHost"))return register_item(m,1);
    }
    return reply(m,"org.freedesktop.DBus.Error.UnknownMethod");
}
int main(void) {
    struct sigaction action={0};
    action.sa_handler=stop;sigemptyset(&action.sa_mask);
    sigaction(SIGTERM,&action,NULL);sigaction(SIGINT,&action,NULL);signal(SIGPIPE,SIG_IGN);
    fd=kw_connect();
    if(fd<0 || kw_bus_method(fd,"Hello","",NULL,NULL,NULL)<0 ||
       kw_bus_request_name(fd,NAME)<0 ||
       kw_bus_match(fd,"type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged'")<0) {
        fprintf(stderr,"kstatuswatcher: cannot register session service\n");if(fd>=0)close(fd);return 1;
    }
    while(!quit) {
        struct pollfd p={fd,POLLIN,0};
        int ready=poll(&p,1,-1);
        if(ready<0 && errno==EINTR)continue;
        if(ready<=0 || (p.revents&(POLLERR|POLLHUP|POLLNVAL)))break;
        if(p.revents&POLLIN) {
            struct kw_message m;
            if(kw_receive(fd,in,sizeof in,&m)<0 || dispatch(&m)<0)break;
        }
    }
    close(fd);return quit?0:1;
}
