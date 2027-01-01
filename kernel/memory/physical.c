#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <kilons/memory.h>
#include <kilons/limine.h>
#include <kilons/spinlock.h>

/* Four-level x86-64 PTEs carry at most 52 physical address bits. Metadata
 * lives in the RAM region it describes, so holes cost no bitmap space. */
#define PHYS_END (UINT64_C(1) << 52)
#define MAX_EVENTS (2U * (4096U + 1024U + 2U))
#define MAX_REGIONS (MAX_EVENTS / 2U)
struct event { uint64_t page; int usable, blocked; };
struct region {
    uint64_t first, pages, cursor;
    uint8_t *allocated, *mapped;
};
static struct event events[MAX_EVENTS];
static struct region regions[MAX_REGIONS];
static unsigned event_count, region_count;
static struct memory_stats stats;
static uint64_t hhdm;
static bool initialized;
/* Frame ownership and counters may be accessed by different CPUs. */
static struct kilons_spinlock frames_lock=KILONS_SPINLOCK_INIT;

static bool bit(const uint8_t *b,uint64_t i) {return (b[i/8] & (1U<<(i%8)))!=0;}
static void set(uint8_t *b,uint64_t i) {b[i/8]|=(uint8_t)(1U<<(i%8));}
static void clear(uint8_t *b,uint64_t i) {b[i/8]&=(uint8_t)~(1U<<(i%8));}
static unsigned bit_count(unsigned byte) {
    static const uint8_t nibble[16]={0,1,1,2,1,2,2,3,1,2,2,3,2,3,3,4};
    return nibble[byte&15U]+nibble[(byte>>4)&15U];
}

void *memory_phys_ptr(uint64_t phys) {
    if(phys>=PHYS_END || phys>UINT64_MAX-hhdm)return NULL;
    return (void *)(uintptr_t)(phys+hhdm);
}
uint64_t memory_hhdm_offset(void) {return hhdm;}

/* Usable ranges are rounded inwards, exclusions outwards. */
static bool add_range(uint64_t base,uint64_t length,bool usable) {
    if(!length || base>UINT64_MAX-length)return false;
    uint64_t end=base+length;
    if(base>=PHYS_END)return true;
    if(end>PHYS_END)end=PHYS_END;
    /* Only accept RAM whose direct-map address cannot wrap. */
    if(usable && (base>UINT64_MAX-hhdm || end-1>UINT64_MAX-hhdm))return false;
    uint64_t first=base/PAGE_SIZE, last=end/PAGE_SIZE;
    if(usable) {if(base%PAGE_SIZE)first++;}
    else if(end%PAGE_SIZE)last++;
    if(first>=last)return true;
    if(event_count>MAX_EVENTS-2)return false;
    events[event_count++]=(struct event){first,usable?1:0,usable?0:1};
    events[event_count++]=(struct event){last,usable?-1:0,usable?0:-1};
    return true;
}
static void swap_event(unsigned a,unsigned b) {
    struct event t=events[a];events[a]=events[b];events[b]=t;
}
static void sift(unsigned root,unsigned count) {
    while(root<count/2) {
        unsigned child=root*2+1;
        if(child+1<count && events[child].page<events[child+1].page)child++;
        if(events[root].page>=events[child].page)break;
        swap_event(root,child);root=child;
    }
}
static void sort_events(void) {
    for(unsigned i=event_count/2;i>0;i--)sift(i-1,event_count);
    for(unsigned n=event_count;n>1;n--) {swap_event(0,n-1);sift(0,n-1);}
}

