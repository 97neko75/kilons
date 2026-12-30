#include <kilons/ram_overlay.h>
#include <kilons/block.h>
#include <kilons/memory.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char pages[2][4096];
static unsigned used,limit=2;
uint64_t page_alloc(void){if(used==limit)return 0;return (++used)*4096ULL;}
void *memory_phys_ptr(uint64_t p){return p>=4096 && p<=8192?pages[p/4096-1]:NULL;}
bool page_free(uint64_t p){(void)p;return false;}
int main(void)
{
    static unsigned char image[8192+512],out[512],data[512];
    for(unsigned i=0;i<sizeof image;i++)image[i]=(unsigned char)(i*7+3);
    memset(data,0x5a,sizeof data);
    block_init();
    assert(ram_overlay_register(image,513)<0);
    int id=ram_overlay_register(image,sizeof image);assert(id>=0);
    assert(ram_overlay_register(image,sizeof image)<0);
    assert(block_read(id,1,out) && !memcmp(out,image+512,512));
    assert(block_write(id,1,data) && used==1);
    assert(block_read(id,1,out) && !memcmp(out,data,512));
    assert(block_read(id,0,out) && !memcmp(out,image,512));
    assert(image[512]!=0x5a);
    assert(block_write(id,8,data) && used==2);
    assert(!block_write(id,16,data)); /* no third frame */
    assert(block_read(id,16,out) && !memcmp(out,image+8192,512));
    assert(!block_read(id,17,out) && !block_write(id,17,data));
    assert(block_flush(id));
    puts("RAM overlay copy-on-write, boundaries and allocation failure PASS");
}
