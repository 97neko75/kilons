/* Read the KDE color scheme keys used by the desktop panel. */
#include "color_scheme.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

static int color(const char *s,uint32_t *out) {
    unsigned rgb[3];
    for(unsigned i=0;i<3;i++) {
        if(!isdigit((unsigned char)*s))return -1;
        unsigned v=0;
        do {v=v*10+(unsigned)(*s++-'0');if(v>255)return -1;}
        while(isdigit((unsigned char)*s));
        rgb[i]=v;
        if(i<2 && *s++!=',')return -1;
    }
    if(*s && *s!='\r' && *s!='\n')return -1;
    *out=0xff000000U|(rgb[0]<<16)|(rgb[1]<<8)|rgb[2];return 0;
}
int kd_colors_load(const char *path,struct kd_colors *out) {
    if(!path || !out)return -1;
    FILE *f=fopen(path,"r");if(!f)return -1;
    struct kd_colors next={0};unsigned found=0;int group=0,bad=0;
    char line[1024];
    while(fgets(line,sizeof line,f)) {
        if(!strchr(line,'\n') && strlen(line)==sizeof line-1){bad=1;break;}
        if(line[0]=='[') {
            group=!strncmp(line,"[Colors:Window]",15)?1:
                  !strncmp(line,"[Colors:Button]",15)?2:
                  !strncmp(line,"[Colors:Selection]",18)?3:0;
            continue;
        }
        char *eq=strchr(line,'=');if(!eq)continue;
        *eq++=0;uint32_t *slot=NULL;unsigned bit=0;
        if(group==1 && !strcmp(line,"BackgroundNormal")){slot=&next.panel;bit=1;}
        if(group==1 && !strcmp(line,"ForegroundNormal")){slot=&next.foreground;bit=2;}
        if(group==2 && !strcmp(line,"BackgroundNormal")){slot=&next.button;bit=4;}
        if(group==3 && !strcmp(line,"BackgroundNormal")){slot=&next.accent;bit=8;}
        if(slot) {if(color(eq,slot)<0){bad=1;break;}found|=bit;}
    }
    if(ferror(f))bad=1;
    fclose(f);
    if(bad || found!=15)return -1;
    *out=next;return 0;
}
