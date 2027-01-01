/* Modern virtio PCI GPU, split control virtqueue, fenced 2D and virgl. */
#include <kilons/virtio_gpu.h>
#include <kilons/framebuffer.h>
#include <kilons/pci.h>
#include <kilons/memory.h>
#include <kilons/vm.h>
#include <kilons/heap.h>
#include <kilons/gpu_damage.h>
#include <kilons/virgl.h>
#include <kilons/kerrno.h>
#include "../../include/sys/virtio_gpu.h"
#include "../../include/virgl_session.h"
#include <stdint.h>
#include <stddef.h>

#define QSIZE 8U
#define WIDTH 800U
#define HEIGHT 600U
#define IMAGE_BYTES (WIDTH*HEIGHT*4U)
#define IMAGE_PAGES ((IMAGE_BYTES+4095U)/4096U)
#define CMD_BYTES 8192U
#define RESOURCE 1U
#define F_NEXT 1U
#define F_WRITE 2U
#define GPU_OK 0x1100U
#define GPU_DISPLAY_OK 0x1101U
#define GET_DISPLAY 0x100U
#define CREATE_2D 0x101U
#define UNREF 0x102U
#define SET_SCANOUT 0x103U
#define FLUSH 0x104U
#define TRANSFER 0x105U
#define ATTACH 0x106U
#define DETACH 0x107U
#define FENCE 1U

struct descriptor {uint64_t addr;uint32_t len;uint16_t flags,next;};
struct used_elem {uint32_t id,len;};
struct header {uint32_t type,flags;uint64_t fence;uint32_t ctx;uint8_t ring,pad[3];};
struct rect {uint32_t x,y,w,h;};
struct mem_entry {uint64_t addr;uint32_t len,pad;};
_Static_assert(sizeof(struct header)==24,"virtio gpu header");
_Static_assert(sizeof(struct descriptor)==16,"virtqueue descriptor");
_Static_assert(32U+IMAGE_PAGES*16U<=CMD_BYTES,"attach command capacity");
struct gpu {
    struct pci_address pci;
    void *mapping;size_t map_length;
    volatile uint8_t *common,*notify;
    uint32_t notify_multiplier,notify_length;
    uint64_t ring_phys,cmd_phys[2],response_phys;
    volatile struct descriptor *desc;
    volatile uint16_t *avail,*used;
    uint8_t *cmd[2],*response;
    volatile uint16_t *doorbell;
    void *raw_image;uint8_t *image;
    uint16_t produced,consumed;
    uint64_t fence;
    struct gpu_damage_regions damage;
    uint64_t last_present;
    uint32_t response_len;
    bool ready,active,broken,virgl;
};
static struct gpu g;
static _Alignas(8) uint8_t command[CMD_BYTES];
static void zero(void *p,size_t n){uint8_t *b=p;while(n--)*b++=0;}
static void copy(void *dst,const void *src,size_t n) {
    uint8_t *d=dst;const uint8_t *s=src;while(n--)*d++=*s++;
}
static void barrier(void){__atomic_thread_fence(__ATOMIC_SEQ_CST);}
static uint8_t r8(unsigned off){return *(volatile uint8_t *)(g.common+off);}
static uint16_t r16(unsigned off){return *(volatile uint16_t *)(g.common+off);}
static uint32_t r32(unsigned off){return *(volatile uint32_t *)(g.common+off);}
static void w8(unsigned off,uint8_t n){*(volatile uint8_t *)(g.common+off)=n;}
static void w16(unsigned off,uint16_t n){*(volatile uint16_t *)(g.common+off)=n;}
static void w32(unsigned off,uint32_t n){*(volatile uint32_t *)(g.common+off)=n;}
static void address(unsigned off,uint64_t n){w32(off,(uint32_t)n);w32(off+4,(uint32_t)(n>>32));}
static void dma_free(void) {
    if(g.ring_phys)page_free(g.ring_phys);
    for(unsigned i=0;i<2;i++)if(g.cmd_phys[i])page_free(g.cmd_phys[i]);
    if(g.response_phys)page_free(g.response_phys);
    g.ring_phys=g.cmd_phys[0]=g.cmd_phys[1]=g.response_phys=0;
}
/* The device must acknowledge reset before its DMA pages can be reclaimed. */
static bool reset(void) {
    if(!g.common)return true;
    w8(20,0);barrier();
    for(unsigned i=0;i<1000000U;i++)if(!r8(20))return true;
    return false;
}
static void cleanup(void) {
    if(!reset()) {g.broken=true;g.ready=false;return;}
    dma_free();
    if(g.mapping)vm_iounmap(g.mapping,g.map_length);
    g=(struct gpu){0};
}
static bool dma_page(uint64_t *phys,uint8_t **ptr) {
    *phys=page_alloc();
    if(!*phys)return false;
    *ptr=memory_phys_ptr(*phys);
    if(!*ptr)return false;
    zero(*ptr,4096);return true;
}
/* One fenced request at a time. On timeout keep all DMA storage reserved. */
#ifdef KILONS_VIRTIO_GPU_TEST
/* Hosted tests replace only the device transaction, leaving resource
 * ownership and session bookkeeping in the real driver. */
