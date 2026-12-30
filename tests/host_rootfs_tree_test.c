#define _POSIX_C_SOURCE 200809L
#include "../tools/kilofs_image.h"
#include <kilons/kerrno.h>
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static struct kilofs fs;
int main(int argc,char **argv) {
    assert(argc==2);
    int fd=open(argv[1],O_RDONLY);
    assert(fd>=0);
    struct stat st;
    assert(fstat(fd,&st)==0);
    struct kfs_host_image host={fd};
    struct kfs_device dev={&host,(uint32_t)(st.st_size/KFS_BLOCK),kfs_host_read,NULL,kfs_host_flush};
    assert(kfs_mount_check(&fs,dev,1)==0);
    struct kfs_info info;
    assert(kfs_stat(&fs,"/usr/bin/tool",&info)==0 && info.kind==KFS_KIND_FILE && info.mode==0751 && info.size==7);
    int h=kfs_open(&fs,"/usr/bin/tool",KFS_READ,0,0);
    char data[8]={0};
    assert(h>=0 && kfs_read(&fs,h,data,7)==7 && !strcmp(data,"payload"));
    assert(kfs_close(&fs,h)==0);
    assert(kfs_stat(&fs,"/usr/share/empty",&info)==0 && info.size==0 && info.mode==0640);
    assert(kfs_stat(&fs,"/usr/bin/link",&info)==0 && info.kind==KFS_KIND_SYMLINK);
    memset(data,0,sizeof data);
    assert(kfs_readlink(&fs,"/usr/bin/link",data,sizeof data)==4 && !strcmp(data,"tool"));
    unsigned errors=1;
    assert(kfs_fsck(&fs,&errors)==0 && errors==0);
    assert(kfs_unmount(&fs)==0);
    close(fd);
    puts("KILOFS staged tree data, permissions and symlinks PASS");
    return 0;
}
