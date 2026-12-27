#ifndef KILONS_FRAMEBUFFER_H
#define KILONS_FRAMEBUFFER_H
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <sys/fb.h>
struct framebuffer_view {
    volatile uint8_t *address;
    uint64_t width,height,pitch;
    uint16_t bpp;
    uint8_t model,red_size,red_shift,green_size,green_shift,blue_size,blue_shift;
};
void framebuffer_configure(const struct framebuffer_view *);
bool framebuffer_available(void);
bool framebuffer_owned(void);
bool framebuffer_claim(void);
void framebuffer_release(void);
bool framebuffer_take_text_restore(void);
bool framebuffer_info(unsigned long,void *);
int framebuffer_write(size_t,const void *,size_t);
int framebuffer_read(size_t,void *,size_t);
size_t framebuffer_size(void);
#endif
