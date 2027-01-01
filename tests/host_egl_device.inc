/* Build twice as described in ports/gles2/README.md. With GLES2_TEST_REAL,
 * the device model forwards commands to virglrenderer and reads real pixels. */
#include <GLES2/gl2kilons.h>
#include <sys/virtio_gpu.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/uio.h>

#ifdef GLES2_TEST_REAL
#include <virglrenderer.h>
struct virgl_box { uint32_t x,y,z,w,h,d; };
static int renderer_cookie;
static void fence(void *cookie,uint32_t id) {(void)cookie;(void)id;}
#endif

enum { DEVICE_FD=73 };
struct resource {
    uint32_t width,height,format;
    size_t size;
    unsigned char *data;
    struct iovec iov;
};
static struct resource res[10];
static int opened;
static unsigned submits, transfers;
#ifndef GLES2_TEST_REAL
static unsigned fail_submit;
#endif

int __wrap_open(const char *path,int flags,...) {
    assert(!opened && !strcmp(path,"/dev/gpu0"));
    assert((flags&O_ACCMODE)==O_RDWR);
#ifdef GLES2_TEST_REAL
    if(virgl_renderer_context_create(1,6,"kilons")) {errno=EIO;return -1;}
#endif
    opened=1;return DEVICE_FD;
}
static void drop(unsigned id) {
    assert(id>=2 && id<=9 && res[id].data);
#ifdef GLES2_TEST_REAL
    virgl_renderer_ctx_detach_resource(1,id);
    virgl_renderer_resource_unref(id);
#endif
    free(res[id].data);memset(&res[id],0,sizeof res[id]);
}
int __wrap_close(int fd) {
    assert(fd==DEVICE_FD && opened);
    for(unsigned id=2;id<=9;id++)if(res[id].data)drop(id);
#ifdef GLES2_TEST_REAL
    virgl_renderer_context_destroy(1);
#endif
    opened=0;return 0;
}
int __wrap_ioctl(int fd,unsigned long op,...) {
    assert(fd==DEVICE_FD && opened);
    va_list ap;va_start(ap,op);void *arg=va_arg(ap,void *);va_end(ap);
    if(op==KGPU_GET_CAPS) {
        struct kgpu_caps *c=arg;
        memset(c,0,sizeof *c);c->id=1;c->version=1;c->size=4;
    } else if(op==KGPU_CREATE_TEXTURE) {
        struct kgpu_texture *r=arg;
        assert(r->id>=2 && r->id<=9 && !res[r->id].data);
        struct resource *b=&res[r->id];
        b->width=r->width;b->height=r->height;b->format=r->format;
        b->size=r->format==KGPU_BUFFER?r->width:(size_t)r->width*r->height*4;
        b->data=calloc(1,b->size);assert(b->data);
        b->iov=(struct iovec){b->data,b->size};
#ifdef GLES2_TEST_REAL
        int isbuf=r->format==KGPU_BUFFER;
        struct virgl_renderer_resource_create_args a={
            r->id,isbuf?0:2,isbuf?64:r->format,
            isbuf?(1U<<4):r->format==KGPU_Z24S8?1U:10U,
            r->width,r->height,1,1,0,0,0
        };
        assert(!virgl_renderer_resource_create(&a,NULL,0));
        assert(!virgl_renderer_resource_attach_iov(r->id,&b->iov,1));
        virgl_renderer_ctx_attach_resource(1,r->id);
#endif
    } else if(op==KGPU_DESTROY) {
        drop(((struct kgpu_destroy *)arg)->id);
    } else if(op==KGPU_WRITE || op==KGPU_READ) {
        struct kgpu_chunk *r=arg;
        assert(r->id>=2 && r->id<=9 && res[r->id].data);
        struct resource *b=&res[r->id];
        assert(r->offset<=b->size && r->size<=b->size-r->offset && r->size<=KGPU_CHUNK);
        if(op==KGPU_WRITE)memcpy(b->data+r->offset,r->data,r->size);
        else memcpy(r->data,b->data+r->offset,r->size);
    } else if(op==KGPU_TRANSFER) {
        struct kgpu_transfer *r=arg;
        assert(r->id>=2 && r->id<=9 && res[r->id].data);
        struct resource *b=&res[r->id];transfers++;
#ifdef GLES2_TEST_REAL
        struct virgl_box box={0,0,0,b->width,b->height,1};
        unsigned stride=b->format==KGPU_BUFFER?0:b->width*4;
        int rc=r->direction==KGPU_TO_HOST?
            virgl_renderer_transfer_write_iov(r->id,1,0,stride,b->size,&box,0,NULL,0):
            virgl_renderer_transfer_read_iov(r->id,1,0,stride,b->size,&box,0,NULL,0);
        if(rc){fprintf(stderr,"transfer failed %d\n",rc);errno=EIO;return -1;}
#else
        (void)b;
#endif
    } else if(op==KGPU_SUBMIT) {
        struct kgpu_submit *s=arg;
        assert(s->count && s->count<=KGPU_MAX_WORDS);
        for(size_t i=0;i<s->count;) {
            size_t n=(s->words[i]>>16)+1U;
            assert(n<=s->count-i);i+=n;
        }
        submits++;
#ifndef GLES2_TEST_REAL
        if(fail_submit && submits==fail_submit){errno=EIO;return -1;}
#else
        int rc=virgl_renderer_submit_cmd(s->words,1,s->count);
        if(rc){fprintf(stderr,"submit failed %d\n",rc);errno=EIO;return -1;}
#endif
    } else assert(0);
    return 0;
}

