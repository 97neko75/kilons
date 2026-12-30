#include <arpa/inet.h>
#include <errno.h>
#include <string.h>

uint16_t htons(uint16_t x){return (uint16_t)((x<<8)|(x>>8));}
uint16_t ntohs(uint16_t x){return htons(x);}
uint32_t htonl(uint32_t x){return __builtin_bswap32(x);}
uint32_t ntohl(uint32_t x){return htonl(x);}

static int parse6(const char *,unsigned char [16]);
static const char *format6(const unsigned char *,char *,socklen_t);

int inet_pton(int family,const char *restrict text,void *restrict dst)
{
    if(family==AF_INET6)return parse6(text,dst);
    if(family!=AF_INET){errno=EAFNOSUPPORT;return -1;}
    unsigned char bytes[4];
    for(unsigned i=0;i<4;i++) {
        if(*text<'0'||*text>'9')return 0;
        unsigned value=0,digits=0;
        if(*text=='0' && text[1]>='0' && text[1]<='9')return 0;
        while(*text>='0' && *text<='9') {
            value=value*10+(unsigned)(*text++-'0');
            if(++digits>3 || value>255)return 0;
        }
        bytes[i]=(unsigned char)value;
        if(i<3){if(*text++!='.')return 0;}else if(*text)return 0;
    }
    memcpy(dst,bytes,4);return 1;
}
const char *inet_ntop(int family,const void *restrict src,char *restrict dst,socklen_t size)
{
    if(family==AF_INET6)return format6(src,dst,size);
    if(family!=AF_INET){errno=EAFNOSUPPORT;return NULL;}
    const unsigned char *bytes=src;
    char tmp[INET_ADDRSTRLEN];unsigned n=0;
    for(unsigned i=0;i<4;i++) {
        unsigned x=bytes[i];
        if(x>=100)tmp[n++]=(char)('0'+x/100);
        if(x>=10)tmp[n++]=(char)('0'+x/10%10);
        tmp[n++]=(char)('0'+x%10);
        if(i<3)tmp[n++]='.';
    }
    if(size<=n){errno=ENOSPC;return NULL;}
    tmp[n]=0;memcpy(dst,tmp,n+1);return dst;
}
in_addr_t inet_addr(const char *text)
{
    in_addr_t value;
    return inet_pton(AF_INET,text,&value)==1?value:INADDR_BROADCAST;
}

const struct in6_addr in6addr_any={{0}};
const struct in6_addr in6addr_loopback={{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1}};

static int hexval(char c) {
    if(c>='0' && c<='9')return c-'0';
    if(c>='a' && c<='f')return c-'a'+10;
    if(c>='A' && c<='F')return c-'A'+10;
    return -1;
}
static int parse6(const char *text,unsigned char out[16]) {
    unsigned char tmp[16]={0};unsigned used=0;int gap=-1;
    const char *p=text;
    if(*p==':') {if(p[1]!=':')return 0;gap=0;p+=2;}
    while(*p) {
        if(used>=16)return 0;
        const char *start=p;unsigned value=0,digits=0;int h;
        while((h=hexval(*p))>=0) {
            if(++digits>4)return 0;
            value=(value<<4)|(unsigned)h;p++;
        }
        if(*p=='.') {
            if(used>12 || inet_pton(AF_INET,start,tmp+used)!=1)return 0;
            used+=4;while(*p)p++;break;
        }
        if(!digits || used>14)return 0;
        tmp[used++]=(unsigned char)(value>>8);tmp[used++]=(unsigned char)value;
        if(!*p)break;
        if(*p++!=':')return 0;
        if(*p==':') {
            if(gap>=0)return 0;
            gap=(int)used;p++;
        } else if(!*p)return 0;
    }
    if(gap>=0) {
        if(used>=16)return 0;
        unsigned tail=used-(unsigned)gap;
        for(unsigned i=0;i<tail;i++)tmp[15-i]=tmp[used-1-i];
        for(unsigned i=(unsigned)gap;i<16-tail;i++)tmp[i]=0;
    } else if(used!=16)return 0;
    memcpy(out,tmp,16);return 1;
}
static const char *format6(const unsigned char *a,char *dst,socklen_t size) {
    unsigned words[8],best=8,run=0;
    for(unsigned i=0;i<8;i++)words[i]=((unsigned)a[2*i]<<8)|a[2*i+1];
    for(unsigned i=0;i<8;) {
        if(words[i]){i++;continue;}
        unsigned start=i;while(i<8 && !words[i])i++;
        if(i-start>run && i-start>=2){best=start;run=i-start;}
    }
    char tmp[INET6_ADDRSTRLEN];unsigned n=0;
    static const char digits[]="0123456789abcdef";
    for(unsigned i=0;i<8;) {
        if(i==best) {tmp[n++]=':';tmp[n++]=':';i+=run;continue;}
        if(n && tmp[n-1]!=':')tmp[n++]=':';
        unsigned shift=12;while(shift && !(words[i]&(15U<<shift)))shift-=4;
        for(;;){tmp[n++]=digits[(words[i]>>shift)&15];if(!shift)break;shift-=4;}
        i++;
    }
    if(size<=n){errno=ENOSPC;return NULL;}
    tmp[n]=0;memcpy(dst,tmp,n+1);return dst;
}
