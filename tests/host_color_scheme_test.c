#include "../system/kde/color_scheme.h"
#include "../system/kde/breeze_icons.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    struct kd_colors c={1,2,3,4};
    assert(kd_colors_load("/nonexistent/kilons-colors",&c)<0 && c.panel==1);
    assert(!kd_colors_load("share/color-schemes/BreezeDark.colors",&c));
    assert(c.panel==0xff202326 && c.accent==0xff3daee9 && c.foreground==0xfffcfcfc);
    assert(!kd_colors_load("share/color-schemes/BreezeLight.colors",&c));
    assert(c.panel!=0xff202326);
    const char *names[]={"utilities-terminal","system-file-manager","audio-volume-high","computer"};
    for(unsigned i=0;i<4;i++) {
        struct kg_surface icon=kd_breeze_icon(names[i]);assert(icon.pixels && icon.width==24);
        unsigned visible=0;
        for(int p=0;p<576;p++)if(icon.pixels[p]>>24)visible++;
        assert(visible>10);
    }
    assert(!kd_breeze_icon("missing").pixels);
    puts("KDE Breeze color schemes and icons PASS");return 0;
}
