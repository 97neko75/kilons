#ifndef KILONS_PARTITION_UUID_H
#define KILONS_PARTITION_UUID_H

#include <stdint.h>

/* GPT stores the first three UUID fields in little-endian byte order.
 * These helpers convert between that representation and RFC-style text. */
static inline unsigned ku_hex(char c) {
    if(c>='0' && c<='9')return (unsigned)(c-'0');
    if(c>='a' && c<='f')return (unsigned)(c-'a'+10);
    if(c>='A' && c<='F')return (unsigned)(c-'A'+10);
    return 16;
}
static inline unsigned ku_gpt_index(unsigned i) {
    static const uint8_t order[16]={3,2,1,0,5,4,7,6,8,9,10,11,12,13,14,15};
    return order[i];
}
/* Accept canonical text with or without hyphens. Output is unchanged on error. */
static inline int ku_parse(const char *s,unsigned length,uint8_t out[16]) {
    uint8_t bytes[16];unsigned pos=0;
    if(!s || !out || (length!=32 && length!=36))return 0;
    for(unsigned i=0;i<16;i++) {
        if(length==36 && (i==4 || i==6 || i==8 || i==10)) {
            if(s[pos++]!='-')return 0;
        }
        unsigned hi=ku_hex(s[pos++]),lo=ku_hex(s[pos++]);
        if(hi>15 || lo>15)return 0;
        bytes[ku_gpt_index(i)]=(uint8_t)((hi<<4)|lo);
    }
    for(unsigned i=0;i<16;i++)out[i]=bytes[i];
    return 1;
}
static inline int ku_parse_raw(const char *s,unsigned length,uint8_t out[16]) {
    uint8_t bytes[16];
    if(!s || !out || length!=32)return 0;
    for(unsigned i=0;i<16;i++) {
        unsigned hi=ku_hex(s[2*i]),lo=ku_hex(s[2*i+1]);
        if(hi>15 || lo>15)return 0;
        bytes[i]=(uint8_t)((hi<<4)|lo);
    }
    for(unsigned i=0;i<16;i++)out[i]=bytes[i];
    return 1;
}
static inline unsigned ku_format(const uint8_t b[16],char out[37],int canonical) {
    static const char hex[]="0123456789abcdef";
    unsigned pos=0;
    for(unsigned i=0;i<16;i++) {
        if(canonical && (i==4 || i==6 || i==8 || i==10))out[pos++]='-';
        unsigned v=b[canonical?ku_gpt_index(i):i];
        out[pos++]=hex[v>>4];out[pos++]=hex[v&15];
    }
    out[pos]=0;return pos;
}
static inline int ku_nonzero(const uint8_t b[16]) {
    unsigned v=0;for(unsigned i=0;i<16;i++)v|=b[i];return v!=0;
}
#endif
