/* Real VFS integration, backing kilofs with the existing bounded block RAM
 * device. This test never addresses a physical disk or ATA I/O port. */
#include <kilons/block.h>
#include <kilons/kilofs.h>
#include <kilons/kilofs_block.h>
#include <kilons/vfs.h>
#include <kilons/ramfs.h>
#include <kilons/kerrno.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static struct kilofs mkfs;
static unsigned char other_disk[512][512];
static bool other_read(void *ctx,uint64_t lba,uint8_t out[512]){
    (void)ctx;if(lba>=512)return false;memcpy(out,other_disk[lba],512);return true;
}
static bool other_write(void *ctx,uint64_t lba,const uint8_t in[512]){
    (void)ctx;if(lba>=512)return false;memcpy(other_disk[lba],in,512);return true;
}
static bool other_flush(void *ctx){(void)ctx;return true;}
int main(void){
    block_init();ramfs_init();vfs_init();
    int ram=block_register_test_ramdisk();assert(ram>=0);
    struct kfs_block_context ctx;
    struct kfs_device dev;
    assert(kfs_bind_block(&dev,&ctx,ram,1)==0);
    assert(kfs_format(&mkfs,dev)==0 && kfs_unmount(&mkfs)==0);
    assert(vfs_mkdir("/mnt/kfs")==0);
    assert(vfs_mount_kilofs("/mnt/kfs",ram,1)==0);
    /* Exercise the same mount-protection selftest with a nested real mount. */
    assert(vfs_selftest());
    assert(vfs_rmdir("/mnt")==-1 && vfs_unlink("/mnt")==-1);
    struct vfs_mount_info m;
    assert(vfs_mount_info(1,&m)==1 && !strcmp(m.path,"/mnt/kfs") && !m.read_only);
    struct kilons_statvfs before,after;
    assert(vfs_statvfs_from((struct vfs_base){0},"/mnt/kfs",&before)==0);
    assert(before.bsize==KFS_BLOCK && before.bfree==before.blocks && !before.flag);
    assert(vfs_statvfs_from((struct vfs_base){0},"/tmp",&after)==0);
    assert(after.bsize==4096 && after.ffree<after.files);
    assert(vfs_fstatvfs(-1,&after)<0 && vfs_errno()==K_EBADF);
    assert(vfs_mkdir("/mnt/kfs/dir")==0);
    int fd=vfs_open_mode("/mnt/kfs/dir/a",VFS_READ|VFS_WRITE,1,0600);
    assert(fd>=3);
    assert(vfs_write(fd,"abcdef",6)==6);
    assert(vfs_fstatvfs(fd,&after)==0 && after.bfree<before.bfree &&
           after.ffree<before.ffree && after.fsid==before.fsid);
    assert(vfs_statvfs_from((struct vfs_base){0},"/missing",&after)<0 &&
           vfs_errno()==K_ENOENT);
    assert(vfs_lseek(fd,-2,2)==4);
    char buf[16]={0};
    assert(vfs_read(fd,buf,2)==2 && !memcmp(buf,"ef",2));
    assert(vfs_lseek(fd,INT64_MAX,0)==INT64_MAX);
    assert(vfs_read(fd,buf,1)==0);
    assert(vfs_lseek(fd,1,1)==-K_EOVERFLOW);
    assert(vfs_lseek(fd,0,1)==INT64_MAX);
    assert(vfs_lseek(fd,0,2)==6);
    assert(vfs_fsync(fd)==0);
    assert(vfs_close(fd)==0);
    struct vfs_info stat;
    assert(vfs_stat("/mnt/kfs/dir/a",&stat)==0 && stat.size==6 && stat.mode==0600);
    assert(vfs_symlink("dir/a","/mnt/kfs/link")==0);
    assert(vfs_stat("/mnt/kfs/link",&stat)==0 && stat.size==6);
    assert(vfs_symlink("/mnt/kfs/link","/tmp/bridge")==0);
    assert(vfs_stat("/tmp/bridge",&stat)==0 && stat.size==6);
    assert(vfs_unlink("/mnt/kfs/link")==0 && vfs_unlink("/tmp/bridge")==0);
    assert(vfs_rename("/mnt/kfs/dir/a","/mnt/kfs/dir/b")==0);
    assert(vfs_stat("/mnt/kfs/dir/b",&stat)==0 && stat.size==6);
    struct vfs_dirent ent;
    assert(vfs_readdir("/mnt/kfs/dir",0,&ent)==1 && !strcmp(ent.name,"b"));
    assert(vfs_readdir("/mnt/kfs/dir",1,&ent)==0);
    struct vfs_base base={0};
    assert(vfs_mkfifo_from(base,"/mnt/kfs/pipe",0600)==0);
    assert(vfs_mksocket_from(base,"/mnt/kfs/socket",0600)==0);
    assert(vfs_stat("/mnt/kfs/pipe",&stat)==0 && (stat.mode&0170000)==0010000);
    assert(vfs_stat("/mnt/kfs/socket",&stat)==0 && (stat.mode&0170000)==0140000);
    int syncfd=vfs_open_mode("/mnt/kfs/dir/b",VFS_READ,0,0);
    assert(syncfd>=3 && vfs_fsync(syncfd)==0 && vfs_close(syncfd)==0);
    assert(vfs_sync_all()==0);
    assert(kfs_mount_check(&mkfs,dev,1)==0);
    unsigned errors=0;
    assert(kfs_fsck(&mkfs,&errors)==0 && errors==0);
    struct kfs_info ki;
    assert(kfs_stat(&mkfs,"/pipe",&ki)==0 && ki.kind==KFS_KIND_FIFO);
    assert(kfs_stat(&mkfs,"/socket",&ki)==0 && ki.kind==KFS_KIND_SOCKET);
    assert(kfs_unmount(&mkfs)==0);
    assert(vfs_unlink("/mnt/kfs/pipe")==0 && vfs_unlink("/mnt/kfs/socket")==0);
    assert(vfs_unlink("/mnt/kfs/dir/b")==0);
    assert(vfs_rmdir("/mnt/kfs/dir")==0);
    assert(vfs_rmdir("/mnt/kfs")==-1); /* mounted root cannot be removed */
    struct block_device other={512,other_read,other_write,0};
    int other_id=block_register(&other);assert(other_id>=0);
    assert(block_set_flush(other_id,other_flush,0));
    struct kfs_block_context other_ctx;struct kfs_device other_dev;
    assert(kfs_bind_block(&other_dev,&other_ctx,other_id,1)==0);
    assert(kfs_format(&mkfs,other_dev)==0);
    int f=kfs_open(&mkfs,"/sample",VFS_READ|VFS_WRITE,1,0644);
    assert(f>=0 && kfs_write(&mkfs,f,"other",5)==5 && kfs_close(&mkfs,f)==0);
    assert(kfs_unmount(&mkfs)==0);
    assert(vfs_mkdir("/mnt/other")==0 && vfs_mkdir("/mnt/duplicate")==0);
    assert(vfs_mount_kilofs_extra("/mnt/other",other_id)==0);
    assert(vfs_mount_kilofs_extra("/mnt/duplicate",other_id)<0 && vfs_errno()==K_EBUSY);
    f=vfs_open("/mnt/other/sample",VFS_READ,0);assert(f>=3);
    memset(buf,0,sizeof buf);assert(vfs_read(f,buf,5)==5 && !strcmp(buf,"other"));
    assert(vfs_umount("/mnt/other")<0 && vfs_errno()==K_EBUSY);
    assert(vfs_close(f)==0);
    assert(vfs_open("/mnt/other/sample",VFS_WRITE,0)<0 && vfs_errno()==K_EROFS);
    assert(vfs_umount("/mnt/other")==0);
    assert(vfs_mount_kilofs_extra("/mnt/other",other_id)==0);
    assert(vfs_umount("/mnt/other")==0);
    puts("host_vfs_kilofs_test: PASS (independent read-only mounts and busy checks)");return 0;
}
