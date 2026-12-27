/* Durable-media simulation: writes become persistent only on flush.
 * No host disks are opened. */
#include <kilons/kilofs.h>
#include <kilons/kerrno.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define BLOCKS (2U*KFS_GROUP_BLOCKS)
static uint8_t live[BLOCKS][KFS_BLOCK],stable[BLOCKS][KFS_BLOCK];
static uint8_t initial[BLOCKS][KFS_BLOCK];
static struct kilofs fs,check;
static unsigned operation,cut;
static int stopped;
static int fail(void){
    if(stopped)return 1;
    if(cut && ++operation==cut){stopped=1;return 1;}
    return 0;
}
static int read_block(void *ctx,uint32_t b,void *out){
    (void)ctx;if(b>=BLOCKS)return -K_EIO;
    memcpy(out,live[b],KFS_BLOCK);return 0;
}
static int write_block(void *ctx,uint32_t b,const void *data){
    (void)ctx;if(b>=BLOCKS||fail())return -K_EIO;
    memcpy(live[b],data,KFS_BLOCK);return 0;
}
static int flush(void *ctx){
    (void)ctx;if(fail())return -K_EIO;
    memcpy(stable,live,sizeof stable);return 0;
}
static struct kfs_device dev={NULL,BLOCKS,read_block,write_block,flush};
static void reset(void){
    memcpy(live,initial,sizeof live);memcpy(stable,initial,sizeof stable);
    memset(&fs,0,sizeof fs);memset(&check,0,sizeof check);
    cut=operation=0;stopped=0;
}
int main(void){
    assert(kfs_format(&fs,dev)==0 && kfs_unmount(&fs)==0);
    memcpy(initial,stable,sizeof initial);
    reset();
    assert(kfs_mount(&fs,dev,0)==0);
    char path[32];
    for(unsigned i=0;i<KFS_GROUP_INODES+4;i++){
        snprintf(path,sizeof path,"f%03u",i);
        int fd=kfs_open(&fs,path,KFS_WRITE,1,0600);
        assert(fd>=0 && kfs_close(&fs,fd)==0);
    }
    /* Once group 0 fills, children and data should stay near their parent. */
    struct kfs_info dir_info,file_info;
    assert(kfs_mkdir(&fs,"sub",0755)==0);
    assert(kfs_stat(&fs,"sub",&dir_info)==0);
    assert(dir_info.ino/KFS_GROUP_INODES==1);
    int near_fd=kfs_open(&fs,"sub/file",KFS_WRITE,1,0600);
    static uint8_t two_blocks[2*KFS_BLOCK];
    assert(near_fd>=0 && kfs_write(&fs,near_fd,two_blocks,sizeof two_blocks)==(int)sizeof two_blocks);
    assert(kfs_close(&fs,near_fd)==0 && kfs_stat(&fs,"sub/file",&file_info)==0);
    assert(file_info.ino/KFS_GROUP_INODES==dir_info.ino/KFS_GROUP_INODES);
    unsigned errors=0;
    assert(kfs_fsck(&fs,&errors)==0 && errors==0);
    assert(kfs_unmount(&fs)==0);
    uint32_t inode_block=(file_info.ino/KFS_GROUP_INODES)*KFS_GROUP_BLOCKS+
                         4+(file_info.ino%KFS_GROUP_INODES)/32;
    unsigned inode_offset=(file_info.ino%32)*128+32;
    const uint8_t *p=live[inode_block]+inode_offset;
    uint32_t first=(uint32_t)p[0]|(uint32_t)p[1]<<8|
                   (uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
    uint32_t second=(uint32_t)p[4]|(uint32_t)p[5]<<8|
                    (uint32_t)p[6]<<16|(uint32_t)p[7]<<24;
    assert(first/KFS_GROUP_BLOCKS==1 && second==first+1);
    memset(&fs,0,sizeof fs);
    assert(kfs_mount(&fs,dev,1)==0);
    struct kfs_info info;
    assert(kfs_stat(&fs,"f131",&info)==0 && info.ino>=KFS_GROUP_INODES);
    assert(kfs_unmount(&fs)==0);

    /* Remove the only directory entry for a file on a clean image.
     * Offline repair must preserve its bytes under lost+found. */
    reset();
    assert(kfs_mount(&fs,dev,0)==0);
    int fd=kfs_open(&fs,"orphan",KFS_WRITE,1,0600);
    assert(fd>=0 && kfs_write(&fs,fd,"preserved",9)==9 && kfs_close(&fs,fd)==0);
    assert(kfs_unmount(&fs)==0);
    /* Root inode 1, first direct pointer at offset 32. */
    uint32_t root_data=(uint32_t)live[4][128+32]|
                       (uint32_t)live[4][128+33]<<8|
                       (uint32_t)live[4][128+34]<<16|
                       (uint32_t)live[4][128+35]<<24;
    assert(root_data>=KFS_GROUP_META && root_data<BLOCKS);
    memset(live[root_data],0,128);assert(flush(NULL)==0);
    memset(&check,0,sizeof check);
    assert(kfs_mount_check(&check,dev,0)==0);
    assert(kfs_fsck(&check,&errors)==0 && errors>0);
    assert(kfs_fsck_repair(&check,&errors)==0 && errors==0);
    assert(kfs_unmount(&check)==0);
    memset(&fs,0,sizeof fs);
    assert(kfs_mount(&fs,dev,1)==0);
    fd=kfs_open(&fs,"lost+found/inode-2",KFS_READ,0,0);
    char recovered[9];assert(fd>=0 && kfs_read(&fs,fd,recovered,9)==9);
    assert(!memcmp(recovered,"preserved",9) && kfs_close(&fs,fd)==0);
    assert(kfs_unmount(&fs)==0);

    /* The root has one implicit reference. Repair its link count too. */
    reset();
    live[4][128+12]=7;assert(flush(NULL)==0);
    memset(&check,0,sizeof check);
    assert(kfs_mount_check(&check,dev,0)==0);
    assert(kfs_fsck(&check,&errors)==0 && errors>0);
    assert(kfs_fsck_repair(&check,&errors)==0 && errors==0);
    assert(kfs_unmount(&check)==0 && live[4][128+12]==1);

    /* Distinct inodes with the same name are structurally ambiguous.
     * A repair must refuse to choose one. */
    reset();
    assert(kfs_mount(&fs,dev,0)==0);
    int one=kfs_open(&fs,"aa",KFS_WRITE,1,0600);
    assert(one>=0 && kfs_close(&fs,one)==0);
    int two=kfs_open(&fs,"bb",KFS_WRITE,1,0600);
    assert(two>=0 && kfs_close(&fs,two)==0 && kfs_unmount(&fs)==0);
    root_data=(uint32_t)live[4][128+32]|
              (uint32_t)live[4][128+33]<<8|
              (uint32_t)live[4][128+34]<<16|
              (uint32_t)live[4][128+35]<<24;
    live[root_data][128+6]='a';live[root_data][128+7]='a';
    assert(flush(NULL)==0);
    memset(&check,0,sizeof check);
    assert(kfs_mount_check(&check,dev,0)==0);
    assert(kfs_fsck(&check,&errors)==0 && errors>0);
    assert(kfs_fsck_repair(&check,&errors)==-K_EIO);

    /* Every interruption of mount, modification and unmount either leaves
     * the old clean image or prevents normal mounting. */
    unsigned cuts=0,mismatched=0;
    for(unsigned n=1;n<100;n++){
        reset();cut=n;
        int rc=kfs_mount(&fs,dev,0);
        if(rc==0){
            int fd=kfs_open(&fs,"data",KFS_WRITE,1,0644);
            if(fd>=0){
                rc=kfs_write(&fs,fd,"hello",5);
                if(rc>=0)rc=kfs_close(&fs,fd);
                if(rc>=0)rc=kfs_unmount(&fs);
            }else rc=fd;
        }
        if(!stopped){assert(rc==0);break;}
        cuts++;
        memcpy(live,stable,sizeof live);
        cut=0;stopped=0;memset(&check,0,sizeof check);
        unsigned primary=live[0][32],backup=live[KFS_GROUP_BLOCKS][32];
        if(primary!=backup)mismatched++;
        rc=kfs_mount(&check,dev,1);
        if(primary!=KFS_STATE_CLEAN||backup!=KFS_STATE_CLEAN)assert(rc<0);
        else {assert(rc==0);assert(kfs_unmount(&check)==0);}
        memset(&check,0,sizeof check);
        assert(kfs_mount_check(&check,dev,1)==0);
        assert(kfs_fsck(&check,&errors)==0);
        assert(kfs_unmount(&check)==0);
    }
    assert(cuts>=10 && mismatched>=2);
    printf("KILOFS groups, durable barriers and %u power cuts PASS\n",cuts);
    return 0;
}
