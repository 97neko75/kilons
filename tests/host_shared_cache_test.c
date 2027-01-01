/* Test the kernel's file-mapping cache using host memory. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "../kernel/arch/amd64/ring3.c"
unsigned smp_cpu_index(void){return 0;}

void *memory_phys_ptr(uint64_t address) { return (void *)(uintptr_t)address; }

static struct mapped_file_cache_page *insert_page(unsigned slot, unsigned dev,
        uint64_t ino, uint64_t off, unsigned char *bytes)
{
    assert(slot < MAPPED_FILE_CACHE_SLOTS && !mapped_file_cache[slot].used);
    assert(!mapped_cache_find(dev,ino,off));
    unsigned bucket=mapped_cache_bucket(dev,ino,off);
    struct mapped_file_cache_page *entry=&mapped_file_cache[slot];
    *entry=(struct mapped_file_cache_page){.pa=(uintptr_t)bytes,.device=dev,
        .inode=ino,.offset=off,.id=slot+1,.next=mapped_cache_buckets[bucket],.used=true};
    mapped_cache_buckets[bucket]=slot+1;
    mapped_cache_entries++;
    return entry;
}

int main(void)
{
    static unsigned char a[PAGE],b[PAGE],other[PAGE];
    memset(a,0x11,sizeof a);memset(b,0x22,sizeof b);memset(other,0x33,sizeof other);
    struct mapped_file_cache_page *first=insert_page(0,7,123,0,a);
    struct mapped_file_cache_page *second=insert_page(1,7,123,PAGE,b);
    struct mapped_file_cache_page *separate=insert_page(2,8,123,0,other);
    unsigned char buf[6]={0};
    ring3_shared_file_read(7,123,PAGE-2,buf,sizeof buf);
    assert(buf[0]==0x11 && buf[1]==0x11 && buf[2]==0x22 && buf[5]==0x22);
    const unsigned char data[]={1,2,3,4};
    ring3_shared_file_write(7,123,PAGE-2,data,sizeof data);
    assert(a[PAGE-2]==1 && a[PAGE-1]==2 && b[0]==3 && b[1]==4);
    assert(other[0]==0x33);
    ring3_shared_file_truncate(7,123,PAGE-1);
    assert(a[PAGE-2]==1 && a[PAGE-1]==0 && b[0]==0 && b[PAGE-1]==0);
    assert(other[PAGE-1]==0x33);
    memset(buf,0x55,sizeof buf);
    ring3_shared_file_read(7,999,0,buf,sizeof buf);
    assert(buf[0]==0x55);
    ring3_shared_file_write(7,123,UINT64_MAX-1,data,sizeof data);
    assert(a[0]==0x11);
    /* Find a distinct key in the same bucket and remove both chain positions. */
    unsigned bucket=mapped_cache_bucket(7,123,0);
    uint64_t collision=124;
    while(mapped_cache_bucket(7,collision,0)!=bucket)collision++;
    struct mapped_file_cache_page *third=insert_page(3,7,collision,0,other);
    assert(mapped_cache_find(7,123,0)==first);
    mapped_cache_remove(first);
    assert(!mapped_cache_find(7,123,0) && mapped_cache_find(7,collision,0)==third);
    mapped_cache_remove(third);mapped_cache_remove(second);mapped_cache_remove(separate);
    assert(!mapped_cache_entries);
    puts("shared file cache read/write/truncate, identity and collision PASS");
    return 0;
}
