#include <kilons/kilofs.h>
#include <kilons/kerrno.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define BLOCKS 2304U
static unsigned char media[BLOCKS][KFS_BLOCK];
static struct kilofs fs;
static int read_block(void *ctx,uint32_t n,void *out) {
    (void)ctx;if(n>=BLOCKS)return -K_EIO;
    memcpy(out,media[n],KFS_BLOCK);return 0;
}
static int write_block(void *ctx,uint32_t n,const void *in) {
    (void)ctx;if(n>=BLOCKS)return -K_EIO;
    memcpy(media[n],in,KFS_BLOCK);return 0;
}
static int flush(void *ctx) {(void)ctx;return 0;}
int main(void) {
    struct kfs_device dev={0,128,read_block,write_block,flush};
    unsigned char pattern[KFS_BLOCK],readback[KFS_BLOCK];
    for(unsigned i=0;i<KFS_BLOCK;i++)pattern[i]=(unsigned char)(i*17+3);
    assert(kfs_format(&fs,dev)==0);
    int fd=kfs_open(&fs,"before",KFS_READ|KFS_WRITE,1,0644);
    assert(fd>=0 && kfs_write(&fs,fd,pattern,sizeof pattern)==sizeof pattern);
    assert(kfs_grow(&fs,2048)==-K_EBUSY);
    assert(kfs_close(&fs,fd)==0 && kfs_grow(&fs,2048)==0);
    unsigned errors=1;
    assert(kfs_fsck(&fs,&errors)==0 && !errors);
    assert(kfs_unmount(&fs)==0);
    dev.total_blocks=2048;
    assert(kfs_mount(&fs,dev,0)==0);
    fd=kfs_open(&fs,"before",KFS_READ,0,0);
    assert(fd>=0 && kfs_read(&fs,fd,readback,sizeof readback)==sizeof readback);
    assert(!memcmp(pattern,readback,sizeof pattern) && kfs_close(&fs,fd)==0);
    fd=kfs_open(&fs,"after",KFS_WRITE,1,0644);assert(fd>=0);
    for(unsigned i=0;i<1100;i++)assert(kfs_write(&fs,fd,pattern,sizeof pattern)==sizeof pattern);
    assert(kfs_close(&fs,fd)==0 && kfs_unmount(&fs)==0);
    assert(kfs_mount(&fs,dev,0)==0 && kfs_grow(&fs,2304)==0);
    assert(kfs_unmount(&fs)==0);
    dev.total_blocks=2304;
    assert(kfs_mount(&fs,dev,1)==0);
    fd=kfs_open(&fs,"after",KFS_READ,0,0);assert(fd>=0);
    for(unsigned i=0;i<1100;i++) {
        assert(kfs_read(&fs,fd,readback,sizeof readback)==sizeof readback);
        assert(!memcmp(pattern,readback,sizeof pattern));
    }
    assert(kfs_close(&fs,fd)==0 && kfs_fsck(&fs,&errors)==0 && !errors);
    assert(kfs_unmount(&fs)==0);
    puts("KILOFS growth, busy handles, cross-group data and remount PASS");
    return 0;
}
