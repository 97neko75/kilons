#define _POSIX_C_SOURCE 200809L
#include "../system/install/image.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct test_io {int src,dst; unsigned writes,syncs,fail_write,fail_sync,corrupt,ordered;};
static struct ki_workspace w;
static int read_at(void *ctx,int dest,uint64_t off,void *buf,size_t n) {
    struct test_io *t=ctx;
    assert(!(off%512) && !(n%512));
    ssize_t got=pread(dest?t->dst:t->src,buf,n,(off_t)off);
    if(dest && t->corrupt && got>0)((unsigned char *)buf)[0]^=1;
    return got==(ssize_t)n?0:-1;
}
static int write_at(void *ctx,uint64_t off,const void *buf,size_t n) {
    struct test_io *t=ctx;
    assert(!(off%512) && !(n%512) && n<=4096);
    if(++t->writes==t->fail_write)return -1;
    /* Data must be written before the primary header or MBR. */
    if(t->ordered && t->writes==1)assert(off==KILONS_INSTALL_MARKER_LBA*512ULL);
    if(t->ordered && t->writes==2)assert(off==2048ULL*512);
    ssize_t got=pwrite(t->dst,buf,n,(off_t)off);
    return got==(ssize_t)n?0:-1;
}
static int sync_at(void *ctx) {
    struct test_io *t=ctx;
    return ++t->syncs==t->fail_sync?-1:0;
}
int main(int argc,char **argv) {
    if(argc!=5 && argc!=6)return 2;
    struct test_io t={.src=open(argv[1],O_RDONLY),.dst=open(argv[2],O_RDWR)};
    assert(t.src>=0 && t.dst>=0);
    uint64_t src=strtoull(argv[3],0,10),dst=strtoull(argv[4],0,10);
    struct ki_io io={&t,read_at,write_at,sync_at,0};
    unsigned char uuid[16]={0x42,0x11,0x22,0x33,0x44,0x55,0x66,0x47,
                            0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    if(argc==6) {
        if(!strcmp(argv[5],"--copy")) {
            assert(ki_install(&io,&w,src,dst,uuid)==KI_OK);
            close(t.src);close(t.dst);return 0;
        }
        int valid=!strcmp(argv[5],"--validate");
        assert(valid || !strcmp(argv[5],"--reject"));
        assert((ki_validate(&io,&w,src,dst)==KI_OK)==valid && !t.writes);
        close(t.src);close(t.dst);return 0;
    }
    assert(ki_validate(&io,&w,src,src-1)==KI_SMALL && !t.writes);
    assert(ki_validate(&io,&w,src,dst)==KI_OK && !t.writes);
    unsigned char invalid[16]={0};
    assert(ki_install(&io,&w,src,dst,invalid)==KI_INVALID && !t.writes);
    for(unsigned i=1;i<=3;i++) {
        invalid[15]=(unsigned char)i;
        assert(ki_install(&io,&w,src,dst,invalid)==KI_INVALID && !t.writes);
    }
    t.fail_write=1;
    assert(ki_install(&io,&w,src,dst,uuid)==KI_WRITE && t.writes==1);
    t=(struct test_io){.src=t.src,.dst=t.dst,.corrupt=1};
    assert(ki_install(&io,&w,src,dst,uuid)==KI_VERIFY && t.writes==1);
    t=(struct test_io){.src=t.src,.dst=t.dst,.fail_sync=1};
    assert(ki_install(&io,&w,src,dst,uuid)==KI_SYNC && t.syncs==1);
    /* Fail after the marker, after data, and after backup GPT publication.
     * The durable marker must remain available for an explicit recovery. */
    for(unsigned stage=0;stage<3;stage++) {
        t=(struct test_io){.src=t.src,.dst=t.dst,.ordered=1,
            .fail_write=stage==0?2:0,.fail_sync=stage?stage+1:0};
        assert(ki_install(&io,&w,src,dst,uuid)==(stage?KI_SYNC:KI_WRITE));
        unsigned char marker[512];
        assert(pread(t.dst,marker,sizeof marker,KILONS_INSTALL_MARKER_LBA*512)==512);
        assert(!memcmp(marker,KILONS_INSTALL_MARKER_MAGIC,8));
    }
    t=(struct test_io){.src=t.src,.dst=t.dst,.fail_sync=1};
    assert(ki_abort(&io,&w,dst)==KI_SYNC);
    unsigned char marker[512];
    assert(pread(t.dst,marker,sizeof marker,KILONS_INSTALL_MARKER_LBA*512)==512);
    assert(!memcmp(marker,KILONS_INSTALL_MARKER_MAGIC,8));
    t=(struct test_io){.src=t.src,.dst=t.dst};
    assert(ki_abort(&io,&w,dst)==KI_OK && t.syncs==2);
    assert(pread(t.dst,marker,sizeof marker,KILONS_INSTALL_MARKER_LBA*512)==512);
    for(unsigned i=0;i<sizeof marker;i++)assert(!marker[i]);
    t=(struct test_io){.src=t.src,.dst=t.dst,.ordered=1};
    assert(ki_install(&io,&w,src,dst,uuid)==KI_OK && t.syncs==5);
    close(t.src);close(t.dst);
    return 0;
}
