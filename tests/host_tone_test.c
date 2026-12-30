#include "../system/audio/tone.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

struct capture { size_t frames, crossings; int previous, first, last, fail; };
static int capture(void *context,const unsigned char *data,size_t size) {
    struct capture *c=context;
    if(c->fail)return -1;
    assert(size && size<=1024 && size%4==0);
    for(size_t i=0;i<size;i+=4) {
        assert(data[i]==data[i+2] && data[i+1]==data[i+3]);
        unsigned word=data[i]|(unsigned)data[i+1]<<8;
        int value=word&0x8000?(int)word-65536:(int)word;
        if(!c->frames)c->first=value;
        if(c->previous<=0 && value>0)c->crossings++;
        c->previous=c->last=value;
        c->frames++;
    }
    return 0;
}
int main(void) {
    struct capture c={0};
    assert(!tone_play(capture,&c));
    assert(c.frames==24000 && c.crossings>=219 && c.crossings<=221);
    assert(c.first==0 && c.last>-30 && c.last<30);
    c=(struct capture){.fail=1};
    assert(tone_play(capture,&c)<0 && c.frames==0);
    assert(tone_play(NULL,NULL)<0);
    puts("Stereo test tone duration, frequency, envelope and errors PASS");
}
