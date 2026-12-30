#include <kilons/ram_overlay.h>
#include <kilons/block.h>
#include <kilons/memory.h>
#include <kilons/irq_guard.h>
#include <stddef.h>

#define OVERLAY_MAX_BYTES (128ULL * 1024 * 1024)
#define OVERLAY_PAGES (OVERLAY_MAX_BYTES / PAGE_SIZE)
static uint64_t frames[OVERLAY_PAGES];
static const uint8_t *source;
static uint64_t source_bytes;
static int registered=-1;

static void copy_bytes(uint8_t *dst,const uint8_t *src,size_t n) {
    for(size_t i=0;i<n;i++)dst[i]=src[i];
}
static bool overlay_read(void *ctx,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]) {
    (void)ctx;
    if(!source || lba>=source_bytes/BLOCK_SECTOR_SIZE)return false;
    uint64_t offset=lba*BLOCK_SECTOR_SIZE, index=offset/PAGE_SIZE;
    uint64_t flags=kilons_irq_save();
    const uint8_t *p=frames[index]?(const uint8_t *)memory_phys_ptr(frames[index]):source+index*PAGE_SIZE;
    if(p)copy_bytes(out,p+offset%PAGE_SIZE,BLOCK_SECTOR_SIZE);
    kilons_irq_restore(flags);
    return p!=NULL;
}
static bool overlay_write(void *ctx,uint64_t lba,const uint8_t in[BLOCK_SECTOR_SIZE]) {
    (void)ctx;
    if(!source || lba>=source_bytes/BLOCK_SECTOR_SIZE)return false;
    uint64_t offset=lba*BLOCK_SECTOR_SIZE,index=offset/PAGE_SIZE;
    uint64_t flags=kilons_irq_save();
    if(!frames[index]) {
        uint64_t phys=page_alloc();
        uint8_t *p=phys?memory_phys_ptr(phys):NULL;
        if(!p) {
            if(phys)(void)page_free(phys);
            kilons_irq_restore(flags);
            return false;
        }
        size_t n=(size_t)(source_bytes-index*PAGE_SIZE);
        if(n>PAGE_SIZE)n=PAGE_SIZE;
        copy_bytes(p,source+index*PAGE_SIZE,n);
        for(size_t i=n;i<PAGE_SIZE;i++)p[i]=0;
        frames[index]=phys;
    }
    uint8_t *p=memory_phys_ptr(frames[index]);
    if(p)copy_bytes(p+offset%PAGE_SIZE,in,BLOCK_SECTOR_SIZE);
    kilons_irq_restore(flags);
    return p!=NULL;
}
/* Flush establishes visibility in RAM only. No data survives reboot. */
static bool overlay_flush(void *ctx) {(void)ctx;return true;}
int ram_overlay_register(const void *image,uint64_t bytes) {
    if(registered>=0 || !image || !bytes || bytes>OVERLAY_MAX_BYTES || bytes%BLOCK_SECTOR_SIZE)return -1;
    struct block_device dev={bytes/BLOCK_SECTOR_SIZE,overlay_read,overlay_write,NULL};
    int id=block_register(&dev);
    if(id<0)return -1;
    source=image;source_bytes=bytes;registered=id;
    (void)block_set_flush(id,overlay_flush,NULL);
    return id;
}
