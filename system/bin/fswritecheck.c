/* Guest regression for writable FAT32 and exFAT mounts. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int check_file(const char *path)
{
    unsigned char data[1000];
    int fd=open(path,O_RDONLY);
    if(fd<0)return -1;
    ssize_t n=read(fd,data,sizeof data);
    int rc=close(fd);
    if(n!=(ssize_t)sizeof data || rc<0)return -1;
    for(unsigned i=0;i<31;i++)if(data[i]!=(unsigned char)(i*13+7))return -1;
    for(unsigned i=31;i<sizeof data;i++)if(data[i])return -1;
    return 0;
}
int main(int argc,char **argv)
{
    char first[256],renamed[256],dir[256],child[256];
    if(argc<2 || snprintf(first,sizeof first,"%s/first.txt",argv[1])>=(int)sizeof first ||
       snprintf(renamed,sizeof renamed,"%s/renamed file.txt",argv[1])>=(int)sizeof renamed ||
       snprintf(dir,sizeof dir,"%s/testdir",argv[1])>=(int)sizeof dir ||
       snprintf(child,sizeof child,"%s/testdir/item",argv[1])>=(int)sizeof child)return 2;
    if(argc==3 && !strcmp(argv[2],"verify")) {
        if(check_file(renamed)<0)goto fail;
        puts("fswritecheck: remount verification PASS");
        return 0;
    }
    unsigned char data[1400];
    for(unsigned i=0;i<sizeof data;i++)data[i]=(unsigned char)(i*13+7);
    int fd=open(first,O_CREAT|O_EXCL|O_RDWR,0666);
    if(fd<0 || write(fd,data,sizeof data)!=(ssize_t)sizeof data ||
       lseek(fd,1800,SEEK_SET)!=1800 || write(fd,"end",3)!=3 ||
       ftruncate(fd,31)<0 || ftruncate(fd,1000)<0 || fsync(fd)<0 || close(fd)<0)goto fail;
    if(rename(first,renamed)<0 || check_file(renamed)<0 || mkdir(dir,0777)<0)goto fail;
    fd=open(child,O_CREAT|O_EXCL|O_WRONLY,0666);
    if(fd<0 || close(fd)<0 || unlink(child)<0 || rmdir(dir)<0)goto fail;
    puts("fswritecheck: create/write/truncate/rename/directory PASS");
    return 0;
fail:
    perror("fswritecheck");
    return 1;
}