bool memory_init(const struct limine_memmap_response *map,
                 const struct limine_module_response *modules,
                 uint64_t kernel_start,uint64_t kernel_end,uint64_t offset) {
    initialized=false;region_count=event_count=0;stats=(struct memory_stats){0};hhdm=offset;
    if(!map || !map->entries || !map->entry_count || map->entry_count>4096 ||
       kernel_end<kernel_start || (modules && (modules->module_count>1024 ||
       (modules->module_count && !modules->modules))))return false;
    for(uint64_t i=0;i<map->entry_count;i++) {
        const struct limine_memmap_entry *e=map->entries[i];
        if(!e || !add_range(e->base,e->length,e->type==LIMINE_MEMMAP_USABLE))return false;
    }
    if(kernel_end>kernel_start && !add_range(kernel_start,kernel_end-kernel_start,false))return false;
    if(modules)for(uint64_t i=0;i<modules->module_count;i++) {
        const struct limine_file *m=modules->modules[i];
        if(!m || !m->address || !m->size || (uint64_t)(uintptr_t)m->address<offset ||
           !add_range((uint64_t)(uintptr_t)m->address-offset,m->size,false))return false;
    }
    if(!add_range(0,PAGE_SIZE,false))return false;
    sort_events();
    int usable=0,blocked=0;
    uint64_t previous=0;
    for(unsigned i=0;i<event_count;) {
        uint64_t page=events[i].page;
        if(page>previous && usable>0 && !blocked) {
            if(region_count && regions[region_count-1].first+regions[region_count-1].pages==previous)
                regions[region_count-1].pages+=page-previous;
            else {
                if(region_count==MAX_REGIONS)return false;
                regions[region_count++]=(struct region){.first=previous,.pages=page-previous};
            }
        }
        do {usable+=events[i].usable;blocked+=events[i].blocked;i++;}
        while(i<event_count && events[i].page==page);
        if(usable<0 || blocked<0)return false;
        previous=page;
    }
    /* Reserve whole frames at the beginning of each interval for both
     * bitmaps. Very small intervals may consist entirely of metadata. */
    unsigned out=0;
    for(unsigned i=0;i<region_count;i++) {
        struct region r=regions[i];
        uint64_t bytes=(r.pages+7)/8;
        uint64_t meta=(bytes*2+PAGE_SIZE-1)/PAGE_SIZE;
        if(meta>r.pages)return false;
        uint64_t phys=r.first*PAGE_SIZE;
        uint8_t *storage=memory_phys_ptr(phys);
        if(!storage || meta*PAGE_SIZE>SIZE_MAX || meta*PAGE_SIZE>UINT64_MAX-(phys+offset))return false;
        for(uint64_t j=0;j<meta*PAGE_SIZE;j++)storage[j]=0;
        stats.firmware_usable_pages+=r.pages;
        stats.metadata_pages+=meta;
        r.first+=meta;r.pages-=meta;r.cursor=0;
        if(!r.pages)continue;
        r.allocated=storage;r.mapped=storage+bytes;
        regions[out++]=r;
        stats.managed_pages+=r.pages;
        stats.highest_address=(r.first+r.pages)*PAGE_SIZE;
    }
    region_count=out;
    stats.regions=out;stats.free_pages=stats.managed_pages;
    initialized=out!=0;
    return initialized;
}

/* Binary lookup keeps sparse high-address memory inexpensive. Caller holds
 * frames_lock. */
static struct region *lookup(uint64_t phys,uint64_t *index) {
    if(!initialized || !phys || phys%PAGE_SIZE)return NULL;
    uint64_t page=phys/PAGE_SIZE;
    unsigned lo=0,hi=region_count;
    while(lo<hi) {
        unsigned mid=lo+(hi-lo)/2;struct region *r=&regions[mid];
        if(page<r->first)hi=mid;
        else if(page-r->first>=r->pages)lo=mid+1;
        else {*index=page-r->first;return r;}
    }
    return NULL;
}
static uint64_t allocate_run(uint64_t count,uint64_t align,uint64_t ceiling) {
    if(!count || !align || (align&(align-1)) || count>PHYS_END/PAGE_SIZE ||
       align>PHYS_END/PAGE_SIZE)return 0;
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock);
    if(!initialized || count>stats.free_pages)goto fail;
    for(unsigned n=0;n<region_count;n++) {
        struct region *r=&regions[n];
        uint64_t limit=ceiling/PAGE_SIZE;
        if(limit<=r->first)continue;
        limit-=r->first;if(limit>r->pages)limit=r->pages;
        if(count>limit)continue;
        /* A single-page allocation uses the cursor and wraps. Larger runs
         * start at the beginning so a run straddling the cursor is found. */
        unsigned passes=count==1 && align==1 ? 2U:1U;
        uint64_t cursor=passes==2 && r->cursor<limit?r->cursor:0;
        for(unsigned pass=0;pass<passes;pass++) {
            uint64_t begin=pass?0:cursor;
            uint64_t end=pass?cursor:limit;
            for(uint64_t i=begin;i<end && count<=end-i;) {
                uint64_t absolute=r->first+i;
                uint64_t skip=(-absolute)&(align-1);
                if(skip>end-i || count>end-i-skip)break;
                i+=skip;
                uint64_t j=0;
                while(j<count && !bit(r->allocated,i+j))j++;
                if(j==count) {
                    for(j=0;j<count;j++)set(r->allocated,i+j);
                    stats.free_pages-=count;stats.allocated_pages+=count;
                    r->cursor=i+count;if(r->cursor>=r->pages)r->cursor=0;
                    uint64_t result=(r->first+i)*PAGE_SIZE;
                    kilons_spin_unlock_irqrestore(&frames_lock,flags);return result;
                }
                i+=j+1;
            }
        }
    }
