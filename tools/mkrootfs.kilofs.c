#define _POSIX_C_SOURCE 200809L
#include "kilofs_image.h"
#include <kilons/kerrno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
/* Install only into a newly created regular image. DEST=HOSTFILE installs an
 * ELF, DEST=+HOSTFILE installs data, and DEST=@/path links an earlier entry. */
static struct kilofs fs;
static int ensure_parent(const char *path) {
    char dir[256];size_t n=strlen(path);
    if(n>=sizeof dir)return -1;
    memcpy(dir,path,n+1);
    for(size_t i=1;i<n;i++)if(dir[i]=='/') {
        dir[i]=0;struct kfs_info info;int rc=kfs_stat(&fs,dir,&info);
        if(rc==-K_ENOENT)rc=kfs_mkdir(&fs,dir,0755);
        else if(!rc && info.kind!=KFS_KIND_DIR)return -1;
        dir[i]='/';if(rc<0)return rc;
    }
    return 0;
}
static int install_file(const char *dest,const char *source,int data_file,unsigned mode,int allow_empty) {
    if(dest[0]!='/'||strstr(dest,"..")||strstr(dest,"//"))return -1;
    struct kfs_info info;
    if(kfs_stat(&fs,dest,&info)!=-K_ENOENT) {
        fprintf(stderr,"invalid or duplicate destination: %s\n",dest);
        return -1;
    }
    if(ensure_parent(dest)<0)return -1;
    int input=open(source,O_RDONLY|O_NOFOLLOW);
    if(input<0){perror(source);return -1;}
    struct stat st;
    if(fstat(input,&st)<0||!S_ISREG(st.st_mode)||st.st_size<0||(!allow_empty && !st.st_size)||st.st_size>(off_t)(KFS_MAX_FILE_BLOCKS*KFS_BLOCK)){
        fprintf(stderr,"invalid executable size/type: %s\n",source);close(input);return -1;
    }
    unsigned char magic[4];
    if(!data_file && (read(input,magic,4)!=4||memcmp(magic,"\177ELF",4)!=0||lseek(input,0,SEEK_SET)<0)){
        fprintf(stderr,"not an ELF: %s\n",source);close(input);return -1;
    }
    int fd=kfs_open(&fs,dest,KFS_WRITE,1,mode);
    if(fd<0){fprintf(stderr,"cannot create %s: %d\n",dest,fd);close(input);return -1;}
    unsigned char buffer[4096];off_t done=0;
    while(done<st.st_size){
        ssize_t n=read(input,buffer,sizeof(buffer));
        if(n<=0||kfs_write(&fs,fd,buffer,(size_t)n)!=n){fprintf(stderr,"write failed: %s\n",dest);kfs_close(&fs,fd);close(input);return -1;}
        done+=n;
    }
    close(input);
    if(kfs_close(&fs,fd)<0||kfs_chmod(&fs,dest,mode)<0)return -1;
    printf("installed %s (%lld bytes)\n",dest,(long long)st.st_size);
    return 0;
}
static int install(const char *spec){
    const char *eq=strchr(spec,'=');
    if(!eq||eq==spec||!eq[1]||(size_t)(eq-spec)>=256)return -1;
    char dest[256];memcpy(dest,spec,(size_t)(eq-spec));dest[eq-spec]=0;
    if(dest[0]!='/'||strstr(dest,"..")||strstr(dest,"//"))return -1;
    const char *source=eq+1;
    if(source[0]=='@' && source[1]=='/') {
        const char *target=source+1;struct kfs_info info;
        if(strstr(target,"..") || strstr(target,"//") ||
           ensure_parent(dest)<0 ||
           kfs_stat(&fs,dest,&info)!=-K_ENOENT ||
           kfs_stat(&fs,target,&info)<0 || info.kind!=KFS_KIND_FILE ||
           !(info.mode&0111) || kfs_link(&fs,target,dest)<0) {
            fprintf(stderr,"invalid executable link: %s\n",spec);return -1;
        }
        printf("linked %s -> %s\n",dest,target);return 0;
    }
    int data=*source=='+';
    if(data && !*++source)return -1;
    return install_file(dest,source,data,data?0644:0755,0);
}
/* Import an SDK staging tree without following symlinks. Existing files are
 * rejected so an overlay cannot silently replace the base system. */
