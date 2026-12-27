#ifndef KILONS_GUI_APP_H
#define KILONS_GUI_APP_H
#include "client.h"
#include "keymap.h"
#include <stdlib.h>
/* Allocate a new backing surface before releasing the old one. */
static inline int kg_app_size(struct kg_surface *s,int width,int height) {
    if(!s || width<1 || height<1 || width>KG_MAX_W || height>KG_MAX_H)return -1;
    if(s->pixels && s->width==width && s->height==height)return 0;
    uint32_t *pixels=calloc((size_t)width*height,sizeof *pixels);
    if(!pixels)return -1;
    free(s->pixels);
    *s=(struct kg_surface){pixels,width,height,width};return 0;
}
#endif
