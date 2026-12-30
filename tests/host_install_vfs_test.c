#include <kilons/block.h>
#include <kilons/vfs.h>
#include <kilons/ramfs.h>
#include <kilons/kerrno.h>
#include <kilons/kilofs_block.h>
#include "../include/install_marker.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define SECTORS 4096
static unsigned char disk[SECTORS][512];
static unsigned flushes;
static struct kilofs fs;
static int bad_read, bad_flush;
static bool rd(void *ctx,uint64_t lba,uint8_t out[512]) {
    (void)ctx;
    if(lba>=SECTORS || (bad_read && lba==100))return false;
    memcpy(out,disk[lba],512);return true;
}
static bool wr(void *ctx,uint64_t lba,const uint8_t in[512]) {
    (void)ctx;if(lba>=SECTORS)return false;
    memcpy(disk[lba],in,512);return true;
}
static bool flush(void *ctx) {(void)ctx;flushes++;return !bad_flush;}
static void put64(unsigned char *p,uint64_t v) {
    for(unsigned i=0;i<8;i++)p[i]=(unsigned char)(v>>(8*i));
}
int main(void) {
    block_init();
    struct block_device rw={SECTORS,rd,wr,0},ro={SECTORS,rd,0,0};
    assert(block_register(&rw)==0);
    assert(!block_mark_installable(0)); /* no flush */
    assert(block_set_flush(0,flush,0) && block_mark_installable(0));
    assert(!block_mark_install_source(0));
    assert(block_register(&ro)==1 && block_mark_install_source(1));
    assert(!block_mark_installable(1));
    ramfs_init();vfs_init();
    assert(vfs_open("/dev/disk1",VFS_WRITE,0)<0);
    vfs_set_credentials(1000,1000);
    assert(vfs_open("/dev/disk0",VFS_READ|VFS_WRITE,0)<0);
    vfs_set_credentials(0,0);
    int fd=vfs_open("/dev/disk0",VFS_READ|VFS_WRITE,0);
    int second=vfs_open("/dev/disk0",VFS_READ|VFS_WRITE,0);
    assert(fd>=0 && second>=0);
    unsigned char buf[512];memset(buf,0x5a,sizeof buf);
    assert(vfs_write(fd,buf,sizeof buf)<0 && !disk[0][0]);
    assert(vfs_install_claim(fd,1)==-K_EACCES);
    bad_read=1;assert(vfs_install_claim(fd,0)==-K_EIO);bad_read=0;
    disk[SECTORS-1][0]=1;assert(vfs_install_claim(fd,0)==-K_EEXIST);
    disk[SECTORS-1][0]=0;disk[0][0]=1;
    assert(vfs_install_claim(fd,0)==-K_EEXIST);disk[0][0]=0;
    /* An explicit overwrite claim permits existing data, but never a second
     * simultaneous claim, a source device, or an invalid mode. */
    disk[0][0]=0x55;
    assert(vfs_install_claim(fd,3)==-K_EINVAL);
    assert(!vfs_install_claim(fd,2) && disk[0][0]==0x55);
    assert(vfs_install_claim(second,2)==-K_EBUSY);
    assert(!vfs_close(fd));disk[0][0]=0;
    fd=vfs_open("/dev/disk0",VFS_READ|VFS_WRITE,0);assert(fd>=0);
    assert(!vfs_install_claim(fd,0));
    assert(vfs_install_claim(second,0)==-K_EBUSY);
    assert(vfs_write(second,buf,sizeof buf)<0);
    assert(vfs_write(fd,buf,1)<0 && !disk[0][0]);
    assert(!vfs_seek(fd,1) && vfs_write(fd,buf,512)<0);
    assert(!vfs_seek(fd,512) && vfs_write(fd,buf,512)==512 && disk[1][0]==0x5a);
    bad_flush=1;assert(vfs_fsync(fd)<0);bad_flush=0;
    assert(!vfs_fsync(fd) && flushes==2);
    assert(!vfs_close(fd));
    assert(vfs_install_claim(second,0)==-K_EEXIST);
    memset(disk,0,sizeof disk);
    memcpy(disk[KILONS_INSTALL_MARKER_LBA],KILONS_INSTALL_MARKER_MAGIC,8);
    put64(disk[KILONS_INSTALL_MARKER_LBA]+8,SECTORS-1);
    put64(disk[KILONS_INSTALL_MARKER_LBA]+16,~(uint64_t)(SECTORS-1));
    assert(vfs_install_claim(second,1)==-K_EACCES);
    put64(disk[KILONS_INSTALL_MARKER_LBA]+8,SECTORS);
    put64(disk[KILONS_INSTALL_MARKER_LBA]+16,~(uint64_t)SECTORS);
    assert(!vfs_install_claim(second,1));
    assert(!vfs_retain(second) && !vfs_close(second));
    fd=vfs_open("/dev/disk0",VFS_READ|VFS_WRITE,0);
    assert(fd>=0 && vfs_install_claim(fd,1)==-K_EBUSY);
    assert(!vfs_close(second) && !vfs_install_claim(fd,1));
    assert(!vfs_close(fd));
    /* Protect both a mounted whole disk and a mounted partition's parent. */
    memset(disk,0,sizeof disk);
    struct kfs_block_context ctx;struct kfs_device dev;
    assert(!kfs_bind_block(&dev,&ctx,0,1));
    assert(!kfs_format(&fs,dev) && !kfs_unmount(&fs));
    assert(!vfs_mkdir("/mnt/kfs") && !vfs_mount_kilofs("/mnt/kfs",0,0));
    fd=vfs_open("/dev/disk0",VFS_READ|VFS_WRITE,0);
    assert(fd>=0 && vfs_install_claim(fd,2)==-K_EBUSY);
    assert(vfs_install_claim(fd,0)==-K_EBUSY && vfs_install_claim(fd,1)==-K_EBUSY);
    assert(!vfs_close(fd) && !vfs_shutdown());
    memset(disk,0,sizeof disk);
    disk[0][510]=0x55;disk[0][511]=0xaa;
    disk[0][446+4]=0x83;
    disk[0][446+8]=64; /* start LBA */
    disk[0][446+12]=0;disk[0][446+13]=4; /* 1024 sectors */
    int part=block_register_mbr_partition(0,0);assert(part>=0);
    assert(!kfs_bind_block(&dev,&ctx,part,1));
    assert(!kfs_format(&fs,dev) && !kfs_unmount(&fs));
    ramfs_init();vfs_init();
    assert(!vfs_mkdir("/mnt/kfs") && !vfs_mount_kilofs("/mnt/kfs",part,0));
    fd=vfs_open("/dev/disk0",VFS_READ|VFS_WRITE,0);
    assert(fd>=0 && vfs_install_claim(fd,2)==-K_EBUSY);
    assert(!vfs_close(fd) && !vfs_shutdown());
    ramfs_init();vfs_init();
    fd=vfs_open("/dev/disk0",VFS_READ|VFS_WRITE,0);
    assert(fd>=3 && !vfs_install_claim(fd,2));
    assert(!vfs_mkdir("/mnt/kfs") && vfs_mount_kilofs("/mnt/kfs",part,0)<0);
    assert(vfs_errno()==K_EBUSY && !vfs_close(fd));
    assert(!vfs_mount_kilofs("/mnt/kfs",part,0) && !vfs_shutdown());
    puts("Installer disk capabilities, permissions, exclusive claim, alignment, flush and recovery PASS");
    return 0;
}