static int install_tree(const char *host,const char *dest,unsigned depth) {
    if(depth>32)return -1;
    DIR *dir=opendir(host);if(!dir){perror(host);return -1;}
    struct dirent *entry;int rc=0;
    while(rc==0 && (entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,".."))continue;
        char src[4096],path[256];
        int a=snprintf(src,sizeof src,"%s/%s",host,entry->d_name);
        int b=snprintf(path,sizeof path,"%s/%s",dest,entry->d_name);
        if(a<0 || (size_t)a>=sizeof src || b<0 || (size_t)b>=sizeof path){rc=-1;break;}
        struct stat st;struct kfs_info info;
        if(lstat(src,&st)<0){rc=-1;break;}
        int exists=kfs_stat(&fs,path,&info);
        if(S_ISDIR(st.st_mode)) {
            if(exists==-K_ENOENT)rc=kfs_mkdir(&fs,path,(unsigned)st.st_mode&0777);
            else if(exists<0 || info.kind!=KFS_KIND_DIR)rc=-1;
            if(rc==0)rc=install_tree(src,path,depth+1);
        } else if(exists!=-K_ENOENT)rc=-1;
        else if(S_ISLNK(st.st_mode)) {
            char target[256];ssize_t n=readlink(src,target,sizeof target);
            if(n<=0 || n>=(ssize_t)sizeof target)rc=-1;
            else {target[n]=0;rc=kfs_symlink(&fs,target,path);}
        } else if(S_ISREG(st.st_mode)) {
            rc=install_file(path,src,1,(unsigned)st.st_mode&0777,1);
        } else rc=-1;
        if(rc<0)fprintf(stderr,"cannot import %s\n",src);
    }
    if(closedir(dir)<0)rc=-1;
    return rc;
}
/* Publish a narrowly scoped administration command to an explicitly
 * selected group. Ownership is changed before setting the setuid bit. */
static int setuid_group(const char *path,const char *group) {
    char *end=NULL;
    unsigned long gid=strtoul(group,&end,10);
    struct kfs_info info;
    if(!*group || *end || gid>UINT32_MAX || path[0]!='/' ||
       strstr(path,"..") || kfs_stat(&fs,path,&info)<0 ||
       info.kind!=KFS_KIND_FILE || info.uid!=0 || !(info.mode&0111))return -1;
    struct inode_update owner={.ownership=1,.uid=0,.gid=(uint32_t)gid};
    if(kfs_update_metadata(&fs,path,-1,&owner)<0 || kfs_chmod(&fs,path,04750)<0)return -1;
    return 0;
}
int main(int argc,char **argv){
    if(argc<4){fprintf(stderr,"usage: %s NEW_IMAGE BLOCKS /bin/name=build/user_name.elf [/bin/alias=@/bin/name] ...\n",argv[0]);return 2;}
    char *end=0;unsigned long blocks=strtoul(argv[2],&end,10);
    if(!*argv[2]||*end||blocks<KFS_DATA_START+1||blocks>KFS_MAX_BLOCKS)return 2;
    int fd=open(argv[1],O_CREAT|O_EXCL|O_RDWR|O_NOFOLLOW,0600);
    if(fd<0){perror("create new image");return 2;}
    struct stat st;
    if(fstat(fd,&st)<0||!S_ISREG(st.st_mode)||ftruncate(fd,(off_t)blocks*KFS_BLOCK)<0){
        perror("prepare image");close(fd);unlink(argv[1]);return 2;
    }
    struct kfs_host_image host={fd};
    struct kfs_device dev={&host,(uint32_t)blocks,kfs_host_read,kfs_host_write,kfs_host_flush};
    int rc=kfs_format(&fs,dev);
    if(rc==0)rc=kfs_mkdir(&fs,"/bin",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/lib",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/sbin",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/mnt",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/mnt/disk",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/dev",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/etc",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/tmp",01777);
    if(rc==0)rc=kfs_mkdir(&fs,"/var",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/var/tmp",01777);
    if(rc==0)rc=kfs_mkdir(&fs,"/home",0755);
    if(rc==0)rc=kfs_mkdir(&fs,"/home/kilons",0700);
    if(rc==0) {
        struct inode_update owner={.ownership=1,.uid=1000,.gid=1000};
        rc=kfs_update_metadata(&fs,"/home/kilons",-1,&owner);
    }
    for(int i=3;i<argc&&rc==0;i++) {
        if(!strcmp(argv[i],"--tree")) {
            if(++i>=argc){rc=-1;break;}
            struct stat root;
            if(lstat(argv[i],&root)<0 || !S_ISDIR(root.st_mode))rc=-1;
            else rc=install_tree(argv[i],"",0);
        } else if(!strcmp(argv[i],"--setuid")) {
            if(i+2>=argc){rc=-1;break;}
            rc=setuid_group(argv[i+1],argv[i+2]);i+=2;
        } else rc=install(argv[i]);
    }
    if(rc==0)rc=kfs_sync(&fs);
    unsigned errors=0;
    if(rc==0)rc=kfs_fsck(&fs,&errors);
    if(rc==0&&!errors)rc=kfs_unmount(&fs);
    if(rc<0||errors){fprintf(stderr,"rootfs creation failed: rc=%d errors=%u\n",rc,errors);close(fd);unlink(argv[1]);return 1;}
    close(fd);printf("kilofs root filesystem image: %s (%lu blocks)\n",argv[1],blocks);
    return 0;
}