extern bool virtio_gpu_test_request(const uint8_t *,size_t,uint32_t,uint8_t *,uint32_t *);
static bool request(size_t size,uint32_t expected) {
    if(!g.ready || g.broken || size<sizeof(struct header) || size>CMD_BYTES)return false;
    return virtio_gpu_test_request(command,size,expected,g.response,&g.response_len);
}
#else
static bool request(size_t size,uint32_t expected) {
    if(!g.ready || g.broken || size<sizeof(struct header) || size>CMD_BYTES)return false;
    struct header *h=(struct header *)command;
    h->flags=FENCE;h->fence=++g.fence;
    size_t first=size>4096?4096:size;
    copy(g.cmd[0],command,first);
    if(size>first)copy(g.cmd[1],command+first,size-first);
    zero(g.response,4096);
    unsigned segments=size>4096?2:1;
    for(unsigned i=0;i<segments;i++) {
        g.desc[i]=(struct descriptor){g.cmd_phys[i],(uint32_t)(i?size-first:first),F_NEXT,(uint16_t)(i+1)};
    }
    g.desc[segments]=(struct descriptor){g.response_phys,4096,F_WRITE,0};
    unsigned slot=g.produced&(QSIZE-1);
    g.avail[2+slot]=0;
    barrier();g.avail[1]=++g.produced;barrier();
    *g.doorbell=0;barrier();
    for(unsigned i=0;i<200000000U;i++) {
        if(g.used[1]!=g.consumed) {
            barrier();
            volatile uint32_t *element=(volatile uint32_t *)(g.used+2+(g.consumed&(QSIZE-1))*4);
            uint32_t id=element[0],len=element[1];g.consumed++;
            const struct header *reply=(const struct header *)g.response;
            g.response_len=len;
            if(id || len<sizeof(*reply) || len>4096 || reply->fence!=g.fence ||
               !(reply->flags&FENCE) || reply->type!=expected)return false;
            return true;
        }
        __asm__ volatile("pause" ::: "memory");
    }
    g.broken=true;g.ready=false;
    return false;
}
#endif
static struct header *begin(uint32_t type) {
    zero(command,sizeof command);
    struct header *h=(struct header *)command;h->type=type;return h;
}
static void word(size_t at,uint32_t value){copy(command+at,&value,4);}
static void quad(size_t at,uint64_t value){copy(command+at,&value,8);}
static bool resource_command(uint32_t type) {
    begin(type);word(24,RESOURCE);return request(32,GPU_OK);
}
bool virtio_gpu_init(void) {
    if(g.ready)return true;
    if(g.broken)return false;
    const struct pci_device *dev=NULL;
    for(size_t i=0;i<pci_device_count();i++) {
        const struct pci_device *d=pci_device_at(i);
        if(d && d->vendor_id==0x1af4 && d->device_id==0x1050){dev=d;break;}
    }
    if(!dev || !(pci_read16(dev->address,6)&0x10))return false;
    uint16_t ptr=pci_read16(dev->address,0x34)&0xfcU;
    unsigned common_bar=6,notify_bar=6;
    uint32_t common_off=0,notify_off=0,notify_len=0,mult=0;
    uint64_t visited=0;
    while(ptr>=0x40 && ptr<=0xec && !(visited&(1ULL<<(ptr/4)))) {
        visited|=1ULL<<(ptr/4);
        uint32_t cap=pci_read32(dev->address,ptr);
        unsigned next=(cap>>8)&0xfcU,len=(cap>>16)&255U,type=cap>>24;
        if((cap&255U)==9 && len>=16 && ptr+len<=256 && (type==1 || type==2)) {
            unsigned bar=pci_read32(dev->address,ptr+4)&255U;
            uint32_t off=pci_read32(dev->address,ptr+8),size=pci_read32(dev->address,ptr+12);
            if(bar<6 && size && off<=UINT32_MAX-size) {
                if(type==1 && size>=56 && common_bar==6){common_bar=bar;common_off=off;}
                if(type==2 && len>=20 && notify_bar==6) {
                    notify_bar=bar;notify_off=off;notify_len=size;
                    mult=pci_read32(dev->address,ptr+16);
                }
            }
        }
        ptr=next;
    }
    if(common_bar>=6 || common_bar!=notify_bar || !mult || (common_off&7U) || (notify_off&1U))return false;
    struct pci_bar bar=pci_get_bar(dev,common_bar);
    if((bar.kind!=PCI_BAR_MEM32 && bar.kind!=PCI_BAR_MEM64) || !bar.address)return false;
    uint32_t low=common_off<notify_off?common_off:notify_off;
    uint64_t end1=(uint64_t)common_off+56,end2=(uint64_t)notify_off+notify_len;
    uint64_t end=end1>end2?end1:end2;
    if(end<=low || end-low>1024*1024 || bar.address>UINT64_MAX-low)return false;
    g.map_length=(size_t)(end-low);
    g.mapping=vm_ioremap(bar.address+low,g.map_length);
    if(!g.mapping){g=(struct gpu){0};return false;}
    g.common=(volatile uint8_t *)g.mapping+(common_off-low);
    g.notify=(volatile uint8_t *)g.mapping+(notify_off-low);
    g.notify_length=notify_len;g.notify_multiplier=mult;g.pci=dev->address;
    if(!pci_enable(dev,PCI_COMMAND_MEMORY|PCI_COMMAND_BUS_MASTER) || !reset())goto fail;
    w8(20,1);w8(20,3);
    w32(0,1);if(!(r32(4)&1U))goto fail;
    w32(8,1);w32(12,1);w32(0,0);
    g.virgl=(r32(4)&1U)!=0;
    w32(8,0);w32(12,g.virgl?1U:0U);
    w8(20,11);if(!(r8(20)&8))goto fail;
    w16(22,0);if(r16(24)<QSIZE || r16(28))goto fail;
    w16(24,QSIZE);
    uint64_t notify_offset=(uint64_t)r16(30)*mult;
    if(notify_offset+2>notify_len || (notify_offset&1))goto fail;
    g.doorbell=(volatile uint16_t *)(g.notify+notify_offset);
    uint8_t *ring;
    if(!dma_page(&g.ring_phys,&ring) ||
       !dma_page(&g.cmd_phys[0],&g.cmd[0]) ||
       !dma_page(&g.cmd_phys[1],&g.cmd[1]) ||
       !dma_page(&g.response_phys,&g.response))goto fail;
    g.desc=(volatile struct descriptor *)ring;
    g.avail=(volatile uint16_t *)(ring+128);
    g.used=(volatile uint16_t *)(ring+160);
    g.avail[0]=1; /* suppress interrupts; completion is polled */
    address(32,g.ring_phys);address(40,g.ring_phys+128);address(48,g.ring_phys+160);
    barrier();w16(28,1);w8(20,15);
    if((r8(20)&15)!=15)goto fail;
    g.ready=true;
    begin(GET_DISPLAY);
    if(!request(sizeof(struct header),GPU_DISPLAY_OK))goto fail;
    /* First scanout must be enabled. QEMU allows setting its mode below. */
    uint32_t enabled;copy(&enabled,g.response+40,4);
    if(!enabled)goto fail;
    return true;
fail:
    cleanup();return false;
}
bool virtio_gpu_acquire(struct framebuffer_view *view) {
    if(!view || !g.ready || g.active || g.broken)return false;
    size_t alloc=IMAGE_PAGES*4096U+4095U;
    g.raw_image=kmalloc(alloc);
    if(!g.raw_image)return false;
    g.image=(uint8_t *)(((uintptr_t)g.raw_image+4095U)&~(uintptr_t)4095U);
    zero(g.image,IMAGE_PAGES*4096U);
    bool created=false,attached=false;
    begin(CREATE_2D);word(24,RESOURCE);word(28,2);word(32,WIDTH);word(36,HEIGHT);
    if(!request(40,GPU_OK))goto fail;
    created=true;
    begin(ATTACH);word(24,RESOURCE);word(28,IMAGE_PAGES);
    for(unsigned i=0;i<IMAGE_PAGES;i++) {
        uint64_t phys=vm_translate((uintptr_t)(g.image+(size_t)i*4096));
        if(!phys || (phys&4095))goto fail;
        struct mem_entry entry={phys,4096,0};
        copy(command+32+(size_t)i*16,&entry,sizeof entry);
    }
    if(!request(32U+IMAGE_PAGES*16U,GPU_OK))goto fail;
    attached=true;
    begin(SET_SCANOUT);word(32,WIDTH);word(36,HEIGHT);word(40,0);word(44,RESOURCE);
    if(!request(48,GPU_OK))goto fail;
    g.active=true;g.last_present=0;
    gpu_regions_full(&g.damage,WIDTH,HEIGHT);
    *view=(struct framebuffer_view){g.image,WIDTH,HEIGHT,WIDTH*4,32,1,8,16,8,8,8,0};
    return true;
fail:
    /* A failed command may have reached the device. Reset before releasing
     * any backing pages, even when the response itself was malformed. */
    (void)created;(void)attached;
    if(!reset()){g.broken=true;g.ready=false;return false;}
    if(g.raw_image)kfree(g.raw_image);
    g.raw_image=NULL;g.image=NULL;
    cleanup();
    return false;
}
void virtio_gpu_damage(size_t offset,size_t length) {
    if(g.active)gpu_regions_add(&g.damage,offset,length,WIDTH,HEIGHT);
}
bool virtio_gpu_healthy(void) {return g.active && g.ready && !g.broken;}
void virtio_gpu_poll(void) {
    extern uint64_t interrupt_ticks(void);
    if(!virtio_gpu_healthy() || !g.damage.count)return;
    uint64_t now=interrupt_ticks();
    if(g.last_present && now-g.last_present<2)return;
    /* Limit synchronous commands per poll so input and scheduling can run. */
    for(unsigned i=0;i<4 && g.damage.count;i++) {
        struct gpu_damage d=g.damage.rect[0];
        begin(TRANSFER);word(24,d.x);word(28,d.y);word(32,d.w);word(36,d.h);
        quad(40,((uint64_t)d.y*WIDTH+d.x)*4);word(48,RESOURCE);
        if(!request(56,GPU_OK)){g.broken=true;return;}
        begin(FLUSH);word(24,d.x);word(28,d.y);word(32,d.w);word(36,d.h);word(40,RESOURCE);
        if(!request(48,GPU_OK)){g.broken=true;return;}
        gpu_regions_pop(&g.damage);
        g.last_present=now;
    }
}
void virtio_gpu_release(void) {
    if(!g.active)return;
    bool safe=false;
    if(!g.broken) {
        begin(SET_SCANOUT);
        if(request(48,GPU_OK) && resource_command(DETACH) && resource_command(UNREF))safe=true;
    }
    if(!safe){safe=reset();g.ready=false;g.broken=true;}
    if(safe && g.raw_image)kfree(g.raw_image);
    g.raw_image=NULL;g.image=NULL;g.active=false;g.damage=(struct gpu_damage_regions){0};
    if(!safe || g.broken) {g.broken=true;g.ready=false;}
}

