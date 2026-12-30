#include "tone.h"
#include <stdint.h>

int tone_play(tone_write_fn write,void *context) {
    if(!write)return -1;
    unsigned char block[256*4];
    unsigned phase=0;
    for(unsigned base=0;base<24000;base+=256) {
        unsigned count=24000-base;if(count>256)count=256;
        for(unsigned i=0;i<count;i++) {
            unsigned frame=base+i;
            phase=(phase+440U)%48000U;
            int triangle=phase<24000U?(int)phase:(int)(48000U-phase);
            int sample=(triangle-12000)/2;
            unsigned envelope=frame<480?frame:24000-frame<480?24000-frame:480;
            sample=sample*(int)envelope/480;
            uint16_t value=(uint16_t)(int16_t)sample;
            block[4*i]=block[4*i+2]=(unsigned char)value;
            block[4*i+1]=block[4*i+3]=(unsigned char)(value>>8);
        }
        if(write(context,block,count*4)<0)return -1;
    }
    return 0;
}
