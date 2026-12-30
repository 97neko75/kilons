#include "../system/gui/font.h"
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
int main(void) {
    uint32_t pixels[64*32+2];
    for(unsigned i=0;i<64*32+2;i++)pixels[i]=0xff101010;
    struct kg_surface s={pixels+1,64,32,64};
    assert(kg_font_init("/no/such/font",16)<0);
    assert(!kg_font_init("vendor/fonts/DejaVuSans.ttf",16));
    assert(kg_font_width("Hello")>0 && kg_font_width("Hello\nHello")==kg_font_width("Hello"));
    assert(kg_font_width("é")>0 && kg_font_width("\xf0\x80")>0);
    kg_text(s,-4,0,"Hello é",0xffffffff,(struct kg_rect){4,4,24,16});
    unsigned changed=0;
    for(unsigned y=0;y<32;y++)for(unsigned x=0;x<64;x++) {
        if(pixels[1+y*64+x]!=0xff101010) {
            assert(x>=4 && x<28 && y>=4 && y<20);changed++;
        }
    }
    assert(changed && pixels[0]==0xff101010 && pixels[64*32+1]==0xff101010);
    kg_font_shutdown();assert(kg_font_width("x")==-1);
    puts("FreeType glyphs, UTF-8, clipping and shutdown PASS");
}
