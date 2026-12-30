/* Linux-only device adapter for Qt QPA tests. Uses real virglrenderer.
 * The target plugin uses the kernel /dev/gpu0 interface instead. */
#include <sys/virtio_gpu.h>
#include <virglrenderer.h>
#include <sys/uio.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

struct virgl_box { uint32_t x,y,z,w,h,d; };
struct backing {
    uint32_t width,height,format;
    size_t size;
    unsigned char *data;
    struct iovec iov;
};
static struct backing resources[10];
static int gpu_fd=-1, cookie;
static void fence(void *c,uint32_t n) {(void)c;(void)n;}
static struct virgl_renderer_callbacks callbacks={.version=1,.write_fence=fence};
int __real_open(const char *,int,...);
int __real_close(int);
int __real_ioctl(int,unsigned long,...);
int __wrap_open(const char *path,int flags,...) {
    if(strcmp(path,"/dev/gpu0")) {
        if(flags&O_CREAT) {
            va_list ap;va_start(ap,flags);int mode=va_arg(ap,int);va_end(ap);
            return __real_open(path,flags,mode);
        }
        return __real_open(path,flags);
    }
    if(gpu_fd>=0){errno=EBUSY;return -1;}
    if(virgl_renderer_init(&cookie,VIRGL_RENDERER_USE_EGL|VIRGL_RENDERER_USE_SURFACELESS,&callbacks)) {
        errno=ENODEV;return -1;
    }
    if(virgl_renderer_context_create(1,6,"kilons")) {
        virgl_renderer_cleanup(&cookie);errno=EIO;return -1;
    }
    gpu_fd=__real_open("/dev/null",O_RDWR|O_CLOEXEC);
    if(gpu_fd<0){virgl_renderer_context_destroy(1);virgl_renderer_cleanup(&cookie);}
    return gpu_fd;
}
static void drop(unsigned id) {
    struct backing *r=&resources[id];
    virgl_renderer_ctx_detach_resource(1,id);
    virgl_renderer_resource_unref(id);
    free(r->data);*r=(struct backing){0};
}
int __wrap_close(int fd) {
    if(fd!=gpu_fd || fd<0)return __real_close(fd);
    for(unsigned id=2;id<=9;id++)if(resources[id].data)drop(id);
    virgl_renderer_context_destroy(1);virgl_renderer_cleanup(&cookie);gpu_fd=-1;
    return __real_close(fd);
}
int __wrap_ioctl(int fd,unsigned long op,...) {
    va_list ap;va_start(ap,op);void *arg=va_arg(ap,void *);va_end(ap);
    if(fd!=gpu_fd || fd<0)return __real_ioctl(fd,op,arg);
    if(op==KGPU_GET_CAPS) {
        struct kgpu_caps *c=arg;
        memset(c,0,sizeof *c);c->id=1;c->version=1;c->size=4;return 0;
    }
    if(op==KGPU_CREATE_TEXTURE) {
        struct kgpu_texture *q=arg;
        if(q->id<2 || q->id>9 || resources[q->id].data || !q->width || !q->height)
            goto invalid;
        int buffer=q->format==KGPU_BUFFER;
        size_t size=buffer?q->width:(size_t)q->width*q->height*4;
        struct backing *r=&resources[q->id];
        r->data=calloc(1,size);
        if(!r->data)return -1;
        r->width=q->width;r->height=q->height;r->format=q->format;r->size=size;
        r->iov=(struct iovec){r->data,size};
        struct virgl_renderer_resource_create_args a={q->id,buffer?0:2,
            buffer?0:q->format,buffer?64U:q->format==KGPU_Z24S8?1U:10U,
            q->width,q->height,1,1,0,0,0};
        if(virgl_renderer_resource_create(&a,NULL,0)){free(r->data);*r=(struct backing){0};goto io;}
        if(virgl_renderer_resource_attach_iov(q->id,&r->iov,1)) {
            virgl_renderer_resource_unref(q->id);free(r->data);*r=(struct backing){0};goto io;
        }
        virgl_renderer_ctx_attach_resource(1,q->id);return 0;
    }
    if(op==KGPU_DESTROY) {
        unsigned id=((struct kgpu_destroy *)arg)->id;
        if(id<2 || id>9 || !resources[id].data)goto invalid;
        drop(id);return 0;
    }
    if(op==KGPU_READ || op==KGPU_WRITE) {
        struct kgpu_chunk *q=arg;
        if(q->id<2 || q->id>9 || !resources[q->id].data)goto invalid;
        struct backing *r=&resources[q->id];
        if(q->size>KGPU_CHUNK || q->offset>r->size || q->size>r->size-q->offset)goto invalid;
        if(op==KGPU_READ)memcpy(q->data,r->data+q->offset,q->size);
        else memcpy(r->data+q->offset,q->data,q->size);
        return 0;
    }
    if(op==KGPU_TRANSFER) {
        struct kgpu_transfer *q=arg;
        if(q->id<2 || q->id>9 || !resources[q->id].data)goto invalid;
        struct backing *r=&resources[q->id];
        struct virgl_box box={0,0,0,r->width,r->height,1};
        unsigned stride=r->format==KGPU_BUFFER?0:r->width*4;
        int rc=q->direction==KGPU_TO_HOST?
            virgl_renderer_transfer_write_iov(q->id,1,0,stride,r->size,&box,0,NULL,0):
            virgl_renderer_transfer_read_iov(q->id,1,0,stride,r->size,&box,0,NULL,0);
        if(rc)goto io;
        return 0;
    }
    if(op==KGPU_SUBMIT) {
        struct kgpu_submit *q=arg;
        if(!q->count || q->count>KGPU_MAX_WORDS)goto invalid;
        if(virgl_renderer_submit_cmd(q->words,1,q->count))goto io;
        return 0;
    }
invalid:
    errno=EINVAL;return -1;
io:
    errno=EIO;return -1;
}
