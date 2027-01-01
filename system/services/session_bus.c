/* Local D-Bus session message bus. Implements the standard wire format and
 * a bounded set of bus methods. Unix FD passing is not advertised. */
#ifndef _GNU_SOURCE
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <dirent.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>
#include "../kde/desktop_entry.h"
#ifdef KILONS_BUS_HOST_TEST
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

#define PEERS 128
#define NAMES 256
#define RULES 32
#define MESSAGE_MAX 65536U
#define QUEUE_MAX (MESSAGE_MAX*2U)
#define HEADER_MAX 4096U
#define BUS_NAME "org.freedesktop.DBus"
#define BUS_PATH "/org/freedesktop/DBus"
#define ACTIVATABLE 128
#define PENDING 128
#define START_TIMEOUT_MS 10000
struct peer {
    int fd,auth,hello,closing;
    unsigned uid,gid,pid;
    uint32_t id;
    unsigned char *in,*out;
    size_t used,queued,sent,in_capacity,out_capacity;
    char unique[32],rules[RULES][256];
};
struct name {char text[256];int owner[PEERS];unsigned flags[PEERS],count;};
static struct peer peers[PEERS];
static struct name names[NAMES];
struct service_entry {
    char name[256],exec[2048];
    pid_t pid;
    uint64_t deadline;
    int starting;
};
static struct service_entry services[ACTIVATABLE];
static unsigned service_count;
static uint32_t next_id=1,serial=1;
static char guid[33];
static size_t align_to(size_t n,size_t a){return (n+a-1)&~(a-1);}
static uint32_t read32(const unsigned char *p,int little) {
    if(little)return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
    return (uint32_t)p[3]|(uint32_t)p[2]<<8|(uint32_t)p[1]<<16|(uint32_t)p[0]<<24;
}
static void put32(unsigned char *p,uint32_t n,int little) {
    for(unsigned i=0;i<4;i++)p[little?i:3-i]=(unsigned char)(n>>(8*i));
}
/* Grow only as traffic arrives. Limits are per connection, including data
 * waiting for a slow reader. Preserve the old buffer on allocation failure. */
static int reserve(unsigned char **buffer,size_t *capacity,size_t needed,size_t limit) {
    if(needed>limit)return 0;
    if(needed<=*capacity)return 1;
    size_t n=*capacity?*capacity:1024;
    while(n<needed)n=n>limit/2?limit:n*2;
    unsigned char *next=realloc(*buffer,n);
    if(!next)return 0;
    *buffer=next;*capacity=n;return 1;
}
static int enqueue(struct peer *p,const void *buf,size_t n) {
    if(p->closing || n>QUEUE_MAX-p->queued){p->closing=1;return 0;}
    if(p->sent && (p->sent>p->out_capacity || p->queued+n>p->out_capacity-p->sent)) {
        memmove(p->out,p->out+p->sent,p->queued);p->sent=0;
    }
    if(!reserve(&p->out,&p->out_capacity,p->sent+p->queued+n,QUEUE_MAX)) {
        p->closing=1;return 0;
    }
    if(n)memcpy(p->out+p->sent+p->queued,buf,n);
    p->queued+=n;return 1;
}
static void line(struct peer *p,const char *s){enqueue(p,s,strlen(s));}
static int valid_name(const char *s,int unique) {
    if(!s || !*s || strlen(s)>255)return 0;
    if(unique && *s==':')s++;
    else if(*s==':')return 0;
    int dot=0,start=1;
    for(;*s;s++) {
        unsigned char c=(unsigned char)*s;
        if(c=='.'){if(start)return 0;dot=1;start=1;continue;}
        if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||c=='_'||c=='-'||
             (c>='0'&&c<='9' && (!start||unique))))return 0;
        start=0;
    }
    return dot && !start;
}
static int find_peer(const char *s) {
    if(!s)return -1;
    for(int i=0;i<PEERS;i++)if(peers[i].fd>=0 && peers[i].hello && !strcmp(s,peers[i].unique))return i;
    for(int i=0;i<NAMES;i++)if(names[i].count && !strcmp(s,names[i].text))return names[i].owner[0];
    return -1;
}
struct message {
    int little,type,flags;
    uint32_t serial,reply;
    char path[256],interface[256],member[256],error[256],dest[256],sender[256],sig[256];
    const unsigned char *body;
    size_t length;
};
struct pending_call {
    int used,peer,start_request,service;
    uint32_t peer_id;
    struct message message;
    unsigned char *body;
};
static struct pending_call pending[PENDING];
static uint64_t monotonic_ms(void) {
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)<0 || t.tv_sec<0)return 0;
    return (uint64_t)t.tv_sec*1000+(unsigned long)t.tv_nsec/1000000;
}
/* Read standard D-Bus service files from the XDG data directories.
 * Earlier directories shadow later ones. Exec is parsed without a shell. */
