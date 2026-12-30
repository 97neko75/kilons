#include <kilons/block.h>
#include <kilons/vfs.h>
#include <kilons/ramfs.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned char disk[3][512];
static bool read_sector(void *ctx,uint64_t lba,uint8_t out[512]) {
    (void)ctx;if(lba>=3)return false;memcpy(out,disk[lba],512);return true;
}
int main(void) {
    for(unsigned i=0;i<sizeof disk;i++)((unsigned char *)disk)[i]=(unsigned char)i;
    block_init();struct block_device d={3,read_sector,0,0};assert(block_register(&d)==0);
    ramfs_init();vfs_init();
    struct vfs_info info;assert(!vfs_stat("/dev/disk0",&info));
    assert((info.mode&0170000)==0060000 && info.size==1536);
    assert(vfs_stat("/dev/disk00",&info)<0 && vfs_stat("/dev/disk1",&info)<0);
    int fd=vfs_open("/dev/disk0",VFS_READ,0);assert(fd>=0);
    unsigned char buf[700];assert(!vfs_seek(fd,400));
    assert(vfs_read(fd,buf,sizeof buf)==sizeof buf && !memcmp(buf,(unsigned char *)disk+400,sizeof buf));
    assert(!vfs_seek(fd,1536) && !vfs_read(fd,buf,1));
    assert(vfs_seek(fd,1537)<0 && !vfs_close(fd));
    assert(vfs_open("/dev/disk0",VFS_WRITE,0)<0);
    struct vfs_dirent entry;unsigned found=0;
    for(unsigned i=0;vfs_readdir("/dev",i,&entry)==1;i++)if(!strcmp(entry.name,"disk0"))found++;
    assert(found==1);
    puts("Disk device nodes, read bounds, seek, permissions and enumeration PASS");
}
