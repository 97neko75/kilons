#include <kilons/framebuffer.h>
#include <kilons/virtio_gpu.h>
#include <kilons/kerrno.h>
#include <kilons/irq_guard.h>
static struct framebuffer_view view;
static bool claimed,restore_text,gpu_claimed;
static struct framebuffer_view boot_view;
void framebuffer_configure(const struct framebuffer_view *v) {
    view=(struct framebuffer_view){0};boot_view=view;claimed=false;restore_text=false;gpu_claimed=false;
    if(!v || !v->address || !v->width || !v->height ||
       (v->bpp!=24 && v->bpp!=32) || v->model!=1 ||
       v->red_size!=8 || v->green_size!=8 || v->blue_size!=8 ||
       v->red_shift>v->bpp-8 || v->green_shift>v->bpp-8 || v->blue_shift>v->bpp-8 ||
       v->width>UINT32_MAX || v->height>UINT32_MAX ||
       v->pitch>UINT32_MAX || v->pitch < v->width*(v->bpp/8) ||
       v->height>UINT32_MAX/v->pitch ||
       (uintptr_t)v->address>UINTPTR_MAX-v->pitch*v->height)return;
    uint32_t r=255u<<v->red_shift,g=255u<<v->green_shift,b=255u<<v->blue_shift;
    if((r&g)||(r&b)||(g&b))return;
    view=*v;boot_view=view;
}
bool framebuffer_available(void) {return view.address!=NULL;}
bool framebuffer_owned(void) {return claimed;}
bool framebuffer_claim(void) {
    uint64_t f=kilons_irq_save();
    bool ok=framebuffer_available() && !claimed;
    if(ok)claimed=true;
    kilons_irq_restore(f);
#ifndef KILONS_HOST_TEST
    if(ok) {
        struct framebuffer_view accelerated;
        if(virtio_gpu_acquire(&accelerated)){view=accelerated;gpu_claimed=true;}
    }
#endif
    return ok;
}
void framebuffer_release(void) {
    if(claimed)restore_text=true;
#ifndef KILONS_HOST_TEST
    if(gpu_claimed){virtio_gpu_release();view=boot_view;gpu_claimed=false;}
#endif
    claimed=false;
}
bool framebuffer_take_text_restore(void) {
    if(claimed || !restore_text)return false;
    restore_text=false;return true;
}
size_t framebuffer_size(void) {return (size_t)(view.pitch*view.height);}
bool framebuffer_info(unsigned long request,void *out) {
    if(!out || !framebuffer_available())return false;
    if(request==FBIOGET_VSCREENINFO) {
        struct fb_var_screeninfo *v=out; *v=(struct fb_var_screeninfo){0};
        v->xres=v->xres_virtual=(uint32_t)view.width;
        v->yres=v->yres_virtual=(uint32_t)view.height;
        v->bits_per_pixel=view.bpp;
        v->red=(struct fb_bitfield){view.red_shift,8,0};
        v->green=(struct fb_bitfield){view.green_shift,8,0};
        v->blue=(struct fb_bitfield){view.blue_shift,8,0};
        return true;
    }
    if(request==FBIOGET_FSCREENINFO) {
        struct fb_fix_screeninfo *v=out; *v=(struct fb_fix_screeninfo){0};
        const char *name=gpu_claimed?"virtio-gpu":"kilons-fb";
        for(unsigned i=0;i<sizeof(v->id)-1 && name[i];i++)v->id[i]=name[i];
        v->smem_len=(uint32_t)framebuffer_size();v->line_length=(uint32_t)view.pitch;
        v->type=FB_TYPE_PACKED_PIXELS;v->visual=FB_VISUAL_TRUECOLOR;
        return true;
    }
    return false;
}
int framebuffer_write(size_t offset,const void *src,size_t n) {
    if(!claimed || !src)return -K_EACCES;
#ifndef KILONS_HOST_TEST
    if(gpu_claimed && !virtio_gpu_healthy())return -K_EIO;
#endif
    size_t size=framebuffer_size();
    if(offset>=size)return n?-K_ENOSPC:0;
    if(n>size-offset)n=size-offset;
    volatile uint8_t *d=view.address+offset;const uint8_t *s=src;
    size_t i=0;
    if(!(((uintptr_t)d|(uintptr_t)s)&3u)) {
        volatile uint32_t *dw=(volatile uint32_t *)d;const uint32_t *sw=(const uint32_t *)s;
        for(;i+4<=n;i+=4)*dw++=*sw++;
    }
    for(;i<n;i++)d[i]=s[i];
#ifndef KILONS_HOST_TEST
    if(gpu_claimed)virtio_gpu_damage(offset,n);
#endif
    return (int)n;
}
int framebuffer_read(size_t offset,void *dst,size_t n) {
    if(!framebuffer_available() || !dst)return -K_EACCES;
    size_t size=framebuffer_size();if(offset>=size)return 0;
    if(n>size-offset)n=size-offset;
    uint8_t *d=dst;for(size_t i=0;i<n;i++)d[i]=view.address[offset+i];
    return (int)n;
}