static void service_directory(const char *base) {
    if(!base || *base!='/' || service_count==ACTIVATABLE)return;
    char dir[1024];
    int n=snprintf(dir,sizeof dir,"%s/dbus-1/services",base);
    if(n<0 || (size_t)n>=sizeof dir)return;
    DIR *d=opendir(dir);if(!d)return;
    struct dirent *entry;
    while(service_count<ACTIVATABLE && (entry=readdir(d))) {
        size_t len=strlen(entry->d_name);
        if(len<9 || strcmp(entry->d_name+len-8,".service"))continue;
        char path[1536];
        n=snprintf(path,sizeof path,"%s/%s",dir,entry->d_name);
        if(n<0 || (size_t)n>=sizeof path)continue;
        struct stat st;if(lstat(path,&st)<0 || !S_ISREG(st.st_mode))continue;
        FILE *f=fopen(path,"r");if(!f)continue;
        char linebuf[4096],name[256]="",exec[2048]="";int section=0,bad=0;
        while(fgets(linebuf,sizeof linebuf,f)) {
            size_t k=strlen(linebuf);
            if(k==sizeof linebuf-1 && linebuf[k-1]!='\n'){bad=1;break;}
            while(k && (linebuf[k-1]=='\n' || linebuf[k-1]=='\r'))linebuf[--k]=0;
            if(linebuf[0]=='['){section=!strcmp(linebuf,"[D-BUS Service]");continue;}
            if(!section)continue;
            char *eq=strchr(linebuf,'=');if(!eq)continue;
            *eq++=0;
            if(!strcmp(linebuf,"Name")) {
                if(strlen(eq)>=sizeof name){bad=1;break;}strcpy(name,eq);
            } else if(!strcmp(linebuf,"Exec")) {
                if(strlen(eq)>=sizeof exec){bad=1;break;}strcpy(exec,eq);
            }
        }
        if(ferror(f))bad=1;
        fclose(f);
        if(bad || !valid_name(name,0) || !*exec || !strcmp(name,BUS_NAME))continue;
        unsigned i=0;while(i<service_count && strcmp(services[i].name,name))i++;
        if(i<service_count)continue;
        strcpy(services[i].name,name);strcpy(services[i].exec,exec);service_count++;
    }
    closedir(d);
}
static void load_services(void) {
    const char *home=getenv("XDG_DATA_HOME");
    char fallback[1024];
    if(!home || !*home) {
        const char *h=getenv("HOME");
        if(h && *h=='/') {
            int n=snprintf(fallback,sizeof fallback,"%s/.local/share",h);
            if(n>0 && (size_t)n<sizeof fallback)home=fallback;
        }
    }
    service_directory(home);
    const char *dirs=getenv("XDG_DATA_DIRS");
    if(!dirs || !*dirs)dirs="/usr/local/share:/usr/share";
    for(const char *p=dirs;*p;) {
        const char *end=strchr(p,':');size_t n=end?(size_t)(end-p):strlen(p);
        if(n && n<1024){char base[1024];memcpy(base,p,n);base[n]=0;service_directory(base);}
        if(!end)break;
        p=end+1;
    }
}
static int service_index(const char *name) {
    for(unsigned i=0;i<service_count;i++)if(!strcmp(services[i].name,name))return (int)i;
    return -1;
}
static int copy_string(char *out,size_t cap,const unsigned char *b,size_t n) {
    if(n>=cap || memchr(b,0,n))return 0;
    memcpy(out,b,n);out[n]=0;return 1;
}
static int parse(const unsigned char *b,size_t n,struct message *m) {
    if(n<16 || (b[0]!='l' && b[0]!='B') || b[3]!=1 || b[1]<1 || b[1]>4)return 0;
    memset(m,0,sizeof *m);m->little=b[0]=='l';m->type=b[1];m->flags=b[2];
    uint32_t body=read32(b+4,m->little),fields=read32(b+12,m->little);
    m->serial=read32(b+8,m->little);
    if(!m->serial || fields>HEADER_MAX || fields>n-16)return 0;
    size_t end=16+fields,pos=16,offset=align_to(end,8);
    if(offset>n || body!=n-offset)return 0;
    unsigned seen=0;
    while(pos<end) {
        pos=align_to(pos,8);
        if(pos>=end || end-pos<4)return 0;
        unsigned field=b[pos++],sl=b[pos++];
        if(sl!=1 || pos+2>end || b[pos+1])return 0;
        unsigned char type=b[pos];pos+=2;
        if(!field || field>9 || (seen&(1U<<field)))return 0;
        seen|=1U<<field;
        static const char types[]=" o s s s u s s g u";
        const char expected[]={0,'o','s','s','s','u','s','s','g','u'};
        (void)types;
        if(type!=expected[field])return 0;
        if(type=='u') {
            pos=align_to(pos,4);if(pos+4>end)return 0;
            uint32_t v=read32(b+pos,m->little);pos+=4;
            if(field==5)m->reply=v;
            if(field==9 && v)return 0; /* no negotiated descriptors */
        } else {
            size_t len;
            if(type=='g'){if(pos>=end)return 0;len=b[pos++];}
            else {pos=align_to(pos,4);if(pos+4>end)return 0;len=read32(b+pos,m->little);pos+=4;}
            if(len>=end-pos || b[pos+len])return 0;
            char *target=field==1?m->path:field==2?m->interface:field==3?m->member:
                field==4?m->error:field==6?m->dest:field==7?m->sender:field==8?m->sig:NULL;
            if(!target || !copy_string(target,256,b+pos,len))return 0;
            pos+=len+1;
        }
    }
    if((m->type==1 && (!m->path[0] || !m->member[0])) ||
       (m->type==4 && (!m->path[0] || !m->interface[0] || !m->member[0])) ||
       ((m->type==2 || m->type==3) && !m->reply) || (m->type==3 && !m->error[0]) ||
       (body && !m->sig[0]))return 0;
    m->body=b+offset;m->length=body;return 1;
}
/* A bounded wire encoder. Positions are relative to the message start. */
struct builder {unsigned char data[MESSAGE_MAX];size_t pos;int little,ok;};
static void align_b(struct builder *b,size_t a) {
    size_t n=align_to(b->pos,a);
    if(n>sizeof b->data){b->ok=0;return;}
    memset(b->data+b->pos,0,n-b->pos);b->pos=n;
}
static void bytes(struct builder *b,const void *p,size_t n) {
    if(n>sizeof b->data-b->pos){b->ok=0;return;}
    memcpy(b->data+b->pos,p,n);b->pos+=n;
}
static void byte(struct builder *b,unsigned n){unsigned char c=(unsigned char)n;bytes(b,&c,1);}
static void u32(struct builder *b,uint32_t n) {unsigned char v[4];align_b(b,4);put32(v,n,b->little);bytes(b,v,4);}
static void str(struct builder *b,const char *s,int sig) {
    size_t n=strlen(s);
    if(sig){if(n>255){b->ok=0;return;}byte(b,(unsigned)n);}
    else {if(n>UINT32_MAX){b->ok=0;return;}u32(b,(uint32_t)n);}
    bytes(b,s,n+1);
}
static void field_s(struct builder *b,int code,int type,const char *s) {
    if(!s || !*s)return;
    align_b(b,8);byte(b,code);byte(b,1);byte(b,type);byte(b,0);
    str(b,s,type=='g');
}
static void field_u(struct builder *b,int code,uint32_t v) {
    align_b(b,8);byte(b,code);byte(b,1);byte(b,'u');byte(b,0);u32(b,v);
}
static void start(struct builder *b,int type,int little,uint32_t seq) {
    memset(b,0,sizeof *b);b->pos=16;b->little=little;b->ok=1;
    b->data[0]=little?'l':'B';b->data[1]=(unsigned char)type;b->data[3]=1;
    put32(b->data+8,seq,little);
}
static size_t finish_header(struct builder *b) {
    if(!b->ok || b->pos<16)return 0;
    put32(b->data+12,(uint32_t)(b->pos-16),b->little);
    align_b(b,8);return b->pos;
}
static void finish(struct builder *b,size_t body) {
    if(!body || body>b->pos || !b->ok){b->ok=0;return;}
    put32(b->data+4,(uint32_t)(b->pos-body),b->little);
}
static uint32_t next_serial(void){uint32_t s=serial++;if(!s)s=serial++;return s;}
static void deliver(int target,struct builder *b) {
    if(target>=0 && target<PEERS && peers[target].fd>=0 && b->ok)
        enqueue(&peers[target],b->data,b->pos);
}
static void response(int target,const struct message *call,const char *signature,const char *value,
                     int number,const char *error) {
    if(call->flags&1)return;
    static struct builder b;start(&b,error?3:2,1,next_serial());
    field_u(&b,5,call->serial);field_s(&b,6,'s',peers[target].unique);
    field_s(&b,7,'s',BUS_NAME);if(error)field_s(&b,4,'s',error);
    if(error)signature="s";
    field_s(&b,8,'g',signature);size_t body=finish_header(&b);
    if(signature && !strcmp(signature,"s"))str(&b,value?value:"",0);
    else if(signature && !strcmp(signature,"u"))u32(&b,(uint32_t)number);
    else if(signature && !strcmp(signature,"b"))u32(&b,!!number);
    finish(&b,body);deliver(target,&b);
}
static int start_service(int index) {
    struct service_entry *s=&services[index];
    if(s->starting)return 0;
    struct kd_entry entry={0};
    strcpy(entry.exec,s->exec);
    struct kd_argv args;
    if(kd_entry_argv(&entry,NULL,NULL,&args)<0)return -1;
    pid_t pid=fork();
    if(pid<0)return -1;
    if(!pid){execvp(args.v[0],args.v);_exit(127);}
    s->pid=pid;s->starting=1;s->deadline=monotonic_ms()+START_TIMEOUT_MS;
    return 0;
}
/* Hold calls until the service claims its name. Each queued message owns
 * its body and is tied to a connection generation, not a reusable slot. */
