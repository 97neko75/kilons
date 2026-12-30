/* Mount the exact image embedded by the Limine rootfs entry through the
 * production block/VFS code. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <kilons/block.h>
#include <kilons/kerrno.h>
#include <kilons/identity.h>
#include <kilons/ramfs.h>
#include <kilons/vfs.h>
#include "../include/dirent.h"
static bool sector(void *context,uint64_t lba,uint8_t dst[512]){
    FILE *image=context;
    return !fseek(image,(long)(lba*512),SEEK_SET) && fread(dst,1,512,image)==512;
}
static void check_link(const char *a,const char *b,unsigned links){
    struct vfs_info x,y;
    assert(vfs_stat(a,&x)==0 && vfs_stat(b,&y)==0);
    if(!(x.dev==y.dev && x.ino==y.ino && x.links==links && y.links==links))
        fprintf(stderr,"link %s %s: dev %u/%u ino %llu/%llu links %u/%u expected %u\n",a,b,x.dev,y.dev,(unsigned long long)x.ino,(unsigned long long)y.ino,x.links,y.links,links);
    assert(x.dev==y.dev && x.ino==y.ino && x.links==links && y.links==links);
}
int main(int argc,char **argv){
    assert(argc>=4);
    int test=!strcmp(argv[2],"test");
    assert(test || !strcmp(argv[2],"base"));
    FILE *image=fopen(argv[1],"rb");assert(image);
    assert(!fseek(image,0,SEEK_END));
    long size=ftell(image);assert(size>0 && size%512==0);
    block_init();ramfs_init();vfs_init();
    struct block_device device={(uint64_t)size/512,sector,0,image};
    int disk=block_register(&device);assert(disk>=0);
    assert(vfs_mkdir("/mnt/disk")==0);
    assert(vfs_mount_kilofs("/mnt/disk",disk,1)<0 && vfs_errno()==K_EROFS);
    assert(vfs_mount_kilofs("/mnt/disk",disk,0)==0);
    assert(vfs_use_boot_root()==0);
    vfs_set_credentials(KILONS_SESSION_UID,KILONS_SESSION_GID);
    assert(vfs_mksocket_from((struct vfs_base){0},"/tmp/kilons-display.sock",0755)==0);
    struct vfs_info socket_info;
    assert(vfs_stat("/tmp/kilons-display.sock",&socket_info)==0 &&
           (socket_info.mode&0170000U)==0140000U && socket_info.uid==KILONS_SESSION_UID);
    assert(vfs_unlink("/tmp/kilons-display.sock")==0);
    int init=vfs_open("/sbin/init",VFS_READ,0);
    char magic[4];assert(init>=3 && vfs_read(init,magic,4)==4 && !memcmp(magic,"\177ELF",4));
    for(int i=3;i<argc;i++){
        int extra=vfs_open(argv[i],VFS_READ,0);
        assert(extra>=3 && vfs_access(argv[i],1)==0);
        assert(vfs_read(extra,magic,4)==4 && !memcmp(magic,"\177ELF",4));
        assert(vfs_close(extra)==0);
    }
    assert(vfs_access("/sbin/init",1)==0 && vfs_close(init)==0);
    /* Only the administrator group may execute the privileged IP tool. */
    struct vfs_info ip;
    assert(vfs_stat("/bin/ip",&ip)==0 && ip.uid==0 && ip.gid==KILONS_SESSION_GID &&
           (ip.mode&07777U)==04750U && vfs_access("/bin/ip",1)==0);
    int font=vfs_open("/usr/share/fonts/DejaVuSans.ttf",VFS_READ,0);
    assert(font>=3 && vfs_read(font,magic,4)==4);
    assert((unsigned char)magic[0]==0 && (unsigned char)magic[1]==1);
    assert(vfs_close(font)==0 && vfs_access("/usr/share/fonts/DejaVuSans-Bold.ttf",0)==0);
    assert(vfs_access("/usr/share/fonts/LICENSE.txt",0)==0);
    assert(vfs_open("/bin/cat",VFS_WRITE,0)<0);
    int directory=vfs_open("/bin",VFS_READ,0);
    assert(directory>=3);
    struct dirent d;int rc,found=0,entries=0;
    while((rc=vfs_read(directory,&d,sizeof d))>0){
        assert(rc==(int)sizeof d && d.d_ino);
        int expected=0;
        for(int i=3;i<argc;i++)if(!strcmp(argv[i]+5,d.d_name))expected++;
        assert(expected==1);
        entries++;
        if(!strcmp(d.d_name,"cat"))found=1;
    }
    assert(!rc && found && entries==argc-3 && vfs_close(directory)==0);
    check_link("/bin/sh","/bin/pks",2);
    /* Each selected applet is an executable hard link to the multiplexer. */
    FILE *applets=fopen("ports/toybox/applets.txt","r");assert(applets);
    char names[64][64],name[64];unsigned count=0;
    while(fgets(name,sizeof name,applets)){
        size_t n=strcspn(name,"\r\n");name[n]=0;
        assert(n && n<sizeof names[0] && count<64);
        strcpy(names[count++],name);
    }
    assert(!ferror(applets) && !fclose(applets) && count);
    for(unsigned i=0;i<count;i++){
        char path[128];
        assert(strlen(names[i])<sizeof names[0]);
        snprintf(path,sizeof path,"/usr/toybox/bin/%.63s",names[i]);
        check_link("/bin/toybox",path,count+1);
    }
    if(test){
        check_link("/bin/kregress","/bin/stress",3);
        check_link("/bin/kregress","/bin/test19",3);
    }else{
        const char *probes[]={"test19","stress","kregress","usercheck","posixcheck",
                             "intrcheck","preempt","demo","fault","probe","divide","ud"};
        for(size_t i=0;i<sizeof probes/sizeof *probes;i++){
            char path[80];
            snprintf(path,sizeof path,"/bin/%s",probes[i]);
            assert(vfs_access(path,0)<0 && vfs_errno()==K_ENOENT);
        }
    }
    printf("KILOFS %s /bin manifest (%d names) and hard links PASS\n",argv[2],entries);
    assert(vfs_mkdir("/tmp/a")==0);
    directory=vfs_open("/tmp/a",VFS_READ,0);
    int file=vfs_open("/tmp/a/sample",VFS_WRITE,1);
    assert(file>=0 && vfs_close(file)==0);
    assert(vfs_rename("/tmp/a","/tmp/b")==0 && vfs_retain(directory)==0);
    assert(vfs_read(directory,&d,sizeof d)==(int)sizeof d && !strcmp(d.d_name,"sample"));
    assert(vfs_close(directory)==0 && vfs_read(directory,&d,sizeof d)==0);
    assert(vfs_unlink("/tmp/b/sample")==0 && vfs_rmdir("/tmp/b")==0 && vfs_mkdir("/tmp/b")==0);
    assert(vfs_read(directory,&d,sizeof d)==0 && vfs_close(directory)==0);
    fclose(image);puts("Boot root /sbin/init + read-only /bin + writable /tmp + directory lifetime PASS");
}