/* The GPU owns backing pages until a fenced detach/unref or device reset.
 * Session resources have IDs 2..9; ID 1 remains reserved for the 2D scanout.
 * No userspace pointer is passed to the device. */
#define V3_SESSIONS 8U
#define V3_SLOTS 8U
#define V3_CREATE_CTX 0x200U
#define V3_DESTROY_CTX 0x201U
#define V3_ATTACH_CTX 0x202U
#define V3_DETACH_CTX 0x203U
#define V3_CREATE 0x204U
#define V3_TO_HOST 0x205U
#define V3_FROM_HOST 0x206U
#define V3_SUBMIT 0x207U
#define V3_CAP_INFO 0x108U
#define V3_CAP 0x109U
#define V3_OK_CAP_INFO 0x1102U
#define V3_OK_CAP 0x1103U
struct v3_texture {void *allocation;uint8_t *data;uint32_t id,width,height,bytes,buffer;};
struct v3_session {bool active;struct v3_texture textures[V3_SLOTS];};
static struct v3_session sessions[V3_SESSIONS];
static struct kgpu_caps cached_caps;
static struct kgpu_submit translated; /* serialized by the VFS device guard */
static void *v3_memcpy(void *d,const void *s,size_t n) {copy(d,s,n);return d;}
static unsigned v3_base(unsigned session) {return 2+(session-1)*V3_SLOTS;}
static bool v3_cmd(unsigned session,uint32_t type,uint32_t id) {
    begin(type);((struct header *)command)->ctx=session;word(24,id);
    return request(32,GPU_OK);
}
static struct v3_texture *v3_find(unsigned session,uint32_t id) {
    if(!session || session>V3_SESSIONS || id<2 || id>=2+V3_SLOTS)return NULL;
    struct v3_texture *t=&sessions[session-1].textures[id-2];
    return t->allocation?t:NULL;
}
bool virtio_gpu_3d_available(void) {return g.ready && g.virgl && !g.broken;}
int virtio_gpu_session_open(void) {
    if(!virtio_gpu_3d_available())return -K_ENXIO;
    unsigned id=1;
    while(id<=V3_SESSIONS && sessions[id-1].active)id++;
    if(id>V3_SESSIONS)return -K_EBUSY;
    if(!cached_caps.size) {
        begin(V3_CAP_INFO);word(24,0);
        if(!request(32,V3_OK_CAP_INFO) || g.response_len<40)return -K_EIO;
        uint32_t cap_id,version,size;
        v3_memcpy(&cap_id,g.response+24,4);v3_memcpy(&version,g.response+28,4);
        v3_memcpy(&size,g.response+32,4);
        if((cap_id!=1 && cap_id!=2) || !size || size>KGPU_CAP_BYTES)return -K_ENOTSUP;
        begin(V3_CAP);word(24,cap_id);word(28,version);
        if(!request(32,V3_OK_CAP) || g.response_len<24+size)return -K_EIO;
        zero(&cached_caps,sizeof cached_caps);
        cached_caps.id=cap_id;cached_caps.version=version;cached_caps.size=size;
        copy(cached_caps.data,g.response+24,size);
    }
    begin(V3_CREATE_CTX);((struct header *)command)->ctx=id;
    word(24,6);copy(command+32,"kilons",6);
    if(!request(96,GPU_OK))return -K_EIO;
    sessions[id-1].active=true;return (int)id;
}
static bool v3_drop(unsigned session,struct v3_texture *t) {
    if(!t || !t->allocation)return true;
    unsigned global=v3_base(session)+t->id-2;
    if(!v3_cmd(session,V3_DETACH_CTX,global))return false;
    begin(DETACH);word(24,global);if(!request(32,GPU_OK))return false;
    begin(UNREF);word(24,global);if(!request(32,GPU_OK))return false;
    kfree(t->allocation);*t=(struct v3_texture){0};return true;
}
/* A failed GPU command may have executed. Reset before freeing DMA backing.
 * All sessions become unusable after a device-wide failure. */
