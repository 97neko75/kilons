/* Run the real allocator against mapped synthetic physical memory. */
#define _GNU_SOURCE
#include <kilons/memory.h>
#include <kilons/limine.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <pthread.h>
#include <sys/mman.h>

#define P 4096ULL
static void *exercise_frames(void *arg) {
    uintptr_t seed=(uintptr_t)arg+1;
    for(unsigned i=0;i<1000;i++) {
        uint64_t p;
        do {p=page_alloc();} while(!p);
        assert(page_claim_mapping(p));
        *(uint64_t *)memory_phys_ptr(p)=seed;
        assert(*(uint64_t *)memory_phys_ptr(p)==seed);
        assert(!page_free(p) && page_release_mapping(p) && page_free(p));
    }
    return NULL;
}
int main(void) {
    unsigned char *ram=mmap(NULL,256*P,PROT_READ|PROT_WRITE,
                            MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(ram!=MAP_FAILED);
    uint64_t base=UINT64_C(0x100000000)-128*P;
    uint64_t offset=(uint64_t)(uintptr_t)ram-base;
    struct limine_memmap_entry usable={base,256*P,LIMINE_MEMMAP_USABLE};
    struct limine_memmap_entry reserved={base+34*P,1,LIMINE_MEMMAP_ACPI_RECLAIMABLE};
    struct limine_memmap_entry overlap={base+33*P,3*P,LIMINE_MEMMAP_USABLE};
    struct limine_memmap_entry *entries[]={&usable,&reserved,&overlap};
    struct limine_memmap_response map={0,3,entries};
    struct limine_file module={0,(void *)(uintptr_t)(offset+base+18*P+1),P+3,0,0,0,0};
    struct limine_file *modules[]={&module};
    struct limine_module_response mods={0,1,modules};
    assert(memory_init(&map,&mods,base+40*P,base+42*P,offset));
    struct memory_stats st;
    memory_get_stats(&st);
    assert(st.firmware_usable_pages==251 && st.metadata_pages==4);
    assert(st.managed_pages==247 && st.free_pages==247 && st.highest_address==base+256*P);
    assert(memory_validate());
    uint64_t run=page_alloc_contiguous(8,16,UINT64_C(0x100000000));
    assert(run && !(run%(16*P)) && run+8*P<=UINT64_C(0x100000000));
    assert(page_claim_mapping(run+P));
    assert(!page_free_contiguous(run,8) && page_is_allocated(run));
    assert(page_release_mapping(run+P) && page_free_contiguous(run,8));
    assert(!page_free_contiguous(run,8));
    assert(!page_alloc_contiguous(1,3,UINT64_MAX));
    assert(!page_alloc_contiguous(0,1,UINT64_MAX));
    assert(!page_free(base+34*P) && !page_free(base+40*P));
    uint64_t pages[256];
    unsigned count=0;
    while(count<256 && (pages[count]=page_alloc()))count++;
    assert(count==247 && !page_alloc() && memory_validate());
    unsigned high=0;
    for(unsigned i=0;i<count;i++) {
        if(pages[i]>=UINT64_C(0x100000000))high++;
        assert(page_is_allocated(pages[i]));
        for(unsigned j=0;j<i;j++)assert(pages[i]!=pages[j]);
    }
    assert(high>0 && !page_alloc_below(UINT64_C(0x100000000)));
    assert(page_claim_mapping(pages[17]) && !page_claim_mapping(pages[17]));
    assert(!page_free(pages[17]) && page_release_mapping(pages[17]));
    for(unsigned i=0;i<count;i++)assert(page_free(pages[i]));
    assert(memory_validate() && memory_free_pages()==247);
    pthread_t threads[8];
    for(unsigned i=0;i<8;i++)assert(!pthread_create(&threads[i],NULL,exercise_frames,(void *)(uintptr_t)i));
    for(unsigned i=0;i<8;i++)assert(!pthread_join(threads[i],NULL));
    assert(memory_validate() && memory_free_pages()==247);
    assert(!page_free(0) && !page_free(base+1));
    usable.length=0;
    assert(!memory_init(&map,&mods,0,0,offset));
    assert(!page_alloc() && !memory_validate());
    usable.length=256*P;module.address=NULL;
    assert(!memory_init(&map,&mods,0,0,offset));
    map.entries=NULL;
    assert(!memory_init(&map,NULL,0,0,offset));
    assert(munmap(ram,256*P)==0);
    puts("physical sparse map / >4GiB / DMA ceiling / alignment / ownership PASS");
    return 0;
}
