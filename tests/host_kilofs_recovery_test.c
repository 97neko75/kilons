/* Exercise the installed-root recovery path using the production KILOFS code. */
#include <kilons/kilofs.h>
#include <kilons/kerrno.h>
#include <kilons/block.h>
#include <kilons/ramfs.h>
#include <kilons/vfs.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define BLOCKS 2048U
static uint8_t media[BLOCKS][KFS_BLOCK],saved[BLOCKS][KFS_BLOCK];
static struct kilofs fs;
static unsigned operations,fail_at,failed,writes;
static int read_block(void *ctx,uint32_t n,void *out) {
    (void)ctx;if(n>=BLOCKS)return -K_EIO;
    memcpy(out,media[n],KFS_BLOCK);return 0;
}
static int fail_operation(void) {
    operations++;
    if(fail_at && operations==fail_at){failed=1;return 1;}return 0;
}
static int write_block(void *ctx,uint32_t n,const void *in) {
    (void)ctx;if(n>=BLOCKS || fail_operation())return -K_EIO;
    writes++;memcpy(media[n],in,KFS_BLOCK);return 0;
}
static int flush(void *ctx) {(void)ctx;return fail_operation()?-K_EIO:0;}
static struct kfs_device dev={NULL,BLOCKS,read_block,write_block,flush};
static void forget(void){memset(&fs,0,sizeof fs);}
static void check_file(void) {
    int fd=kfs_open(&fs,"saved",KFS_READ,0,0);assert(fd>=0);
    char text[8]={0};assert(kfs_read(&fs,fd,text,6)==6 && !memcmp(text,"before",6));
    assert(!kfs_close(&fs,fd));
}
static bool read_sector(void *ctx,uint64_t sector,uint8_t out[512]) {
    (void)ctx;if(sector>=BLOCKS*8U)return false;
    memcpy(out,(const uint8_t *)media+sector*512U,512);return true;
}
static void check_readonly_boot(void) {
    block_init();ramfs_init();vfs_init();
    struct block_device disk={BLOCKS*8U,read_sector,NULL,NULL};
    int id=block_register(&disk);assert(id>=0);
    assert(!vfs_mkdir("/mnt/disk"));
    int mode=0;
    assert(!vfs_mount_kilofs_boot("/mnt/disk",id,&mode) && mode==2);
    struct vfs_mount_info info;int found=0;
    for(unsigned i=0;vfs_mount_info(i,&info)==1;i++)
        if(!strcmp(info.path,"/mnt/disk")){assert(info.read_only);found=1;}
    assert(found);
    int fd=vfs_open("/mnt/disk/saved",VFS_READ,0);assert(fd>=3);
    char text[6];assert(vfs_read(fd,text,6)==6 && !memcmp(text,"before",6));
    assert(!vfs_close(fd));
    assert(vfs_open("/mnt/disk/saved",VFS_WRITE,0)<0);
}
int main(void) {
    assert(!kfs_format(&fs,dev));
    int fd=kfs_open(&fs,"saved",KFS_WRITE,1,0644);assert(fd>=0);
    assert(kfs_write(&fs,fd,"before",6)==6 && !kfs_close(&fs,fd));
    assert(!kfs_unmount(&fs));
    int recovered=99;
    assert(!kfs_mount_recover(&fs,dev,&recovered) && recovered==0);
    assert(!kfs_sync(&fs));forget(); /* power lost while mounted */
    memcpy(saved,media,sizeof media);
    check_readonly_boot(); /* A coherent dirty volume stays dirty on read-only media. */
    assert(media[0][32]==KFS_STATE_DIRTY);
    assert(kfs_mount(&fs,dev,1)==-K_EBUSY);forget();
    assert(!kfs_mount_recover(&fs,dev,&recovered) && recovered==1);
    check_file();assert(!kfs_unmount(&fs));
    /* Mixed clean/dirty copies after an interrupted clean-state transition. */
    memcpy(media,saved,sizeof media);media[KFS_GROUP_BLOCKS][32]=KFS_STATE_CLEAN;
    forget();assert(!kfs_mount_recover(&fs,dev,&recovered) && recovered==1);
    check_file();assert(!kfs_unmount(&fs));
    /* Repair a missing allocation bit for a reachable root directory block. */
    memcpy(media,saved,sizeof media);
    unsigned root_block=media[4][160]|media[4][161]<<8|media[4][162]<<16|media[4][163]<<24;
    assert(root_block>=KFS_DATA_START && root_block<KFS_GROUP_BLOCKS);
    media[2][root_block/8]&=(uint8_t)~(1U<<(root_block%8));
    forget();assert(!kfs_mount_recover(&fs,dev,&recovered) && recovered==1);
    check_file();assert(!kfs_unmount(&fs));
    /* An unexplained allocated block is never freed automatically. */
    memcpy(media,saved,sizeof media);media[2][100/8]|=1U<<(100%8);
    forget();writes=0;
    assert(kfs_mount_recover(&fs,dev,&recovered)==-K_EIO && writes==0);
    assert(media[2][100/8]&(1U<<(100%8)));
    /* Fail each write/flush in the recovery path and retry from disk state. */
    unsigned cuts=0;
    for(unsigned cut=1;cut<64;cut++) {
        memcpy(media,saved,sizeof media);forget();
        operations=failed=writes=0;fail_at=cut;recovered=0;
        int rc=kfs_mount_recover(&fs,dev,&recovered);
        fail_at=0;
        if(!failed){assert(!rc && recovered);assert(!kfs_unmount(&fs));break;}
        assert(rc<0 && !recovered);cuts++;
        forget();assert(!kfs_mount_recover(&fs,dev,&recovered));
        check_file();assert(!kfs_unmount(&fs));
    }
    assert(cuts>=4);
    printf("KILOFS boot recovery PASS (%u write/flush failure points)\n",cuts);
    return 0;
}