static int queue_service(int peer,const struct message *m,int index,int start_request) {
    int slot=0;while(slot<PENDING && pending[slot].used)slot++;
    if(slot==PENDING)return -1;
    unsigned char *body=malloc(m->length?m->length:1);
    if(!body)return -1;
    if(m->length)memcpy(body,m->body,m->length);
    if(start_service(index)<0){free(body);return -1;}
    pending[slot]=(struct pending_call){1,peer,start_request,index,peers[peer].id,*m,body};
    pending[slot].message.body=body;
    return 0;
}
static void route(int,const struct message *);
static void process_services(void) {
    uint64_t now=monotonic_ms();
    int status;pid_t reaped;
    while((reaped=waitpid(-1,&status,WNOHANG))>0) {
        for(unsigned i=0;i<service_count;i++)if(services[i].pid==reaped) {
            services[i].pid=0;
            if(services[i].starting)services[i].deadline=0;
            break;
        }
    }
    for(unsigned i=0;i<service_count;i++)if(services[i].starting) {
        struct service_entry *s=&services[i];
        if(find_peer(s->name)>=0)s->starting=0;
        else if(!s->deadline || now>=s->deadline) {
            s->starting=0;
            if(s->pid>0){kill(s->pid,SIGTERM);s->pid=0;}
        }
    }
    for(int i=0;i<PENDING;i++)if(pending[i].used) {
        struct pending_call call=pending[i];
        struct service_entry *s=&services[call.service];
        int owner=find_peer(s->name);
        if(owner<0 && s->starting)continue;
        pending[i]=(struct pending_call){0};
        if(peers[call.peer].fd>=0 && peers[call.peer].id==call.peer_id) {
            if(owner<0)response(call.peer,&call.message,NULL,"Service failed to start",0,
                                "org.freedesktop.DBus.Error.Spawn.ExecFailed");
            else if(call.start_request)response(call.peer,&call.message,"u",NULL,1,NULL);
            else route(call.peer,&call.message);
        }
        free(call.body);
    }
}
static int match_rule(const char *,const struct message *,const char *);
static void signal_name(int target,const char *member,const char *a,const char *bval,const char *c) {
    static struct builder b;start(&b,4,1,next_serial());
    field_s(&b,1,'o',BUS_PATH);field_s(&b,2,'s',BUS_NAME);field_s(&b,3,'s',member);
    if(target>=0)field_s(&b,6,'s',peers[target].unique);
    field_s(&b,7,'s',BUS_NAME);field_s(&b,8,'g',c?"sss":"s");
    size_t body=finish_header(&b);str(&b,a,0);if(c){str(&b,bval,0);str(&b,c,0);}finish(&b,body);
    if(target>=0){deliver(target,&b);return;}
    /* Evaluate the same match rules for bus-generated and routed signals. */
    struct message message;
    if(!parse(b.data,b.pos,&message))return;
    for(int i=0;i<PEERS;i++)if(peers[i].fd>=0 && peers[i].hello) {
        for(unsigned j=0;j<RULES;j++)if(match_rule(peers[i].rules[j],&message,BUS_NAME)) {
            deliver(i,&b);break;
        }
    }
}
static void changed(const char *name,int old,int now) {
    const char *a=old>=0?peers[old].unique:"",*b=now>=0?peers[now].unique:"";
    if(old>=0)signal_name(old,"NameLost",name,NULL,NULL);
    if(now>=0)signal_name(now,"NameAcquired",name,NULL,NULL);
    signal_name(-1,"NameOwnerChanged",name,a,b);
}
static int body_string(const struct message *m,char out[256],size_t *pos) {
    *pos=align_to(*pos,4);if(*pos>m->length || m->length-*pos<4)return 0;
    uint32_t n=read32(m->body+*pos,m->little);*pos+=4;
    if(n>=m->length-*pos || m->body[*pos+n] || !copy_string(out,256,m->body+*pos,n))return 0;
    *pos+=n+1;return 1;
}
static int name_slot(const char *s,int create) {
    int empty=-1;
    for(int i=0;i<NAMES;i++) {
        if(names[i].count && !strcmp(names[i].text,s))return i;
        if(!names[i].count && empty<0)empty=i;
    }
    if(create && empty>=0){strcpy(names[empty].text,s);return empty;}
    return -1;
}
static void remove_owner(int slot,int who) {
    struct name *n=&names[slot];unsigned i=0;
    while(i<n->count && n->owner[i]!=who)i++;
    if(i==n->count)return;
    int old=n->owner[0];
    for(unsigned j=i+1;j<n->count;j++){n->owner[j-1]=n->owner[j];n->flags[j-1]=n->flags[j];}
    n->count--;
    if(i==0)changed(n->text,old,n->count?n->owner[0]:-1);
}
static void method(int i,const struct message *m) {
    struct peer *p=&peers[i];
    if(strcmp(m->path,BUS_PATH)) {
        response(i,m,NULL,NULL,0,"org.freedesktop.DBus.Error.UnknownMethod");return;
    }
    if(p->hello && !strcmp(m->interface,"org.freedesktop.DBus.Peer") && !m->sig[0]) {
        if(!strcmp(m->member,"Ping")) {response(i,m,NULL,NULL,0,NULL);return;}
        if(!strcmp(m->member,"GetMachineId")) {response(i,m,"s",guid,0,NULL);return;}
    }
    if(p->hello && !strcmp(m->interface,"org.freedesktop.DBus.Introspectable") &&
       !strcmp(m->member,"Introspect") && !m->sig[0]) {
        static const char xml[]=
          "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
          "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">"
          "<node><interface name=\"org.freedesktop.DBus\">"
          "<method name=\"Hello\"><arg direction=\"out\" type=\"s\"/></method>"
          "<method name=\"GetId\"><arg direction=\"out\" type=\"s\"/></method>"
          "<method name=\"ListNames\"><arg direction=\"out\" type=\"as\"/></method>"
          "<method name=\"ListActivatableNames\"><arg direction=\"out\" type=\"as\"/></method>"
          "<method name=\"StartServiceByName\"><arg direction=\"in\" type=\"s\"/><arg direction=\"in\" type=\"u\"/><arg direction=\"out\" type=\"u\"/></method>"
          "<method name=\"ListQueuedOwners\"><arg direction=\"in\" type=\"s\"/><arg direction=\"out\" type=\"as\"/></method>"
          "<method name=\"NameHasOwner\"><arg direction=\"in\" type=\"s\"/><arg direction=\"out\" type=\"b\"/></method>"
          "<method name=\"GetNameOwner\"><arg direction=\"in\" type=\"s\"/><arg direction=\"out\" type=\"s\"/></method>"
          "<method name=\"RequestName\"><arg direction=\"in\" type=\"s\"/><arg direction=\"in\" type=\"u\"/><arg direction=\"out\" type=\"u\"/></method>"
          "<method name=\"ReleaseName\"><arg direction=\"in\" type=\"s\"/><arg direction=\"out\" type=\"u\"/></method>"
          "<method name=\"AddMatch\"><arg direction=\"in\" type=\"s\"/></method>"
          "<method name=\"RemoveMatch\"><arg direction=\"in\" type=\"s\"/></method>"
          "<method name=\"GetConnectionUnixUser\"><arg direction=\"in\" type=\"s\"/><arg direction=\"out\" type=\"u\"/></method>"
          "<method name=\"GetConnectionUnixProcessID\"><arg direction=\"in\" type=\"s\"/><arg direction=\"out\" type=\"u\"/></method>"
          "<method name=\"GetConnectionCredentials\"><arg direction=\"in\" type=\"s\"/><arg direction=\"out\" type=\"a{sv}\"/></method>"
          "<signal name=\"NameOwnerChanged\"><arg type=\"s\"/><arg type=\"s\"/><arg type=\"s\"/></signal>"
          "<signal name=\"NameAcquired\"><arg type=\"s\"/></signal>"
          "<signal name=\"NameLost\"><arg type=\"s\"/></signal></interface>"
          "<interface name=\"org.freedesktop.DBus.Peer\"><method name=\"Ping\"/>"
          "<method name=\"GetMachineId\"><arg direction=\"out\" type=\"s\"/></method></interface>"
          "<interface name=\"org.freedesktop.DBus.Introspectable\"><method name=\"Introspect\">"
          "<arg direction=\"out\" type=\"s\"/></method></interface></node>";
        response(i,m,"s",xml,0,NULL);return;
    }
    if(m->interface[0] && strcmp(m->interface,BUS_NAME)) {
        response(i,m,NULL,NULL,0,"org.freedesktop.DBus.Error.UnknownMethod");return;
    }
    if(!strcmp(m->member,"Hello") && !m->sig[0] && !p->hello) {
        p->hello=1;response(i,m,"s",p->unique,0,NULL);
        signal_name(i,"NameAcquired",p->unique,NULL,NULL);
        signal_name(-1,"NameOwnerChanged",p->unique,"",p->unique);return;
    }
    if(!p->hello){p->closing=1;return;}
    if(!strcmp(m->member,"GetId") && !m->sig[0]){response(i,m,"s",guid,0,NULL);return;}
    if(!strcmp(m->member,"ListActivatableNames") && !m->sig[0]) {
        if(m->flags&1)return;
        static struct builder b;start(&b,2,1,next_serial());field_u(&b,5,m->serial);
        field_s(&b,6,'s',p->unique);field_s(&b,7,'s',BUS_NAME);field_s(&b,8,'g',"as");
        size_t body=finish_header(&b);u32(&b,0);size_t len=b.pos-4,begin=b.pos;
        for(unsigned j=0;j<service_count;j++)str(&b,services[j].name,0);
        put32(b.data+len,(uint32_t)(b.pos-begin),1);finish(&b,body);deliver(i,&b);return;
    }
    if(!strcmp(m->member,"ListNames") && !m->sig[0]) {
        if(m->flags&1)return;
        static struct builder b;start(&b,2,1,next_serial());field_u(&b,5,m->serial);
        field_s(&b,6,'s',p->unique);field_s(&b,7,'s',BUS_NAME);field_s(&b,8,'g',"as");
        size_t body=finish_header(&b);u32(&b,0);size_t lenpos=b.pos-4,begin=b.pos;
        str(&b,BUS_NAME,0);
        for(int j=0;j<PEERS;j++)if(peers[j].fd>=0 && peers[j].hello)str(&b,peers[j].unique,0);
        for(int j=0;j<NAMES;j++)if(names[j].count)str(&b,names[j].text,0);
        put32(b.data+lenpos,(uint32_t)(b.pos-begin),1);finish(&b,body);deliver(i,&b);return;
    }
    char name[256];size_t pos=0;
    if(!strcmp(m->sig,"s") || !strcmp(m->sig,"su")) {
        if(!body_string(m,name,&pos))goto invalid;
    } else goto unknown;
    if(!strcmp(m->member,"NameHasOwner") && !strcmp(m->sig,"s")) {
        response(i,m,"b",NULL,!strcmp(name,BUS_NAME)||find_peer(name)>=0,NULL);return;
    }
    if(!strcmp(m->member,"GetNameOwner") && !strcmp(m->sig,"s")) {
        int owner=find_peer(name);
        if(!strcmp(name,BUS_NAME))response(i,m,"s",BUS_NAME,0,NULL);
        else if(owner>=0)response(i,m,"s",peers[owner].unique,0,NULL);
        else response(i,m,NULL,"No owner for name",0,"org.freedesktop.DBus.Error.NameHasNoOwner");
        return;
    }
    if(!strcmp(m->member,"ListQueuedOwners") && !strcmp(m->sig,"s")) {
        int slot=name_slot(name,0),unique=find_peer(name);
        if(slot<0 && unique<0 && strcmp(name,BUS_NAME)) {
            response(i,m,NULL,"No owner for name",0,"org.freedesktop.DBus.Error.NameHasNoOwner");return;
        }
        if(m->flags&1)return;
        static struct builder b;start(&b,2,1,next_serial());field_u(&b,5,m->serial);
        field_s(&b,6,'s',p->unique);field_s(&b,7,'s',BUS_NAME);field_s(&b,8,'g',"as");
        size_t body=finish_header(&b);u32(&b,0);size_t length=b.pos-4,begin=b.pos;
        if(slot>=0) {
            for(unsigned j=0;j<names[slot].count;j++)str(&b,peers[names[slot].owner[j]].unique,0);
        } else str(&b,unique>=0?peers[unique].unique:BUS_NAME,0);
        put32(b.data+length,(uint32_t)(b.pos-begin),1);finish(&b,body);deliver(i,&b);return;
    }
    if(!strcmp(m->member,"GetConnectionCredentials") && !strcmp(m->sig,"s")) {
        int owner=find_peer(name),self=!strcmp(name,BUS_NAME);
        if(owner<0 && !self) {
            response(i,m,NULL,"No owner for name",0,"org.freedesktop.DBus.Error.NameHasNoOwner");return;
        }
        if(m->flags&1)return;
        static struct builder b;start(&b,2,1,next_serial());field_u(&b,5,m->serial);
        field_s(&b,6,'s',p->unique);field_s(&b,7,'s',BUS_NAME);field_s(&b,8,'g',"a{sv}");
        size_t body=finish_header(&b);u32(&b,0);size_t length=b.pos-4;
        align_b(&b,8);size_t begin=b.pos;
        const char *keys[]={"UnixUserID","ProcessID"};
        unsigned values[]={self?(unsigned)getuid():peers[owner].uid,
                           self?(unsigned)getpid():peers[owner].pid};
        for(unsigned j=0;j<2;j++) {
            align_b(&b,8);str(&b,keys[j],0);
            byte(&b,1);byte(&b,'u');byte(&b,0);u32(&b,values[j]);
        }
        put32(b.data+length,(uint32_t)(b.pos-begin),1);finish(&b,body);deliver(i,&b);return;
    }
    if((!strcmp(m->member,"GetConnectionUnixUser") || !strcmp(m->member,"GetConnectionUnixProcessID")) &&
       !strcmp(m->sig,"s")) {
        int owner=find_peer(name),self=!strcmp(name,BUS_NAME);
        if(owner<0 && !self){response(i,m,NULL,"No owner for name",0,"org.freedesktop.DBus.Error.NameHasNoOwner");return;}
        unsigned value=!strcmp(m->member,"GetConnectionUnixUser")?
                       (self?(unsigned)getuid():peers[owner].uid):
                       (self?(unsigned)getpid():peers[owner].pid);
        response(i,m,"u",NULL,(int)value,NULL);return;
    }
    if(!strcmp(m->member,"StartServiceByName") && !strcmp(m->sig,"su")) {
        pos=align_to(pos,4);
        if(pos+4!=m->length || read32(m->body+pos,m->little) || !valid_name(name,0))goto invalid;
        if(find_peer(name)>=0){response(i,m,"u",NULL,2,NULL);return;}
        int index=service_index(name);
        if(index<0){response(i,m,NULL,"Service is not activatable",0,"org.freedesktop.DBus.Error.ServiceUnknown");return;}
        if(queue_service(i,m,index,1)<0)
            response(i,m,NULL,"Unable to start service",0,"org.freedesktop.DBus.Error.Spawn.ExecFailed");
        return;
    }
    if(!strcmp(m->member,"RequestName") && !strcmp(m->sig,"su")) {
        pos=align_to(pos,4);if(pos+4!=m->length || !valid_name(name,0) || !strcmp(name,BUS_NAME))goto invalid;
        unsigned flags=read32(m->body+pos,m->little);
        if(flags&~7U)goto invalid;
        int slot=name_slot(name,1);if(slot<0)goto limits;
        struct name *n=&names[slot];
        unsigned index=0;while(index<n->count && n->owner[index]!=i)index++;
        if(index==0 && n->count){response(i,m,"u",NULL,4,NULL);return;}
        if(!n->count) {
            n->owner[0]=i;n->flags[0]=flags;n->count=1;
            response(i,m,"u",NULL,1,NULL);changed(name,-1,i);return;
        }
        if((flags&2) && (n->flags[0]&1)) {
            int old=n->owner[0];
            if(index<n->count) {n->owner[index]=old;n->flags[index]=n->flags[0];}
            else if(n->count<PEERS){n->owner[n->count]=old;n->flags[n->count++]=n->flags[0];}
            else goto limits;
            n->owner[0]=i;n->flags[0]=flags;
            response(i,m,"u",NULL,1,NULL);changed(name,old,i);return;
        }
        if(flags&4){response(i,m,"u",NULL,3,NULL);return;}
        if(index==n->count) {
            if(n->count==PEERS)goto limits;
            n->owner[n->count]=i;n->flags[n->count++]=flags;
        } else n->flags[index]=flags;
        response(i,m,"u",NULL,2,NULL);return;
    }
    if(!strcmp(m->member,"ReleaseName") && !strcmp(m->sig,"s")) {
        if(!valid_name(name,0))goto invalid;
        int slot=name_slot(name,0),result=2;
        if(slot>=0) {
            result=3;
            for(unsigned j=0;j<names[slot].count;j++)if(names[slot].owner[j]==i){result=1;break;}
            if(result==1)remove_owner(slot,i);
        }
        response(i,m,"u",NULL,result,NULL);return;
    }
    if((!strcmp(m->member,"AddMatch") || !strcmp(m->member,"RemoveMatch")) && !strcmp(m->sig,"s")) {
        int add=!strcmp(m->member,"AddMatch"),empty=-1;
        for(int j=0;j<RULES;j++) {
            if(!strcmp(p->rules[j],name)) {
                if(!add)p->rules[j][0]=0;
                response(i,m,NULL,NULL,0,NULL);return;
            }
            if(!p->rules[j][0] && empty<0)empty=j;
        }
        if(!add){response(i,m,NULL,NULL,0,"org.freedesktop.DBus.Error.MatchRuleNotFound");return;}
        if(empty<0)goto limits;
        if(!strstr(name,"type='signal'") || strchr(name,'\\'))goto invalid;
        strcpy(p->rules[empty],name);response(i,m,NULL,NULL,0,NULL);return;
    }
unknown:
    response(i,m,NULL,NULL,0,"org.freedesktop.DBus.Error.UnknownMethod");return;
invalid:
    response(i,m,NULL,NULL,0,"org.freedesktop.DBus.Error.InvalidArgs");return;
limits:
    response(i,m,NULL,NULL,0,"org.freedesktop.DBus.Error.LimitsExceeded");
}
static int match_rule(const char *rule,const struct message *m,const char *sender) {
    if(!*rule)return 0;
    const char *p=rule;
    while(*p) {
        const char *key=p;while(*p && *p!='=')p++;
        if(!*p)return 0;
        size_t k=(size_t)(p-key);p++;
        if(*p++!='\'')return 0;
        const char *v=p;while(*p && *p!='\'')p++;
        if(!*p)return 0;
        size_t n=(size_t)(p-v);p++;
        const char *actual=NULL;
        if(k==4 && !memcmp(key,"type",4)) {
            const char *types[]={"","method_call","method_return","error","signal"};
            actual=types[m->type];
        } else if(k==6 && !memcmp(key,"sender",6)) {
            actual=sender;
            if(strlen(actual)!=n || memcmp(actual,v,n)) {
                char name[256];
                if(n>=sizeof name)return 0;
                memcpy(name,v,n);name[n]=0;
                int owner=find_peer(name);
                if(owner<0 || strcmp(peers[owner].unique,sender))return 0;
                actual=NULL;
            }
        } else if(k==9 && !memcmp(key,"interface",9))actual=m->interface;
        else if(k==6 && !memcmp(key,"member",6))actual=m->member;
        else if(k==4 && !memcmp(key,"path",4))actual=m->path;
        else if(k==11 && !memcmp(key,"destination",11))actual=m->dest;
        else if(k==4 && !memcmp(key,"arg0",4)) {
            char arg[256];size_t pos=0;
            if(m->sig[0]!='s' || !body_string(m,arg,&pos))return 0;
            if(strlen(arg)!=n || memcmp(arg,v,n))return 0;
        } else return 0;
        if(actual && (strlen(actual)!=n || memcmp(actual,v,n)))return 0;
        if(*p && *p++!=',')return 0;
    }
    return 1;
}
static void route(int i,const struct message *m) {
    struct peer *p=&peers[i];
    if(m->type==1 && !strcmp(m->dest,BUS_NAME)) {method(i,m);return;}
    if(!p->hello){p->closing=1;return;}
    int dest=m->dest[0]?find_peer(m->dest):-1;
    if(m->dest[0] && dest<0) {
        if(m->type==1) {
            int index=service_index(m->dest);
            if(index>=0 && !(m->flags&2) && queue_service(i,m,index,0)==0)return;
            response(i,m,NULL,"Destination has no owner",0,"org.freedesktop.DBus.Error.ServiceUnknown");
        }
        return;
    }
    static struct builder b;start(&b,m->type,m->little,m->serial);b.data[2]=(unsigned char)m->flags;
    field_s(&b,1,'o',m->path);field_s(&b,2,'s',m->interface);
    field_s(&b,3,'s',m->member);field_s(&b,4,'s',m->error);
    if(m->reply)field_u(&b,5,m->reply);
    field_s(&b,6,'s',m->dest);field_s(&b,7,'s',p->unique);field_s(&b,8,'g',m->sig);
    size_t body=finish_header(&b);bytes(&b,m->body,m->length);finish(&b,body);
    if(dest>=0){deliver(dest,&b);return;}
    if(m->type!=4){p->closing=1;return;}
    for(int j=0;j<PEERS;j++)if(peers[j].fd>=0 && peers[j].hello) {
        for(int k=0;k<RULES;k++)if(match_rule(peers[j].rules[k],m,p->unique)) {
            deliver(j,&b);break;
        }
    }
}
static int auth_line(struct peer *p,const char *s) {
    if(!strcmp(s,"AUTH")){line(p,"REJECTED EXTERNAL\r\n");return 1;}
    if(!strncmp(s,"AUTH EXTERNAL",13) && (s[13]==0 || s[13]==' ')) {
        if(!s[13]){p->auth=1;line(p,"DATA\r\n");return 1;}
        s+=14;
    } else if(p->auth==1 && !strncmp(s,"DATA ",5))s+=5;
    else if(!strcmp(s,"BEGIN") && p->auth==2){p->auth=3;return 1;}
    else if(!strcmp(s,"NEGOTIATE_UNIX_FD")){line(p,"ERROR Unix FD passing unavailable\r\n");return 1;}
    else if(!strcmp(s,"CANCEL")){p->auth=-1;line(p,"REJECTED EXTERNAL\r\n");return 1;}
    else {line(p,"REJECTED EXTERNAL\r\n");p->auth=-1;return 1;}
    char uid[32],hex[64];
    snprintf(uid,sizeof uid,"%u",p->uid);
    const char digits[]="0123456789abcdef";
    size_t n=strlen(uid);
    for(size_t j=0;j<n;j++){hex[2*j]=digits[(unsigned char)uid[j]>>4];hex[2*j+1]=digits[uid[j]&15];}
    hex[2*n]=0;
    if(strcmp(s,hex)){p->auth=-1;line(p,"REJECTED EXTERNAL\r\n");return 1;}
    p->auth=2;line(p,"OK ");line(p,guid);line(p,"\r\n");return 1;
}
static void consume(struct peer *p,size_t n) {
    memmove(p->in,p->in+n,p->used-n);p->used-=n;
}
static void process_input(int i) {
    struct peer *p=&peers[i];
    if(p->auth==0) {
        if(!p->used)return;
        if(p->in[0]){p->closing=1;return;}
        consume(p,1);p->auth=-1; /* NUL consumed; waiting for AUTH */
    }
    while(p->auth!=3) {
        size_t end=0;while(end+1<p->used && !(p->in[end]=='\r' && p->in[end+1]=='\n'))end++;
        if(end+1>=p->used){if(p->used>1024)p->closing=1;return;}
        if(end>=1024 || memchr(p->in,0,end)){p->closing=1;return;}
        char s[1024];memcpy(s,p->in,end);s[end]=0;consume(p,end+2);
        auth_line(p,s);
    }
    while(p->used>=16 && !p->closing) {
        if(p->in[0]!='l' && p->in[0]!='B'){p->closing=1;return;}
        int le=p->in[0]=='l';
        uint32_t body=read32(p->in+4,le),header=read32(p->in+12,le);
        if(header>HEADER_MAX || body>MESSAGE_MAX-16-HEADER_MAX){p->closing=1;return;}
        size_t total=align_to(16+(size_t)header,8)+body;
        if(total>MESSAGE_MAX){p->closing=1;return;}
        if(p->used<total)return;
        struct message m;
        if(!parse(p->in,total,&m)){p->closing=1;return;}
        route(i,&m);consume(p,total);
    }
    if(p->used==MESSAGE_MAX)p->closing=1;
}
static void disconnect(int i) {
    struct peer *p=&peers[i];
    if(p->hello) {
        for(int j=0;j<NAMES;j++)if(names[j].count)remove_owner(j,i);
        signal_name(-1,"NameOwnerChanged",p->unique,p->unique,"");
    }
    close(p->fd);p->fd=-1;p->hello=0;
    free(p->in);free(p->out);p->in=NULL;p->out=NULL;
}
static volatile sig_atomic_t stop;
static void stopping(int sig){(void)sig;stop=1;}
static void child_changed(int sig){(void)sig;}
int main(int argc,char **argv) {
    if(argc!=2 || strlen(argv[1])>=sizeof(((struct sockaddr_un *)0)->sun_path)) {
        fprintf(stderr,"usage: kbus /absolute/socket/path\n");return 2;
    }
    /* The listener and each connected client use one descriptor. Preserve
     * the hard limit and never lower an existing soft limit. */
    struct rlimit limit;
    if(getrlimit(RLIMIT_NOFILE,&limit)==0 && limit.rlim_cur<PEERS+4) {
        limit.rlim_cur=limit.rlim_max<PEERS+4?limit.rlim_max:PEERS+4;
        if(setrlimit(RLIMIT_NOFILE,&limit)<0)perror("kbus setrlimit");
    }
    struct timespec ts={0};(void)clock_gettime(CLOCK_REALTIME,&ts);
    snprintf(guid,sizeof guid,"%08x%08x%08x%08x",(unsigned)ts.tv_sec,
             (unsigned)ts.tv_nsec,(unsigned)getpid(),(unsigned)ts.tv_nsec^(unsigned)ts.tv_sec);
    for(int i=0;i<PEERS;i++)peers[i].fd=-1;
    load_services();
    #ifdef KILONS_BUS_HOST_TEST
    /* Test transport only. Production always uses authenticated Unix sockets. */
    int listener=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
#else
    int listener=socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
#endif
    if(listener<0){perror("kbus socket");return 1;}
    #ifndef KILONS_BUS_HOST_TEST
    struct sockaddr_un addr={0};addr.sun_family=AF_UNIX;strcpy(addr.sun_path,argv[1]);
#endif
    mode_t old=umask(0077);
    #ifdef KILONS_BUS_HOST_TEST
    struct sockaddr_in tcp={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK),
                            .sin_port=htons((unsigned short)strtoul(argv[1],NULL,10))};
    int rc=bind(listener,(struct sockaddr *)&tcp,sizeof tcp);
