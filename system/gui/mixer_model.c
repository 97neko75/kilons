#include "mixer_model.h"
static int clamp(int v){return v<0?0:v>100?100:v;}
int kg_mixer_pack(int left,int right){return clamp(left)|(clamp(right)<<8);}
int kg_mixer_channel(int packed,int channel){
    return clamp(channel?(packed>>8)&255:packed&255);
}
int kg_mixer_set(int packed,int channel,int value) {
    int l=kg_mixer_channel(packed,0),r=kg_mixer_channel(packed,1);
    return kg_mixer_pack(channel?l:value,channel?value:r);
}
int kg_mixer_adjust(int packed,int channel,int delta) {
    return kg_mixer_set(packed,channel,kg_mixer_channel(packed,channel)+
                        (delta>100?100:delta< -100?-100:delta));
}
