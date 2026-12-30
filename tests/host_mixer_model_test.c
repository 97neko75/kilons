#include "../system/gui/mixer_model.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
int main(void) {
    assert(kg_mixer_pack(-1,101)==(100<<8));
    int v=kg_mixer_pack(35,80);
    assert(kg_mixer_channel(v,0)==35 && kg_mixer_channel(v,1)==80);
    v=kg_mixer_adjust(v,0,10);
    assert(kg_mixer_channel(v,0)==45 && kg_mixer_channel(v,1)==80);
    v=kg_mixer_adjust(v,1,INT_MIN);
    assert(kg_mixer_channel(v,0)==45 && kg_mixer_channel(v,1)==0);
    v=kg_mixer_adjust(v,0,INT_MAX);
    assert(kg_mixer_channel(v,0)==100 && kg_mixer_channel(v,1)==0);
    assert(kg_mixer_set(v,1,50)==kg_mixer_pack(100,50));
    puts("Desktop mixer stereo packing, bounds and channel adjustment PASS");
}
