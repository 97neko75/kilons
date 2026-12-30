#ifndef KILONS_GRAPHICS_H
#define KILONS_GRAPHICS_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Pixels are 0xAARRGGBB, independent of the framebuffer's byte order. */
struct kg_surface { uint32_t *pixels; int width,height,stride; };
struct kg_rect { int x,y,w,h; };
struct kg_rect kg_clip(struct kg_rect,struct kg_rect);
struct kg_rect kg_union(struct kg_rect,struct kg_rect);
void kg_fill(struct kg_surface,struct kg_rect,uint32_t);
void kg_blit(struct kg_surface,int,int,struct kg_surface,struct kg_rect,int);
typedef int (*kg_text_renderer)(struct kg_surface,int,int,const char *,uint32_t,struct kg_rect);
void kg_set_text_renderer(kg_text_renderer);
void kg_text(struct kg_surface,int,int,const char *,uint32_t,struct kg_rect);
#ifdef __cplusplus
}
#endif
#endif
