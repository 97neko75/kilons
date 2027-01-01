#include "../system/audio/mix.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static void frame(unsigned char *p,int l,int r) {
    p[0]=(unsigned char)l;p[1]=(unsigned char)((unsigned)l>>8);
    p[2]=(unsigned char)r;p[3]=(unsigned char)((unsigned)r>>8);
}
static int16_t sample(const unsigned char *p) {
    return (int16_t)((unsigned)p[0]|(unsigned)p[1]<<8);
}
int main(void) {
    static struct ka_mixer m;unsigned char a[8],b[8],out[16];
    ka_mix_init(&m);
    int x=ka_stream_open(&m,100),y=ka_stream_open(&m,100);
    assert(x==0 && y==1 && ka_stream_open(&m,201)<0);
    frame(a,30000,-30000);frame(a+4,1000,-1000);
    frame(b,10000,-10000);frame(b+4,1000,1000);
    assert(ka_stream_push(&m.streams[x],a,8)==8 && ka_stream_push(&m.streams[y],b,8)==8);
    ka_stream_end(&m.streams[x]);ka_stream_end(&m.streams[y]);
    assert(ka_mix_render(&m,out,4)==2);
    assert(sample(out)==32767 && sample(out+2)==-32768 && sample(out+4)==2000 && sample(out+6)==0);
    assert(!m.streams[x].active && !m.streams[y].active);
    x=ka_stream_open(&m,50);assert(x==0);
    assert(ka_stream_push(&m.streams[x],a,3)==3);ka_stream_end(&m.streams[x]);
    assert(!ka_mix_render(&m,out,1) && !m.streams[x].active);
    x=ka_stream_open(&m,100);assert(x==0);m.master=50;
    static unsigned char data[KA_QUEUE_BYTES];
    memset(data,0,sizeof data);frame(data+sizeof data-4,8000,-8000);
    assert(ka_stream_push(&m.streams[x],data,sizeof data)==sizeof data);
    assert(!ka_stream_space(&m.streams[x]));
    static unsigned char large[KA_QUEUE_BYTES];
    assert(ka_mix_render(&m,large,KA_QUEUE_BYTES/4-1)==KA_QUEUE_BYTES/4-1);
    assert(ka_stream_push(&m.streams[x],a,4)==4);
    assert(ka_mix_render(&m,out,2)==2);
    assert(sample(out)==4000 && sample(out+2)==-4000 && sample(out+4)==15000);
    ka_stream_close(&m,(unsigned)x);
    for(unsigned i=0;i<KA_STREAMS;i++)assert(ka_stream_open(&m,0)==(int)i);
    assert(ka_stream_open(&m,0)<0);
    puts("Audio mixing, clipping, gain, queue wrap and stream lifetime PASS");
}
