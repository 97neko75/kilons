/* Run the installed-root boot path against a disposable copy of the actual
 * GPT image. Each child starts with fresh kernel filesystem state. */
#define _POSIX_C_SOURCE 200809L
#include <kilons/block.h>
#include <kilons/kerrno.h>
#include <kilons/ramfs.h>
#include <kilons/vfs.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static bool read_sector(void *ctx,uint64_t lba,uint8_t data[512]) {
    int fd=*(int *)ctx;
    return pread(fd,data,512,(off_t)(lba*512))==512;
}
static bool write_sector(void *ctx,uint64_t lba,const uint8_t data[512]) {
    int fd=*(int *)ctx;
    return pwrite(fd,data,512,(off_t)(lba*512))==512;
}
static bool flush_disk(void *ctx) {return fsync(*(int *)ctx)==0;}

static void boot(int fd,uint64_t sectors,const uint8_t uuid[16],unsigned phase) {
    block_init();ramfs_init();vfs_init();
    struct block_device disk={sectors,read_sector,phase==2?NULL:write_sector,&fd};
    int whole=block_register(&disk);assert(whole>=0);
    if(phase!=2)assert(block_set_flush(whole,flush_disk,&fd));
    assert(block_scan_partitions(whole)==3);
    int root=block_find_partition_uuid(uuid);assert(root>=0);
    assert(vfs_mkdir("/mnt/disk")==0);
    int recovered=-1;
    assert(vfs_mount_kilofs_boot("/mnt/disk",root,&recovered)==0);
    assert(recovered==(phase==0?0:phase==1?1:2));
    assert(vfs_use_boot_root()==0);
    if(!phase) {
        int out=vfs_open("/var/tmp/restart-check",VFS_WRITE,1);assert(out>=3);
        assert(vfs_write(out,"persisted",9)==9 && vfs_close(out)==0);
        assert(vfs_sync_all()==0);
        /* Simulate a reset without the clean-unmount step. */
        _exit(0);
    }
    int in=vfs_open("/var/tmp/restart-check",VFS_READ,0);assert(in>=3);
    char text[9];assert(vfs_read(in,text,sizeof text)==9 && !memcmp(text,"persisted",9));
    assert(vfs_close(in)==0);
    if(phase==2)assert(vfs_open("/var/tmp/restart-check",VFS_WRITE,0)<0 && vfs_errno()==K_EROFS);
    assert(vfs_shutdown()==0);
    _exit(0);
}

int main(int argc,char **argv) {
    assert(argc==2);
    FILE *source=fopen(argv[1],"rb"),*copy=tmpfile();assert(source && copy);
    unsigned char buffer[65536];size_t n;
    while((n=fread(buffer,1,sizeof buffer,source))!=0)assert(fwrite(buffer,1,n,copy)==n);
    assert(!ferror(source) && !fflush(copy));fclose(source);
    int fd=fileno(copy);struct stat st;assert(!fstat(fd,&st) && st.st_size>0 && st.st_size%512==0);
    uint8_t uuid[16];
    /* Third GPT entry, unique partition GUID. */
    assert(pread(fd,uuid,16,2*512+2*128+16)==16);
    for(unsigned phase=0;phase<3;phase++) {
        pid_t pid=fork();assert(pid>=0);
        if(!pid)boot(fd,(uint64_t)st.st_size/512,uuid,phase);
        int status;assert(waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0);
    }
    fclose(copy);
    puts("Installed GPT root: write, unclean restart, recovery and read-only boot PASS");
    return 0;
}
