/* Cut power at every write and flush in a non-journaled volume. A dirty
 * volume must not mount normally. Offline inspection never writes media. */
#include <kilons/kilofs.h>
#include <kilons/kerrno.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define BLOCKS 128U
static uint8_t media[BLOCKS][KFS_BLOCK],snapshot[BLOCKS][KFS_BLOCK];
static struct kilofs fs,probe;
static int fail_at,operations,failed;
static int read_cb(void *ctx,uint32_t b,void *dst){
    (void)ctx;if(b>=BLOCKS)return -K_EIO;
    memcpy(dst,media[b],KFS_BLOCK);return 0;
}
static int interrupt_write(void){
    if(fail_at && ++operations==fail_at){failed=1;return 1;}
    return 0;
}
static int write_cb(void *ctx,uint32_t b,const void *src){
    (void)ctx;if(b>=BLOCKS||interrupt_write())return -K_EIO;
    memcpy(media[b],src,KFS_BLOCK);return 0;
}
static int flush_cb(void *ctx){(void)ctx;return interrupt_write()?-K_EIO:0;}
static struct kfs_device dev={NULL,BLOCKS,read_cb,write_cb,flush_cb};
static unsigned u32(const uint8_t *p){return p[0]|p[1]<<8|p[2]<<16|p[3]<<24;}
static void reset_fs(struct kilofs *p){memset(p,0,sizeof *p);}
int main(void){
    assert(kfs_format(&fs,dev)==0);
    int fd=kfs_open(&fs,"original",KFS_READ|KFS_WRITE,1,0644);assert(fd>=0);
    assert(kfs_write(&fs,fd,"before",6)==6);
    assert(kfs_close(&fs,fd)==0&&kfs_unmount(&fs)==0);
    memcpy(snapshot,media,sizeof media);
    unsigned cuts=0,dirty=0;
    for(int cut=1;cut<80;cut++){
        memcpy(media,snapshot,sizeof media);reset_fs(&fs);
        fail_at=0;operations=failed=0;
        assert(kfs_mount(&fs,dev,0)==0);
        fd=kfs_open(&fs,"new",KFS_WRITE,1,0644);assert(fd>=0);
        assert(kfs_write(&fs,fd,"after",5)==5&&kfs_close(&fs,fd)==0);
        fail_at=cut;operations=failed=0;
        int rc=kfs_unmount(&fs);
        if(!failed){assert(rc==0);break;}
        assert(rc<0);cuts++;
        fail_at=0;reset_fs(&probe);
        if(u32(media[0]+32)==KFS_STATE_DIRTY){
            dirty++;
            assert(kfs_mount(&probe,dev,1)==-K_EBUSY);
        }
        reset_fs(&probe);
        uint8_t before[sizeof media];memcpy(before,media,sizeof media);
        assert(kfs_mount_check(&probe,dev,1)==0);
        unsigned errors=0;assert(kfs_fsck(&probe,&errors)==0);
        assert(!memcmp(before,media,sizeof media));
        assert(kfs_unmount(&probe)==0);
    }
    assert(cuts>=5&&dirty>0);
    fail_at=0;
    memcpy(media,snapshot,sizeof media);reset_fs(&fs);
    assert(kfs_mount(&fs,dev,0)==0);
    assert(kfs_unmount(&fs)==0);
    /* Missing allocation bit is provably repairable. */
    unsigned root_block=u32(media[4]+128+32);
    assert(root_block>=KFS_DATA_START);
    media[2][root_block/8]&=(uint8_t)~(1U<<(root_block%8));
    reset_fs(&probe);assert(kfs_mount_check(&probe,dev,0)==0);
    unsigned errors=0;assert(kfs_fsck(&probe,&errors)==0&&errors>0);
    assert(kfs_fsck_repair(&probe,&errors)==0&&errors==0);
    assert(kfs_unmount(&probe)==0);
    /* An unknown allocated block may contain data. Refuse to free it. */
    media[2][100/8]|=(uint8_t)(1U<<(100%8));
    reset_fs(&probe);assert(kfs_mount_check(&probe,dev,0)==0);
    assert(kfs_fsck_repair(&probe,&errors)==-K_EIO&&errors);
    assert(media[2][100/8]&(1U<<(100%8)));
    printf("host_kilofs_fault_test: PASS (%u write/flush cuts, offline check, conservative repair)\n",cuts);
    return 0;
}
