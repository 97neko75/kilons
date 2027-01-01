#ifndef KILONS_HTTPCLIENT_H
#define KILONS_HTTPCLIENT_H
#include "common.h"
#include <sys/socket.h>
#include <netdb.h>

/* HTTP/1.1 with authenticated TLS for HTTPS. */
struct url {char host[256],port[6],path[2048];int tls;};
#include <arpa/inet.h>
#include "httptls.h"
static int parse_url(const char *s,struct url *u)
{
    u->tls=0;
    if(!strncmp(s,"https://",8)){u->tls=1;s+=8;}
    else if(!strncmp(s,"http://",7))s+=7;
    else if(strstr(s,"://")){errno=ENOTSUP;return -1;}
    const char *p=s,*end;
    if(*p=='['){
        end=strchr(++p,']');if(!end || (end[1] && end[1]!=':' && end[1]!='/' && end[1]!='?' && end[1]!='#'))goto invalid;
    }else {while(*p && *p!=':' && *p!='/' && *p!='?' && *p!='#')p++;end=p;p=s;}
    size_t n=(size_t)(end-p);
    if(!n || n>=sizeof u->host)return (errno=EINVAL),-1;
    for(size_t i=0;i<n;i++)if((unsigned char)p[i]<=32 || p[i]=='@')goto invalid;
    memcpy(u->host,p,n);u->host[n]=0;
    p=*s=='['?end+1:end;
    strcpy(u->port,u->tls?"443":"80");
    if(*p==':'){
        const char *start=++p;unsigned port=0;
        while(isdigit((unsigned char)*p)){
            if(port>6553)goto invalid;
            port=port*10+(unsigned)(*p++-'0');
        }
        n=(size_t)(p-start);
        if(!n || n>=sizeof u->port || !port || port>65535)goto invalid;
        memcpy(u->port,start,n);u->port[n]=0;
    }
    const char *frag=strchr(p,'#');n=frag?(size_t)(frag-p):strlen(p);
    if(n+2>sizeof u->path || (*p && *p!='/' && *p!='?' && *p!='#'))goto invalid;
    for(size_t i=0;i<n;i++)if((unsigned char)p[i]<=32 || p[i]==127)goto invalid;
    if(!n || *p!='/'){u->path[0]='/';memcpy(u->path+1,p,n);u->path[n+1]=0;}
    else {memcpy(u->path,p,n);u->path[n]=0;}
    return 0;
invalid: errno=EINVAL;return -1;
}
static int connect_http(const struct url *u)
{
    struct addrinfo hints={0},*list=NULL;
    hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;
    int rc=getaddrinfo(u->host,u->port,&hints,&list);
    if(rc){dprintf(2,"http: %s: %s\n",u->host,gai_strerror(rc));return -1;
        }
    int fd=-1,e=0;
    for(struct addrinfo *p=list;p;p=p->ai_next){
        fd=socket(p->ai_family,p->ai_socktype,p->ai_protocol);
        if(fd>=0 && !connect(fd,p->ai_addr,p->ai_addrlen))break;
        e=errno;if(fd>=0)close(fd);fd=-1;
    }
    freeaddrinfo(list);errno=e;return fd;
}
struct reader {struct transport *stream;unsigned char buf[4096];size_t pos,len;};
static int readbyte(struct reader *r)
{
    if(r->pos==r->len){
        ssize_t n;do{n=transport_read(r->stream,r->buf,sizeof r->buf);}while(n<0 && errno==EINTR);
        if(n<=0)return n<0?-2:-1;
        r->pos=0;r->len=(size_t)n;
    }
    return r->buf[r->pos++];
}
static int readline_http(struct reader *r,char *line,size_t cap)
{
    size_t n=0;int c;
    while((c=readbyte(r))>=0){
        if(c=='\n'){if(n && line[n-1]=='\r')n--;line[n]=0;return 0;
        }
        if(!c || n+1>=cap){errno=EIO;return -1;
        }
        line[n++]=(char)c;
    }
    errno=EIO;return -1;
}
static int equal_header(const char *a,const char *b)
{
    while(*a && *b && tolower((unsigned char)*a)==tolower((unsigned char)*b)){a++;b++;}
    return !*a && !*b;
}
static int transfer_bytes(struct reader *r,int out,unsigned long long count,int unlimited)
{
    unsigned char buf[4096];size_t n=0;
    while(unlimited || count){
        int c=readbyte(r);
        if(c<0){
            if(c==-1 && unlimited)break;
            errno=EIO;return -1;
        }
        buf[n++]=(unsigned char)c;if(!unlimited)count--;
        if(n==sizeof buf){if(send_bytes(out,buf,n)<0)return -1;
        n=0;}
    }
    return n?send_bytes(out,buf,n):0;
}
static int chunked_body(struct reader *r,int out)
{
    char line[1024];
    for(;;){
        if(readline_http(r,line,sizeof line)<0)return -1;
        char *end;errno=0;unsigned long long n=strtoull(line,&end,16);
        if(end==line || errno || (*end && *end!=';')){errno=EIO;return -1;
        }
        if(!n){
            do{if(readline_http(r,line,sizeof line)<0)return -1;
        }while(*line);
            return 0;
        }
        if(transfer_bytes(r,out,n,0)<0)return -1;
        if(readline_http(r,line,sizeof line)<0 || *line){errno=EIO;return -1;
        }
    }
}
static int redirect_url(const struct url *u,const char *location,char out[2400])
{
    if(strstr(location,"://")){
        if(strlen(location)>=2400)return -1;
        strcpy(out,location);return 0;
    }
    if(!strncmp(location,"//",2)){
        int n=snprintf(out,2400,"%s:%s",u->tls?"https":"http",location);
        return n>0 && n<2400?0:-1;
    }
    char path[2048];const char *base=u->path;
    if(*location=='/')base="";
    else{
        const char *slash=strrchr(base,'/');size_t n=slash?(size_t)(slash-base)+1:0;
        if(n>=sizeof path)return -1;
        memcpy(path,base,n);path[n]=0;base=path;
    }
    int n=snprintf(out,2400,"%s://%s%s%s:%s%s%s",u->tls?"https":"http",strchr(u->host,':')?"[":"",u->host,
                   strchr(u->host,':')?"]":"",u->port,base,location);
    return n>0 && n<2400?0:-1;
}
/* Output is opened by the caller. Header limits prevent unbounded allocation. */
static int http_get(const char *url,int out,int headers_only,int show_headers,int fail_http,int redirects,int quiet)
{
    char current[2400];if(strlen(url)>=sizeof current){errno=ENAMETOOLONG;return -1;
        }
    strcpy(current,url);
    for(int attempt=0;attempt<=10;attempt++){
        struct url u;if(parse_url(current,&u)<0)return -1;
        struct transport stream={.fd=connect_http(&u)};
        if(stream.fd<0)return -1;
        if(u.tls && tls_start(&stream,u.host)<0){int e=errno;transport_close(&stream);errno=e;return -1;}
        char request[2600];
        int n=snprintf(request,sizeof request," %s %s HTTP/1.1\r\nHost: %s%s%s:%s\r\nConnection: close\r\nUser-Agent: kilons/0.6.34\r\nAccept: */*\r\n\r\n",
                       headers_only?"HEAD":"GET",u.path,strchr(u.host,':')?"[":"",u.host,strchr(u.host,':')?"]":"",u.port);
        if(n<1 || (size_t)n>=sizeof request || transport_write(&stream,request+1,(size_t)n-1)<0){transport_close(&stream);return -1;
        }
        struct reader r={.stream=&stream};char line[4096],location[2048]="";
        if(readline_http(&r,line,sizeof line)<0){transport_close(&stream);return -1;
        }
        int status=0;
        char *space=strchr(line,' ');
        if(strncmp(line,"HTTP/",5) || !space || (status=atoi(space+1))<100 || status>599){transport_close(&stream);errno=EIO;return -1;
        }
        if(show_headers && dprintf(out,"%s\r\n",line)<0){transport_close(&stream);return -1;
        }
        unsigned long long length=0;int has_length=0,chunked=0;
        for(unsigned h=0;;h++){
            if(h>=128 || readline_http(&r,line,sizeof line)<0){transport_close(&stream);errno=EIO;return -1;
        }
            if(!*line){if(show_headers && send_bytes(out,"\r\n",2)<0){transport_close(&stream);return -1;
        }break;
        }
            if(show_headers && dprintf(out,"%s\r\n",line)<0){transport_close(&stream);return -1;
        }
            char *colon=strchr(line,':');if(!colon){transport_close(&stream);errno=EIO;return -1;
        }
            *colon++=0;while(*colon==' ' || *colon=='\t')colon++;
            if(equal_header(line,"location")){
                if(strlen(colon)>=sizeof location){transport_close(&stream);errno=EIO;return -1;
        }
                strcpy(location,colon);
            }else if(equal_header(line,"transfer-encoding")){
                if(!equal_header(colon,"chunked") && !equal_header(colon,"identity")){transport_close(&stream);errno=ENOTSUP;return -1;
        }
                chunked=equal_header(colon,"chunked");
            }else if(equal_header(line,"content-length")){
                char *end;errno=0;length=strtoull(colon,&end,10);
                if(!*colon || *end || errno || *colon=='-'){transport_close(&stream);errno=EIO;return -1;
        }
                has_length=1;
            }
        }
        if(redirects && status>=300 && status<400 && *location){
            int rc=redirect_url(&u,location,current);transport_close(&stream);
            if(rc<0){errno=EINVAL;return -1;
        }
            if(u.tls && strncmp(current,"https://",8)){errno=EACCES;return -1;}
            continue;
        }
        if(status>=400 && fail_http){
            if(!quiet)dprintf(2,"http: server returned %d\n",status);
            transport_close(&stream);errno=EIO;return -1;
        }
        int rc=0;
        if(!headers_only && status!=204 && status!=304)
            rc=chunked?chunked_body(&r,out):transfer_bytes(&r,out,length,!has_length);
        int e=errno;transport_close(&stream);errno=e;return rc;
    }
    errno=ELOOP;return -1;
}
#endif
