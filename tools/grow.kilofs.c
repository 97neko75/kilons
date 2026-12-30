#define _POSIX_C_SOURCE 200809L
#include "kilofs_image.h"
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <string.h>
static struct kilofs fs;
/* Grow a new copy. The input is never opened for writing. */
int main(int argc,char **argv) {
    if(argc!=4){fprintf(stderr,"usage: %s SOURCE NEW_IMAGE BLOCKS\n",argv[0]);return 2;}
    char *end;errno=0;unsigned long blocks=strtoul(argv[3],&end,10);
    if(errno || !*argv[3] || *end || blocks>KFS_MAX_BLOCKS){fprintf(stderr,"invalid block count\n");return 2;}
    int src=open(argv[1],O_RDONLY|O_NOFOLLOW|O_NONBLOCK),dst=-1,rc=1;
    struct stat st;
    if(src<0){perror("open source");return 2;}
    if(fstat(src,&st)<0 || !S_ISREG(st.st_mode) || st.st_size<=0 ||
       st.st_size%KFS_BLOCK || (uint64_t)st.st_size/KFS_BLOCK>=blocks) {
        fprintf(stderr,"source must be a smaller aligned regular image\n");goto done;
    }
    dst=open(argv[2],O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(dst<0){perror("create destination");goto done;}
    char buf[65536];ssize_t n;
    for(;;) {
        n=read(src,buf,sizeof buf);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)break;
        ssize_t off=0;
        while(off<n){ssize_t w=write(dst,buf+off,(size_t)(n-off));if(w<0&&errno==EINTR)continue;if(w<=0)goto done;off+=w;}
    }
    if(n<0 || ftruncate(dst,(off_t)blocks*KFS_BLOCK)<0)goto done;
    struct kfs_host_image host={dst};
    struct kfs_device dev={&host,(uint32_t)(st.st_size/KFS_BLOCK),kfs_host_read,kfs_host_write,kfs_host_flush};
    if(kfs_mount(&fs,dev,0)<0 || kfs_grow(&fs,(uint32_t)blocks)<0 || kfs_unmount(&fs)<0) {
        fprintf(stderr,"growth failed; source unchanged\n");goto done;
    }
    printf("created %s: %lu blocks\n",argv[2],blocks);rc=0;
done:
    close(src);
    if(dst>=0){close(dst);if(rc)unlink(argv[2]);}
    return rc;
}
