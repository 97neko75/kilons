/* StatusNotifier host for the kilons desktop. Items are advertised by the
 * StatusNotifierWatcher and activated using the public StatusNotifierItem API. */
#include "../kde/service.h"
#include "../gui/app.h"
#include <sys/input_event.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define WATCH "org.kde.StatusNotifierWatcher"
#define WATCH_PATH "/StatusNotifierWatcher"
#define ITEM_IFACE "org.kde.StatusNotifierItem"
#define MAX_ITEMS 32
static char items[MAX_ITEMS][256];
static unsigned count,selected;
static struct kw_buf out;
static unsigned char input[KW_MAX];
static struct kg_client client={.fd=-1};
static struct kg_surface surface;
static volatile sig_atomic_t stopping;
static void stop(int sig){(void)sig;stopping=1;}
static int index_of(const char *name) {
    for(unsigned i=0;i<count;i++)if(!strcmp(items[i],name))return (int)i;
    return -1;
}
static void add(const char *name) {
    if(!*name || strlen(name)>=sizeof items[0] || index_of(name)>=0 || count>=MAX_ITEMS)return;
    strcpy(items[count++],name);
}
static void remove_item(const char *name) {
    int i=index_of(name);if(i<0)return;
    for(unsigned j=(unsigned)i+1;j<count;j++)strcpy(items[j-1],items[j]);
    count--;if(selected>=count)selected=count?count-1:0;
}
static int send_call(int fd,const char *dest,const char *path,const char *iface,
                     const char *member,const char *sig,size_t *body,int no_reply) {
    (void)fd;
    kw_start(&out,1,kw_serial());out.data[2]=no_reply?1:0;
    kw_field(&out,1,'o',path);kw_field(&out,2,'s',iface);
    kw_field(&out,3,'s',member);kw_field(&out,6,'s',dest);
    kw_field(&out,8,'g',sig);*body=kw_header_end(&out);
    return *body?0:-1;
}
static int send_body(int fd,size_t body) {
    return kw_finish(&out,body)<0?-1:kw_send(fd,&out);
}
static int activate(int fd,int secondary) {
    if(selected>=count)return -1;
    char dest[256],path[256]="/StatusNotifierItem";
    const char *slash=strchr(items[selected],'/');
    size_t n=slash?(size_t)(slash-items[selected]):strlen(items[selected]);
    if(!n || n>=sizeof dest)return -1;
    memcpy(dest,items[selected],n);dest[n]=0;
    if(slash)strcpy(path,slash);
    size_t body;
    if(send_call(fd,dest,path,ITEM_IFACE,secondary?"ContextMenu":"Activate","ii",&body,1)<0)return -1;
    kw_u32(&out,0);kw_u32(&out,0);return send_body(fd,body);
}
static int wait_reply(int fd,uint32_t seq,struct kw_message *m) {
    for(unsigned i=0;i<128;i++) {
        if(kw_receive(fd,input,sizeof input,m)<0)return -1;
        if(m->reply==seq)return m->type==2?0:-1;
    }
    return -1;
}
static int register_host(int fd) {
    char host[128];snprintf(host,sizeof host,"org.kde.StatusNotifierHost-%d",getpid());
    if(kw_bus_method(fd,"Hello","",NULL,NULL,NULL)<0 || kw_bus_request_name(fd,host)<0 ||
       kw_bus_match(fd,"type='signal',sender='org.kde.StatusNotifierWatcher',interface='org.kde.StatusNotifierWatcher'")<0)
        return -1;
    size_t body;
    if(send_call(fd,WATCH,WATCH_PATH,WATCH,"RegisterStatusNotifierHost","s",&body,0)<0)return -1;
    /* kw_start writes the serial in little endian. */
    uint32_t seq=(uint32_t)out.data[8]|(uint32_t)out.data[9]<<8|(uint32_t)out.data[10]<<16|(uint32_t)out.data[11]<<24;
    kw_string(&out,host,0);
    struct kw_message m;
    if(send_body(fd,body)<0 || wait_reply(fd,seq,&m)<0)return -1;
    if(send_call(fd,WATCH,WATCH_PATH,"org.freedesktop.DBus.Properties","Get","ss",&body,0)<0)return -1;
    seq=(uint32_t)out.data[8]|(uint32_t)out.data[9]<<8|(uint32_t)out.data[10]<<16|(uint32_t)out.data[11]<<24;
    kw_string(&out,WATCH,0);kw_string(&out,"RegisteredStatusNotifierItems",0);
    if(send_body(fd,body)<0 || wait_reply(fd,seq,&m)<0)return -1;
    char sig[8];uint32_t bytes;
    if(kw_read_string(&m.body,sig,sizeof sig,1)<0 || strcmp(sig,"as") ||
       kw_read_u32(&m.body,&bytes)<0 || bytes>m.body.size-m.body.pos)return -1;
    size_t end=m.body.pos+bytes;
    while(m.body.pos<end) {
        char item[256];if(kw_read_string(&m.body,item,sizeof item,0)<0 || m.body.pos>end)return -1;
        add(item);
    }
    return 0;
}
static int draw(void) {
    if(!count) {
        if(client.fd>=0)kg_client_close(&client);
        free(surface.pixels);surface=(struct kg_surface){0};return 0;
    }
    int height=48+(int)count*22;
    if(height>600)height=600;
    if(kg_app_size(&surface,360,height)<0)return -1;
    if(client.fd<0 && kg_client_open(&client,"Status area",360,height)<0)return -1;
    struct kg_rect all={0,0,surface.width,surface.height};
    kg_fill(surface,all,0xff202326);
    kg_fill(surface,(struct kg_rect){0,0,360,30},0xff28668b);
    kg_text(surface,10,6,"Status area",0xffffffff,all);
    for(unsigned i=0;i<count;i++) {
        int y=36+(int)i*22;
        if(i==selected)kg_fill(surface,(struct kg_rect){4,y,352,21},0xff354656);
        kg_text(surface,10,y+2,items[i],0xffffffff,all);
    }
    return kg_client_present(&client,surface,all);
}
int main(void) {
    struct sigaction sa={0};sa.sa_handler=stop;sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM,&sa,NULL);sigaction(SIGINT,&sa,NULL);signal(SIGPIPE,SIG_IGN);
    int fd=-1;
    /* The watcher may be starting concurrently with the desktop. */
    for(unsigned attempt=0;attempt<100 && !stopping;attempt++) {
        fd=kw_connect();
        if(fd>=0 && register_host(fd)==0)break;
        if(fd>=0)close(fd);
        fd=-1;struct timespec delay={0,100000000};nanosleep(&delay,NULL);
    }
    if(fd<0)return 1;
    int dirty=1;
    while(!stopping) {
        if(dirty){if(draw()<0)break;dirty=0;}
        struct pollfd fds[]={{fd,POLLIN,0},{client.fd,POLLIN,0}};
        int n=poll(fds,2,-1);
        if(n<0){if(errno==EINTR)continue;break;}
        if(fds[0].revents&(POLLERR|POLLHUP|POLLNVAL))break;
        if(fds[0].revents&POLLIN) {
            struct kw_message m;
            if(kw_receive(fd,input,sizeof input,&m)<0)break;
            if(m.type==4 && !strcmp(m.interface,WATCH)) {
                char name[256];
                if(kw_read_string(&m.body,name,sizeof name,0)==0) {
                    if(!strcmp(m.member,"StatusNotifierItemRegistered"))add(name);
                    else if(!strcmp(m.member,"StatusNotifierItemUnregistered"))remove_item(name);
                    dirty=1;
                }
            }
        }
        if(fds[1].revents&(POLLERR|POLLHUP|POLLNVAL)){kg_client_close(&client);continue;}
        if(fds[1].revents&POLLIN) {
            struct kg_message e;int rc;
            while((rc=kg_client_event(&client,&e))>0) {
                if(e.type==KG_EVENT_CLOSE){kg_client_close(&client);break;}
                if(e.type==KG_EVENT_KEY && e.b && count) {
                    if(e.a==KINPUT_KEY_UP)selected=(selected+count-1)%count;
                    else if(e.a==KINPUT_KEY_DOWN)selected=(selected+1)%count;
                    else if(e.a==KINPUT_KEY_ENTER)(void)activate(fd,0);
                    dirty=1;
                }
                if(e.type==KG_EVENT_POINTER && (e.d&3) && (e.c&e.d&3) && e.b>=36) {
                    unsigned row=(unsigned)(e.b-36)/22;
                    if(row<count){selected=row;(void)activate(fd,!!(e.d&2));dirty=1;}
                }
            }
            if(rc<0)kg_client_close(&client);
        }
    }
    kg_client_close(&client);free(surface.pixels);close(fd);return stopping?0:1;
}