fail:
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return 0;
}
uint64_t page_alloc_contiguous(uint64_t pages,uint64_t alignment_pages,uint64_t max_phys_exclusive) {
    return allocate_run(pages,alignment_pages,max_phys_exclusive);
}
uint64_t page_alloc(void) {return allocate_run(1,1,PHYS_END);}
uint64_t page_alloc_below(uint64_t ceiling) {return allocate_run(1,1,ceiling);}
bool page_free_contiguous(uint64_t phys,uint64_t pages) {
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock),i=0;
    struct region *r=lookup(phys,&i);
    if(!r || !pages || pages>r->pages-i)goto fail;
    for(uint64_t n=0;n<pages;n++)if(!bit(r->allocated,i+n) || bit(r->mapped,i+n))goto fail;
    for(uint64_t n=0;n<pages;n++)clear(r->allocated,i+n);
    stats.free_pages+=pages;stats.allocated_pages-=pages;
    if(i<r->cursor)r->cursor=i;
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return true;
fail:
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return false;
}
bool page_free(uint64_t phys) {return page_free_contiguous(phys,1);}
bool page_is_allocated(uint64_t phys) {
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock),i=0;
    struct region *r=lookup(phys,&i);
    bool ok=r && bit(r->allocated,i);
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return ok;
}
bool page_tables_valid(const uint64_t *frames,unsigned count) {
    if(!frames || !count)return false;
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock);
    bool ok=true;
    for(unsigned n=0;n<count;n++) {
        uint64_t index;
        struct region *r=lookup(frames[n],&index);
        if(!r || !bit(r->allocated,index) || bit(r->mapped,index)) {
            ok=false;break;
        }
    }
    kilons_spin_unlock_irqrestore(&frames_lock,flags);
    return ok;
}
bool page_claim_mapping(uint64_t phys) {
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock),i=0;
    struct region *r=lookup(phys,&i);
    bool ok=r && bit(r->allocated,i) && !bit(r->mapped,i);
    if(ok){set(r->mapped,i);stats.mapped_pages++;}
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return ok;
}
bool page_release_mapping(uint64_t phys) {
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock),i=0;
    struct region *r=lookup(phys,&i);
    bool ok=r && bit(r->allocated,i) && bit(r->mapped,i);
    if(ok){clear(r->mapped,i);stats.mapped_pages--;}
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return ok;
}
bool page_is_mapped(uint64_t phys) {
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock),i=0;
    struct region *r=lookup(phys,&i);
    bool ok=r && bit(r->allocated,i) && bit(r->mapped,i);
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return ok;
}
bool memory_validate(void) {
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock),free=0,allocated=0,mapped=0,total=0;
    bool ok=initialized;
    for(unsigned n=0;ok && n<region_count;n++) {
        struct region *r=&regions[n];
        if(!r->pages || r->cursor>=r->pages ||
           (n && regions[n-1].first+regions[n-1].pages>r->first)) {ok=false;break;}
        total+=r->pages;
        /* Check full bytes at a time. At large RAM sizes, walking every
         * frame separately makes the boot audit unnecessarily slow. */
        for(uint64_t i=0;i<(r->pages+7)/8;i++) {
            unsigned a=r->allocated[i],m=r->mapped[i];
            unsigned valid=(r->pages-i*8)>=8?255U:(1U<<(r->pages-i*8))-1U;
            if((m&~a) || ((a|m)&~valid)){ok=false;break;}
            unsigned ac=bit_count(a);
            allocated+=ac;free+=bit_count(valid)-ac;
            mapped+=bit_count(m);
        }
    }
    ok=ok && free==stats.free_pages && allocated==stats.allocated_pages &&
       mapped==stats.mapped_pages && total==stats.managed_pages;
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return ok;
}
uint32_t memory_free_pages(void) {
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock),n=stats.free_pages;
    kilons_spin_unlock_irqrestore(&frames_lock,flags);return n>UINT32_MAX?UINT32_MAX:(uint32_t)n;
}
void memory_get_stats(struct memory_stats *out) {
    if(!out)return;
    uint64_t flags=kilons_spin_lock_irqsave(&frames_lock);*out=stats;kilons_spin_unlock_irqrestore(&frames_lock,flags);
}
