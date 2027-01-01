#include "mix.h"
#include <string.h>
#include <limits.h>
void ka_mix_init(struct ka_mixer *m) {
    memset(m,0,sizeof *m);m->master=100;
}
int ka_stream_open(struct ka_mixer *m,unsigned gain) {
    if(gain>KA_GAIN_MAX)return -1;
    for(unsigned i=0;i<KA_STREAMS;i++)if(!m->streams[i].active) {
        memset(&m->streams[i],0,sizeof m->streams[i]);
        m->streams[i].active=1;m->streams[i].gain=gain;return (int)i;
    }
    return -1;
}
void ka_stream_close(struct ka_mixer *m,unsigned id) {
    if(id<KA_STREAMS)memset(&m->streams[id],0,sizeof m->streams[id]);
}
size_t ka_stream_space(const struct ka_stream *s) {
    return s->active && !s->ended?KA_QUEUE_BYTES-s->used:0;
}
size_t ka_stream_push(struct ka_stream *s,const void *data,size_t n) {
    size_t room=ka_stream_space(s);if(n>room)n=room;
    const unsigned char *p=data;
    for(size_t i=0;i<n;i++)s->data[(s->head+s->used+i)%KA_QUEUE_BYTES]=p[i];
    s->used+=n;return n;
}
void ka_stream_end(struct ka_stream *s) {
    s->ended=1;
    /* A truncated final frame cannot be played. */
    s->used-=s->used%KA_FRAME;
}
static int sample(const struct ka_stream *s,unsigned offset) {
    unsigned a=s->data[(s->head+offset)%KA_QUEUE_BYTES];
    unsigned b=s->data[(s->head+offset+1)%KA_QUEUE_BYTES];
    unsigned v=a|(b<<8);return v&0x8000U?(int)v-65536:(int)v;
}
size_t ka_mix_render(struct ka_mixer *m,unsigned char *out,size_t frames) {
    size_t n=0;
    /* Reclaim even when the last packet was empty or incomplete. */
    for(unsigned i=0;i<KA_STREAMS;i++)
        if(m->streams[i].active && m->streams[i].ended && !m->streams[i].used)
            ka_stream_close(m,i);
    for(;n<frames;n++) {
        int sum[2]={0,0},present=0;
        for(unsigned i=0;i<KA_STREAMS;i++) {
            struct ka_stream *s=&m->streams[i];
            if(!s->active || s->used<KA_FRAME)continue;
            present=1;
            for(unsigned c=0;c<2;c++)sum[c]+=sample(s,c*2)*(int)s->gain/100;
            s->head=(s->head+KA_FRAME)%KA_QUEUE_BYTES;s->used-=KA_FRAME;
        }
        if(!present)break;
        for(unsigned c=0;c<2;c++) {
            int v=sum[c]*(int)m->master/100;
            if(v>32767)v=32767;
            if(v< -32768)v= -32768;
            unsigned u=(unsigned)v;
            out[n*4+c*2]=(unsigned char)u;out[n*4+c*2+1]=(unsigned char)(u>>8);
        }
        for(unsigned i=0;i<KA_STREAMS;i++)
            if(m->streams[i].active && m->streams[i].ended && !m->streams[i].used)
                ka_stream_close(m,i);
    }
    return n;
}
