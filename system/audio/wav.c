#include "wav.h"
#include <stdint.h>
#include <string.h>

static void put16(unsigned char *p,uint16_t n) {p[0]=(unsigned char)n;p[1]=(unsigned char)(n>>8);}
static void put32(unsigned char *p,uint32_t n) {put16(p,(uint16_t)n);put16(p+2,(uint16_t)(n>>16));}
int wav_pcm16_header(unsigned char h[44],uint32_t n) {
    if(!h || (n&3U) || n>UINT32_MAX-36U)return -1;
    memcpy(h,"RIFF",4);put32(h+4,n+36);memcpy(h+8,"WAVEfmt ",8);
    put32(h+16,16);put16(h+20,1);put16(h+22,2);put32(h+24,48000);
    put32(h+28,192000);put16(h+32,4);put16(h+34,16);
    memcpy(h+36,"data",4);put32(h+40,n);return 0;
}

struct reader {wav_read_fn read;void *ctx;unsigned pos,n;unsigned char data[4096];};
struct output {wav_output_fn write;void *ctx;unsigned n;unsigned char data[4096];};
static int take(struct reader *r,void *dst,size_t n) {
    unsigned char *p=dst;
    while(n) {
        if(r->pos==r->n) {
            long got=r->read(r->ctx,r->data,sizeof r->data);
            if(got<=0 || (unsigned long)got>sizeof r->data)return -1;
            r->pos=0;r->n=(unsigned)got;
        }
        size_t part=r->n-r->pos;if(part>n)part=n;
        if(p){memcpy(p,r->data+r->pos,part);p+=part;}
        r->pos+=(unsigned)part;n-=part;
    }
    return 0;
}
static uint32_t u32(const unsigned char *p) {
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static unsigned u16(const unsigned char *p){return (unsigned)p[0]|(unsigned)p[1]<<8;}
static int emit(struct output *o,int l,int r) {
    if(o->n+4>sizeof o->data) {
        if(o->write(o->ctx,o->data,o->n)<0)return -1;
        o->n=0;
    }
    o->data[o->n++]=(unsigned char)l;o->data[o->n++]=(unsigned char)((unsigned)l>>8);
    o->data[o->n++]=(unsigned char)r;o->data[o->n++]=(unsigned char)((unsigned)r>>8);
    return 0;
}
static int sample(const unsigned char *p,unsigned bits) {
    if(bits==8)return ((int)p[0]-128)*256;
    /* PCM containers wider than 16 bits are signed little endian. Taking
     * their most significant 16 bits also handles left-aligned valid bits
     * in WAVE_FORMAT_EXTENSIBLE containers. */
    unsigned x=u16(p+bits/8-2);return x&0x8000U?(int)x-65536:(int)x;
}
int wav_play(wav_read_fn read,void *input,wav_output_fn write,void *output) {
    if(!read || !write)return -1;
    struct reader r={.read=read,.ctx=input};
    struct output o={.write=write,.ctx=output};
    unsigned char h[40];
    if(take(&r,h,12)<0 || memcmp(h,"RIFF",4) || memcmp(h+8,"WAVE",4))return -1;
    uint64_t remaining=u32(h+4);
    if(remaining<4)return -1;
    remaining-=4;
    unsigned channels=0,bits=0,rate=0,frame=0;
    while(remaining>=8) {
        if(take(&r,h,8)<0)return -1;
        uint32_t n=u32(h+4);uint64_t padded=(uint64_t)n+(n&1U);
        remaining-=8;if(padded>remaining)return -1;
        if(!memcmp(h,"fmt ",4)) {
            if(channels || n<16 || take(&r,h,16)<0)return -1;
            unsigned format=u16(h);channels=u16(h+2);rate=u32(h+4);
            unsigned byte_rate=u32(h+8),block=u16(h+12);bits=u16(h+14);
            uint32_t consumed=16;
            if(format==0xfffeU) {
                /* cbSize, valid bits, channel mask and the PCM subformat GUID. */
                static const unsigned char pcm_guid[16]={
                    1,0,0,0,0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71
                };
                if(n<40 || take(&r,h,24)<0 || u16(h)<22 ||
                   (uint32_t)u16(h)>n-18 || !u16(h+2) || u16(h+2)>bits ||
                   memcmp(h+8,pcm_guid,sizeof pcm_guid))return -1;
                uint32_t mask=u32(h+4);
                if(mask && !((channels==1 && (mask==1 || mask==2 || mask==4)) ||
                             (channels==2 && mask==3)))return -1;
                format=1;consumed=40;
            }
            if(format!=1 || (channels!=1 && channels!=2) ||
               (bits!=8 && bits!=16 && bits!=24 && bits!=32) ||
               rate<8000 || rate>192000 || block!=channels*(bits/8) || byte_rate!=rate*block)return -1;
            frame=block;
            if(take(&r,NULL,(size_t)(padded-consumed))<0)return -1;
        } else if(!memcmp(h,"data",4)) {
            if(!frame || n%frame)return -1;
            uint64_t frames=n/frame,next=0;int prev_l=0,prev_r=0;
            for(uint64_t i=0;i<frames;i++) {
                if(take(&r,h,frame)<0)return -1;
                int l=sample(h,bits),right=channels==2?sample(h+bits/8,bits):l;
                uint64_t end=i*48000;
                if(i==0){if(emit(&o,l,right)<0)return -1;next=rate;}
                else {
                    uint64_t start=end-48000;
                    while(next<=end) {
                        int64_t fraction=(int64_t)(next-start);
                        int il=prev_l+(int)(((int64_t)l-prev_l)*fraction/48000);
                        int ir=prev_r+(int)(((int64_t)right-prev_r)*fraction/48000);
                        if(emit(&o,il,ir)<0)return -1;
                        next+=rate;
                    }
                }
                prev_l=l;prev_r=right;
            }
            if(frames) {
                uint64_t end=frames*48000;
                while(next<end) {
                    if(emit(&o,prev_l,prev_r)<0)return -1;
                    next+=rate;
                }
            }
            /* RIFF chunk sizes exclude the alignment byte. A missing pad
             * still indicates a truncated container, even after valid PCM. */
            if((n&1U) && take(&r,NULL,1)<0)return -1;
            if(o.n && o.write(o.ctx,o.data,o.n)<0)return -1;
            return 0;
        } else if(take(&r,NULL,(size_t)padded)<0)return -1;
        remaining-=padded;
    }
    return -1;
}