static void v3_abort(void) {
    bool stopped=reset();
    if(stopped)for(unsigned s=0;s<V3_SESSIONS;s++)for(unsigned i=0;i<V3_SLOTS;i++) {
        struct v3_texture *t=&sessions[s].textures[i];
        if(t->allocation)kfree(t->allocation);
        *t=(struct v3_texture){0};
    }
    g.ready=false;g.broken=true;
}
void virtio_gpu_session_close(unsigned session) {
    if(!session || session>V3_SESSIONS || !sessions[session-1].active)return;
    struct v3_session *s=&sessions[session-1];
    bool ok=!g.broken;
    for(unsigned i=0;i<V3_SLOTS && ok;i++)ok=v3_drop(session,&s->textures[i]);
    if(ok) {
        begin(V3_DESTROY_CTX);((struct header *)command)->ctx=session;
        ok=request(24,GPU_OK);
    }
    if(!ok)v3_abort();
    s->active=false;
}
static int v3_create(unsigned session,struct kgpu_texture *r) {
    if(r->id<2 || r->id>=2+V3_SLOTS || v3_find(session,r->id) ||
       !r->width || !r->height || (r->format!=KGPU_BUFFER && r->width>1024) ||
       (r->format==KGPU_BUFFER && r->width>65536) || r->height>1024 ||
       r->width>KGPU_MAX_PIXELS/r->height ||
       (r->format!=KGPU_BGRA8 && r->format!=KGPU_BGRX8 && r->format!=KGPU_RGBA8 && r->format!=KGPU_Z24S8 &&
        r->format!=KGPU_BUFFER) || (r->format==KGPU_BUFFER && r->height!=1))return -K_EINVAL;
    uint32_t bytes=r->format==KGPU_BUFFER?r->width:r->width*r->height*4U;
    unsigned pages=(bytes+4095U)/4096U;
    void *raw=kmalloc((size_t)pages*4096U+4095U);
    if(!raw)return -K_ENOSPC;
    uint8_t *data=(uint8_t *)(((uintptr_t)raw+4095U)&~(uintptr_t)4095U);
    zero(data,(size_t)pages*4096U);
    /* Record ownership before issuing commands so error recovery can retain it. */
    struct v3_texture *t=&sessions[session-1].textures[r->id-2];
    unsigned global=v3_base(session)+r->id-2;
    *t=(struct v3_texture){raw,data,r->id,r->width,r->height,bytes,r->format==KGPU_BUFFER};
    begin(V3_CREATE);word(24,global);word(28,r->format==KGPU_BUFFER?0:2);
    word(32,r->format==KGPU_BUFFER?64:r->format);
    /* A virgl buffer must use a single bind flag. GL buffers can also be
     * bound as index buffers after creation. */
    word(36,r->format==KGPU_BUFFER?(1U<<4):
            r->format==KGPU_Z24S8?1U:((1U<<1)|(1U<<3)));word(40,r->width);word(44,r->height);
    word(48,1);word(52,1);
    if(!request(72,GPU_OK))goto failed;
    begin(ATTACH);word(24,global);word(28,pages);
    for(unsigned i=0;i<pages;i++) {
        uint64_t phys=vm_translate((uintptr_t)(data+(size_t)i*4096));
        if(!phys || (phys&4095U))goto failed;
        struct mem_entry entry={phys,4096,0};
        copy(command+32+(size_t)i*16,&entry,sizeof entry);
    }
    if(!request(32U+pages*16U,GPU_OK) || !v3_cmd(session,V3_ATTACH_CTX,global))goto failed;
    return 0;
failed:
    /* Reinitialize the device on close, including any partially created object. */
    v3_abort();
    return -K_EIO;
}
int virtio_gpu_control(unsigned session,unsigned long op,void *arg) {
    if(!session || session>V3_SESSIONS || !sessions[session-1].active || g.broken || !arg)return -K_ENXIO;
    if(op==KGPU_GET_CAPS) {copy(arg,&cached_caps,sizeof cached_caps);return 0;}
    if(op==KGPU_CREATE_TEXTURE)return v3_create(session,arg);
    if(op==KGPU_DESTROY) {
        struct v3_texture *t=v3_find(session,((struct kgpu_destroy *)arg)->id);
        if(!t)return -K_EINVAL;
        if(!v3_drop(session,t)){v3_abort();return -K_EIO;}
        return 0;
    }
    if(op==KGPU_SUBMIT) {
        const struct kgpu_submit *s=arg;
        if(!s->count || s->count>KGPU_MAX_WORDS)return -K_EINVAL;
        translated=*s;unsigned mask=0;
        for(unsigned i=0;i<V3_SLOTS;i++)
            if(sessions[session-1].textures[i].allocation)mask|=1U<<(i+2);
        if(!kgpu_remap_submit(&translated,v3_base(session),mask))return -K_EINVAL;
        begin(V3_SUBMIT);((struct header *)command)->ctx=session;
        word(24,s->count*4U);copy(command+32,translated.words,s->count*4U);
        if(!request(32U+s->count*4U,GPU_OK)){v3_abort();return -K_EIO;}
        return 0;
    }
    if(op==KGPU_TRANSFER) {
        const struct kgpu_transfer *r=arg;
        struct v3_texture *t=v3_find(session,r->id);
        if(!t || (r->direction!=KGPU_TO_HOST && r->direction!=KGPU_FROM_HOST))return -K_EINVAL;
        begin(r->direction==KGPU_TO_HOST?V3_TO_HOST:V3_FROM_HOST);
        ((struct header *)command)->ctx=session;
        word(36,t->width);word(40,t->height);word(44,1);
        word(56,v3_base(session)+t->id-2);word(64,t->buffer?0:t->width*4U);word(68,t->buffer?0:t->bytes);
        if(!request(72,GPU_OK)){v3_abort();return -K_EIO;}
        return 0;
    }
    if(op==KGPU_READ || op==KGPU_WRITE) {
        struct kgpu_chunk *r=arg;
        struct v3_texture *t=v3_find(session,r->id);
        if(!t || r->size>KGPU_CHUNK || r->offset>t->bytes || r->size>t->bytes-r->offset)return -K_EINVAL;
        if(op==KGPU_READ)copy(r->data,t->data+r->offset,r->size);
        else copy(t->data+r->offset,r->data,r->size);
        return 0;
    }
    return -K_ENOTTY;
}
