#include <arpa/inet.h>
#include <errno.h>
#include <string.h>

uint16_t htons(uint16_t x){return (uint16_t)((x<<8)|(x>>8));}
uint16_t ntohs(uint16_t x){return htons(x);}
uint32_t htonl(uint32_t x){return __builtin_bswap32(x);}
uint32_t ntohl(uint32_t x){return htonl(x);}

int inet_pton(int family,const char *restrict text,void *restrict dst)
{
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