#else
    int rc=bind(listener,(struct sockaddr *)&addr,sizeof addr);
#endif
    umask(old);
    if(rc<0){perror("kbus bind");close(listener);return 1;}
    if(listen(listener,PEERS)<0){perror("kbus listen");close(listener);
#ifndef KILONS_BUS_HOST_TEST
        unlink(argv[1]);
#endif
        return 1;}
    struct sigaction action={0};
    action.sa_handler=stopping;sigemptyset(&action.sa_mask);
    sigaction(SIGTERM,&action,NULL);sigaction(SIGINT,&action,NULL);signal(SIGPIPE,SIG_IGN);
    action.sa_handler=child_changed;sigaction(SIGCHLD,&action,NULL);
    while(!stop) {
        struct pollfd fds[PEERS+1];fds[0]=(struct pollfd){listener,POLLIN,0};
        for(int i=0;i<PEERS;i++)fds[i+1]=(struct pollfd){peers[i].fd,
            (short)(POLLIN|(peers[i].queued?POLLOUT:0)),0};
        int timeout=-1;
        for(unsigned i=0;i<service_count;i++)if(services[i].starting){timeout=100;break;}
        int ready=poll(fds,PEERS+1,timeout);
        if(ready<0){if(errno==EINTR){process_services();continue;}break;}
        if(fds[0].revents&POLLIN) {
            int fd=accept4(listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
            if(fd>=0) {
                int i=0;while(i<PEERS && peers[i].fd>=0)i++;
                struct ucred cred={0};socklen_t len=sizeof cred;
                #ifdef KILONS_BUS_HOST_TEST
                cred=(struct ucred){getpid(),getuid(),getgid()};
                int credential_error=0;
#else
                int credential_error=getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&cred,&len)<0;
#endif
                if(i==PEERS || credential_error ||
                   len!=sizeof cred || cred.uid!=getuid() || !next_id)close(fd);
                else {
                    memset(&peers[i],0,sizeof peers[i]);peers[i].fd=fd;
                    if(!reserve(&peers[i].in,&peers[i].in_capacity,1024,MESSAGE_MAX)) {
                        close(fd);peers[i].fd=-1;continue;
                    }
                    peers[i].uid=cred.uid;peers[i].pid=(unsigned)cred.pid;peers[i].id=next_id++;
                    snprintf(peers[i].unique,sizeof peers[i].unique,":1.%u",peers[i].id);
                }
            }
        }
        for(int i=0;i<PEERS;i++) {
            struct peer *p=&peers[i];short ev=fds[i+1].revents;
            if(p->fd<0 || p->fd!=fds[i+1].fd)continue;
            if(ev&(POLLERR|POLLNVAL))p->closing=1;
            if(ev&POLLIN) {
                if(p->used==p->in_capacity &&
                   !reserve(&p->in,&p->in_capacity,p->used+1,MESSAGE_MAX))p->closing=1;
                if(!p->closing) {
                    ssize_t n=read(p->fd,p->in+p->used,p->in_capacity-p->used);
                    if(n>0){p->used+=(size_t)n;process_input(i);}
                    else if(n==0 || (errno!=EAGAIN && errno!=EINTR))p->closing=1;
                }
            }
            if((ev&POLLOUT) && p->queued) {
                ssize_t n=write(p->fd,p->out+p->sent,p->queued);
                if(n>0){p->sent+=(size_t)n;p->queued-=(size_t)n;if(!p->queued)p->sent=0;}
                else if(n==0 || (errno!=EAGAIN && errno!=EINTR))p->closing=1;
            }
            if(ev&POLLHUP)p->closing=1;
        }
        /* Queue overflow or routing can close a peer other than the one
         * currently being processed. Clean up after the entire poll pass. */
        for(int i=0;i<PEERS;i++)if(peers[i].fd>=0 && peers[i].closing)disconnect(i);
        process_services();
    }
    for(int i=0;i<PEERS;i++)if(peers[i].fd>=0)disconnect(i);
    for(unsigned i=0;i<service_count;i++)if(services[i].pid>0)kill(services[i].pid,SIGTERM);
    for(int i=0;i<PENDING;i++)free(pending[i].body);
    close(listener);
#ifndef KILONS_BUS_HOST_TEST
    unlink(argv[1]);
#endif
    return 0;
}
