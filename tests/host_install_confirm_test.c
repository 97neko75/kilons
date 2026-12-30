/* Run the real installer entry point against temporary files. The simulated
 * device layer stops at the first write, so tests can inspect authorization
 * without modifying the target. */
#define open test_open
#define ioctl test_ioctl
#define pwrite test_pwrite
#define main installer_main
#include "../system/bin/kilons-install.c"
#undef main
#undef pwrite
#undef ioctl
#undef open
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdarg.h>
extern int open(const char *,int,...);

static int kinds[1024];
int test_open(const char *path,int flags,...) {
    const char *file=NULL;int kind=0;
    if(!strcmp(path,"/dev/disk0")){file=getenv("TEST_TARGET");kind=1;}
    if(!strcmp(path,"/dev/disk1")){file=getenv("TEST_SOURCE");kind=2;}
    if(!file){errno=ENOENT;return -1;}
    int fd=open(file,flags);
    if(fd>=0 && fd<(int)(sizeof kinds/sizeof *kinds))kinds[fd]=kind;
    else if(fd>=0){close(fd);errno=EMFILE;return -1;}
    return fd;
}
int test_ioctl(int fd,unsigned long request,...) {
    if(fd<0 || fd>=(int)(sizeof kinds/sizeof *kinds)){errno=EBADF;return -1;}
    if(request==KILONS_BLKGETIDENTITY) {
        va_list ap;va_start(ap,request);
        struct block_identity *id=va_arg(ap,struct block_identity *);va_end(ap);
        struct stat st;
        if(!kinds[fd] || fstat(fd,&st)<0){errno=EBADF;return -1;}
        memset(id,0,sizeof *id);id->parent=UINT32_MAX;id->sectors=(uint64_t)st.st_size/512;
        if(kinds[fd]==2)id->flags=BLOCK_ID_INSTALL_SOURCE;
        else {
            id->flags=BLOCK_ID_INSTALLABLE|BLOCK_ID_WRITABLE|BLOCK_ID_FLUSH;
            const char *table=getenv("TEST_TABLE");
            id->table=table && !strcmp(table,"gpt")?BLOCK_TABLE_GPT:
                      table && !strcmp(table,"mbr")?BLOCK_TABLE_MBR:BLOCK_TABLE_NONE;
        }
        return 0;
    }
    if(kinds[fd]!=1){errno=EACCES;return -1;}
    if(request==KILONS_BLKINSTALLCLAIM || request==KILONS_BLKINSTALLOVERWRITE) {
        fprintf(stderr,"TEST_CLAIM=%s\n",request==KILONS_BLKINSTALLCLAIM?"blank":"overwrite");
        return 0;
    }
    errno=ENOTTY;return -1;
}
ssize_t test_pwrite(int fd,const void *buf,size_t size,off_t off) {
    (void)fd;(void)buf;(void)size;(void)off;
    fprintf(stderr,"TEST_WRITE_ATTEMPT\n");errno=EIO;return -1;
}
int main(int argc,char **argv) {return installer_main(argc,argv);}
