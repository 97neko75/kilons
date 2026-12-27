/* Exercise the writable boot-root path against a disposable regular file.
 * This test never opens a device. The Makefile supplies a temporary copy. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <kilons/block.h>
#include <kilons/ramfs.h>
#include <kilons/vfs.h>

static bool image_read(void *ctx,uint64_t lba,uint8_t out[512])
{
    FILE *f=ctx;
    return !fseek(f,(long)(lba*512),SEEK_SET) && fread(out,1,512,f)==512;
}
static bool image_write(void *ctx,uint64_t lba,const uint8_t in[512])
{
    FILE *f=ctx;
    return !fseek(f,(long)(lba*512),SEEK_SET) && fwrite(in,1,512,f)==512;
}
static bool image_flush(void *ctx)
{
    FILE *f=ctx;
    return !fflush(f) && !fsync(fileno(f));
}
static void mount_root(FILE *f,uint64_t sectors)
{
    block_init();
    ramfs_init();
    vfs_init();
    struct block_device dev={sectors,image_read,image_write,f};
    int disk=block_register(&dev);
    assert(disk>=0 && block_set_flush(disk,image_flush,f));
    assert(vfs_mkdir("/mnt/disk")==0);
    assert(vfs_mount_kilofs_persistent("/mnt/disk",disk)==0);
    assert(vfs_use_boot_root()==0);
    vfs_set_credentials(1000,1000);
}
int main(int argc,char **argv)
{
    assert(argc==2);
    FILE *f=fopen(argv[1],"r+b");assert(f);
    assert(!fseek(f,0,SEEK_END));
    long size=ftell(f);assert(size>0 && !(size%512));
    uint64_t sectors=(uint64_t)size/512;
    mount_root(f,sectors);
    const char message[]="persistent data";
    int fd=vfs_open("/var/tmp/persist",VFS_WRITE,1);
    assert(fd>=0 && vfs_write(fd,message,sizeof message)==(int)sizeof message);
    assert(vfs_fsync(fd)==0 && vfs_close(fd)==0 && vfs_sync_all()==0);
    fd=vfs_open("/tmp/volatile",VFS_WRITE,1);
    assert(fd>=0 && vfs_write(fd,message,sizeof message)==(int)sizeof message);
    assert(vfs_close(fd)==0);
    /* A clean shutdown publishes the clean state before the next mount. */
    assert(vfs_shutdown()==0);
    /* Reinitialize all mounts to simulate reboot using the same disk. */
    mount_root(f,sectors);
    char got[sizeof message];
    fd=vfs_open("/var/tmp/persist",VFS_READ,0);
    assert(fd>=0 && vfs_read(fd,got,sizeof got)==(int)sizeof got);
    assert(!memcmp(got,message,sizeof got) && vfs_close(fd)==0);
    assert(vfs_open("/tmp/volatile",VFS_READ,0)<0);
    assert(vfs_shutdown()==0);
    fclose(f);
    puts("Writable KILOFS boot root, flush, remount and volatile /tmp PASS");
    return 0;
}
