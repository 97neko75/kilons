#ifndef KILONS_FS_UNICODE_H
#define KILONS_FS_UNICODE_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
/* Strict UTF-16/UTF-8 conversion. Surrogates and overlong UTF-8 are rejected. */
static inline bool fs_utf16_to_utf8(const uint16_t *s,size_t len,char *out,size_t cap) {
    size_t n=0;
    for(size_t i=0;i<len;i++) {
        uint32_t c=s[i];
        if(!c || c=='/' || c==0xffff)return false;
        if(c>=0xd800 && c<=0xdbff) {
            if(++i>=len || s[i]<0xdc00 || s[i]>0xdfff)return false;
            c=0x10000+((c-0xd800)<<10)+(s[i]-0xdc00);
        } else if(c>=0xdc00 && c<=0xdfff)return false;
        unsigned bytes=c<0x80?1:c<0x800?2:c<0x10000?3:4;
        if(n+bytes>=cap)return false;
        if(bytes==1)out[n++]=(char)c;
        else {
            if(bytes==2)out[n++]=(char)(0xc0|(c>>6));
            else if(bytes==3){out[n++]=(char)(0xe0|(c>>12));out[n++]=(char)(0x80|((c>>6)&63));}
            else {out[n++]=(char)(0xf0|(c>>18));out[n++]=(char)(0x80|((c>>12)&63));out[n++]=(char)(0x80|((c>>6)&63));}
            out[n++]=(char)(0x80|(c&63));
        }
    }
    if(!cap)return false;
    out[n]=0;return true;
}
static inline bool fs_utf8_to_utf16(const char *s,uint16_t *out,size_t cap,size_t *length) {
    size_t n=0;
    while(*s) {
        uint32_t c=(unsigned char)*s++;unsigned more=0;uint32_t min=0;
        if(c<0x80){}
        else if(c>=0xc2 && c<=0xdf){c&=31;more=1;min=0x80;}
        else if(c>=0xe0 && c<=0xef){c&=15;more=2;min=0x800;}
        else if(c>=0xf0 && c<=0xf4){c&=7;more=3;min=0x10000;}
        else return false;
        for(unsigned j=0;j<more;j++) {
            unsigned b=(unsigned char)*s++;
            if((b&0xc0)!=0x80)return false;
            c=(c<<6)|(b&63);
        }
        if(c<min || c>0x10ffff || (c>=0xd800 && c<=0xdfff) || c=='/')return false;
        if(c<0x10000){if(n>=cap)return false;out[n++]=(uint16_t)c;}
        else {
            if(cap-n<2)return false;
            c-=0x10000;out[n++]=(uint16_t)(0xd800+(c>>10));out[n++]=(uint16_t)(0xdc00+(c&1023));
        }
    }
    *length=n;return true;
}
#endif
