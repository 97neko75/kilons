#define _POSIX_C_SOURCE 200809L
#include "kilofs_image.h"
#include <kilons/kerrno.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>

/* Offline regular-image deployment. All mutations happen on a sibling copy.
 * No block device is opened for writing and existing install targets are never
 * overwritten. A successful update replaces the image with one rename. */
static struct kilofs fs;
static int error(const char *message) {fprintf(stderr,"kilons-deploy: %s\n",message);return -1;}
static int sys_error(const char *message) {perror(message);return -1;}
static int same_file(const struct stat *a,const struct stat *b) {
    return a->st_dev==b->st_dev && a->st_ino==b->st_ino;
}
static int unchanged(const struct stat *a,const struct stat *b) {
    return same_file(a,b) && a->st_size==b->st_size &&
        a->st_mtim.tv_sec==b->st_mtim.tv_sec && a->st_mtim.tv_nsec==b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec && a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static int regular(int fd,struct stat *st) {
    if(fstat(fd,st)<0)return sys_error("fstat");
    if(!S_ISREG(st->st_mode))return error("expected a regular file");
    return 0;
}
static int open_regular(const char *path,struct stat *st) {
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0){perror(path);return -1;}
    if(regular(fd,st)<0){close(fd);return -1;}
    return fd;
}
static int image_size(const struct stat *st) {
    if(st->st_size<(off_t)(KFS_DATA_START+1)*KFS_BLOCK ||
       st->st_size%(off_t)KFS_BLOCK || st->st_size/(off_t)KFS_BLOCK>KFS_MAX_BLOCKS)
        return error("invalid KILOFS image size");
    return 0;
}
static struct kfs_device device(struct kfs_host_image *host,const struct stat *st,int writable) {
    return (struct kfs_device){host,(uint32_t)(st->st_size/KFS_BLOCK),kfs_host_read,
        writable?kfs_host_write:NULL,kfs_host_flush};
}
static uint16_t le16(const unsigned char *p) {return (uint16_t)(p[0]|(unsigned)p[1]<<8);}
static uint32_t le32(const unsigned char *p) {
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static uint64_t le64(const unsigned char *p) {return le32(p)|((uint64_t)le32(p+4)<<32);}
static int read_exact(int fd,uint64_t offset,void *buffer,size_t n) {
    if(kfs_seek(&fs,fd,offset)<0)return -1;
    unsigned char *p=buffer;
    while(n) {
        int got=kfs_read(&fs,fd,p,n);
        if(got<=0 || (size_t)got>n)return -1;
        p+=got;n-=(size_t)got;
    }
    return 0;
}
/* Check ELF64 little-endian AMD64 ET_EXEC, load-segment bounds and an
 * executable entry point. This is a structural check, not a boot test. */
static int executable(const char *path) {
    struct kfs_info st;
    if(kfs_stat(&fs,path,&st)<0 || st.kind!=KFS_KIND_FILE || !(st.mode&0111) ||
       st.size<64)return -1;
    int fd=kfs_open(&fs,path,KFS_READ,0,0);
    if(fd<0)return -1;
    unsigned char h[64],p[56];int ok=0,load=0,entry_ok=0;
    if(read_exact(fd,0,h,sizeof h)<0 || memcmp(h,"\177ELF",4) ||
       h[4]!=2 || h[5]!=1 || h[6]!=1 || le16(h+16)!=2 || le16(h+18)!=62 ||
       le32(h+20)!=1 || le16(h+52)!=64 || le16(h+54)!=56)goto out;
    uint64_t entry=le64(h+24),off=le64(h+32);
    unsigned count=le16(h+56);
    if(!count || count>1024 || off>st.size || (uint64_t)count*56>st.size-off)goto out;
    for(unsigned i=0;i<count;i++) {
        if(read_exact(fd,off+(uint64_t)i*56,p,sizeof p)<0)goto out;
        if(le32(p)!=1)continue;
        uint64_t fileoff=le64(p+8),va=le64(p+16),filesz=le64(p+32),memsz=le64(p+40);
        if(fileoff>st.size || filesz>st.size-fileoff || filesz>memsz ||
           memsz>UINT64_MAX-va)goto out;
        load=1;
        if((le32(p+4)&1U) && entry>=va && entry-va<memsz)entry_ok=1;
    }
    ok=load && entry_ok;
out:
    if(kfs_close(&fs,fd)<0)ok=0;
    return ok?0:-1;
}
static int check_image(struct kfs_device dev) {
    int rc=kfs_mount(&fs,dev,1);
    if(rc<0)return error("invalid or dirty image; run fsck on a backup");
    unsigned errors=0;struct kfs_info tmp;
    rc=kfs_fsck(&fs,&errors);
    if(rc<0 || errors || kfs_stat(&fs,"/tmp",&tmp)<0 || tmp.kind!=KFS_KIND_DIR ||
       executable("/sbin/init")<0 || executable("/bin/sh")<0) {
        (void)kfs_unmount(&fs);
        return error("image failed fsck or boot path validation");
    }
    if(kfs_unmount(&fs)<0)return error("read-only unmount failed");
    return 0;
}
static int guest_path(const char *s) {
    if(!s || *s!='/' || !s[1] || strlen(s)>255)return 0;
    const char *part=s+1;
    for(const char *p=part;;p++) {
        unsigned char c=(unsigned char)*p;
        if(c && c!='/') {if(c<32 || c==127)return 0;continue;}
        size_t n=(size_t)(p-part);
        if(!n || n>KFS_NAME_MAX || (n==1 && part[0]=='.') ||
           (n==2 && part[0]=='.' && part[1]=='.'))return 0;
        if(!c)return 1;
        part=p+1;
    }
}
static int put_file(const char *path,const char *source,int exec) {
    if(!guest_path(path))return error("invalid guest path");
    struct stat st,after;
    int input=open_regular(source,&st);
    if(input<0)return -1;
    if(st.st_size<0 || (uint64_t)st.st_size>(uint64_t)KFS_MAX_FILE_BLOCKS*KFS_BLOCK) {
        close(input);return error("source file too large");
    }
    struct kfs_info info;
    int rc=kfs_stat(&fs,path,&info);
    unsigned mode=exec?0755:0644;
    int preserve_owner=0;
    uint32_t uid=0,gid=0;
    if(rc==0) {
        if(info.kind!=KFS_KIND_FILE){close(input);return error("destination is not a regular file");}
        if(!exec)mode=info.mode&0777U;
        uid=info.uid;gid=info.gid;preserve_owner=1;
        /* Replace the directory entry. Other hard links retain old data. */
        rc=kfs_unlink(&fs,path);
    } else if(rc==-K_ENOENT)rc=0;
    if(rc<0){close(input);return error("cannot replace destination");}
    int out=kfs_open(&fs,path,KFS_WRITE,1,mode);
    if(out<0){close(input);return error("cannot create destination");}
    unsigned char buffer[KFS_BLOCK];off_t left=st.st_size;int failed=0;
    while(left>0) {
        size_t n=left>(off_t)sizeof buffer?sizeof buffer:(size_t)left;
        ssize_t got=read(input,buffer,n);
        if(got<0 && errno==EINTR)continue;
        if(got<=0){failed=1;break;}
        size_t done=0;
        while(done<(size_t)got) {
            int written=kfs_write(&fs,out,buffer+done,(size_t)got-done);
            if(written<=0){failed=1;break;}
            done+=(size_t)written;
        }
        if(failed)break;
        left-=got;
    }
    if(fstat(input,&after)<0 || !unchanged(&st,&after))failed=1;
    if(kfs_close(&fs,out)<0)failed=1;
    close(input);
    if(failed)return error("source changed or file write failed");
    if(preserve_owner) {
        struct inode_update update={.ownership=1,.uid=uid,.gid=gid};
        if(kfs_update_metadata(&fs,path,-1,&update)<0)return error("cannot preserve file ownership");
    }
    if(exec && executable(path)<0)return error("--exec requires a valid AMD64 executable");
    return 0;
}
static int remove_file(const char *path) {
    if(!guest_path(path) || !strcmp(path,"/sbin/init") || !strcmp(path,"/bin/sh"))
        return error("invalid or protected removal");
    struct kfs_info info;
    if(kfs_stat(&fs,path,&info)<0 || info.kind!=KFS_KIND_FILE)
        return error("removal requires an existing regular file");
    if(kfs_unlink(&fs,path)<0)return error("remove failed");
    return 0;
}
/* Directory changes share the same staging transaction as file changes. */
static int directory_op(const char *path,int remove) {
    if(!guest_path(path))return error("invalid directory path");
    if(remove && (!strcmp(path,"/tmp") || !strcmp(path,"/bin") || !strcmp(path,"/sbin")))
        return error("protected boot directory");
    int rc=remove?kfs_rmdir(&fs,path):kfs_mkdir(&fs,path,0755);
    if(rc<0)return error(remove?"cannot remove directory":"cannot create directory");
    return 0;
}
static int copy_image(int in,int out,off_t size) {
    unsigned char buf[65536];off_t pos=0;
    while(pos<size) {
        size_t n=size-pos>(off_t)sizeof buf?sizeof buf:(size_t)(size-pos);
        ssize_t got=pread(in,buf,n,pos);
        if(got<0 && errno==EINTR)continue;
        if(got<=0)return error("image read failed");
        size_t done=0;
        while(done<(size_t)got) {
            ssize_t wrote=pwrite(out,buf+done,(size_t)got-done,pos+(off_t)done);
            if(wrote<0 && errno==EINTR)continue;
            if(wrote<=0)return sys_error("image write");
            done+=(size_t)wrote;
        }
        pos+=got;
    }
    return 0;
}
static int parent_fd(const char *path) {
    char *p=strdup(path);
    if(!p)return sys_error("strdup");
    char *slash=strrchr(p,'/');
    const char *dir=".";
    if(slash){if(slash==p)slash[1]=0;else *slash=0;dir=p;}
    int fd=open(dir,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if(fd<0)perror("open parent");
    free(p);return fd;
}
/* Publish a durable, non-overwriting backup before replacing an image.
 * Keep the backup if a later step fails so recovery remains possible. */
static int backup_image(int in,const struct stat *st,const char *path) {
    size_t len=strlen(path);
    if(len>SIZE_MAX-24)return error("backup path too long");
    char *tmp=malloc(len+24);
    if(!tmp)return sys_error("malloc");
    snprintf(tmp,len+24,"%s.kilons-XXXXXX",path);
    int parent=parent_fd(path),out=-1,rc=-1,created=0;
    struct stat after;
    if(parent<0)goto done;
    out=mkstemp(tmp);
    if(out<0){sys_error("create backup");goto done;}
    created=1;
    if(copy_image(in,out,st->st_size)<0 || fstat(in,&after)<0 || !unchanged(st,&after)) {
        error("target changed during backup");goto done;
    }
    struct kfs_host_image host={out};
    if(check_image(device(&host,st,0))<0 || fsync(out)<0) {
        error("backup validation or sync failed");goto done;
    }
    if(link(tmp,path)<0){sys_error("publish backup");goto done;}
    if(unlink(tmp)<0){sys_error("remove backup staging link");goto done;}
    created=0;
    if(fsync(parent)<0){sys_error("sync backup directory");goto done;}
    rc=0;
done:
    if(created)unlink(tmp);
    if(out>=0)close(out);
    if(parent>=0)close(parent);
    free(tmp);return rc;
}
#ifdef KILONS_DEPLOY_TEST
static int checkpoint(const char *stage) {
    const char *fail=getenv("KILONS_DEPLOY_FAIL_STAGE");
    return fail && !strcmp(fail,stage)?error("injected test failure"):0;
}
#else
static int checkpoint(const char *stage) {(void)stage;return 0;}
#endif
enum deploy_mode { UPDATE, INSTALL, RESTORE, UPGRADE };
static int deploy(enum deploy_mode mode,const char *source,const char *dest,int argc,char **argv) {
    int in=-1,target=-1,out=-1,parent=-1,rc=-1,created=0,committed=0;
    struct stat st,target_st,after,tmpst;
    char *tmp=NULL;
    in=open_regular(source,&st);
    if(in<0 || image_size(&st)<0)goto done;
    if(mode==RESTORE || mode==UPGRADE) {
        target=open_regular(dest,&target_st);
        if(target<0)goto done;
        if(same_file(&st,&target_st)){error("backup and target are the same file");goto done;}
        if(mode==UPGRADE && image_size(&target_st)<0)goto done;
    } else if(mode==UPDATE)target_st=st;
    if(flock(in,(mode==UPDATE?LOCK_EX:LOCK_SH)|LOCK_NB)<0){sys_error("lock image");goto done;}
    if((mode==RESTORE || mode==UPGRADE) && flock(target,LOCK_EX|LOCK_NB)<0){sys_error("lock target");goto done;}
    if(mode!=INSTALL && target_st.st_nlink!=1){error("target requires one hard link");goto done;}
    if(mode!=INSTALL) {
        if(lstat(dest,&after)<0 || !same_file(&target_st,&after)){
            error("image path changed");goto done;
        }
    }
    parent=parent_fd(dest);if(parent<0)goto done;
    size_t len=strlen(dest);
    if(len>SIZE_MAX-24){error("path too long");goto done;}
    tmp=malloc(len+24);if(!tmp){sys_error("malloc");goto done;}
    snprintf(tmp,len+24,"%s.kilons-XXXXXX",dest);
    out=mkstemp(tmp);
    if(out<0){sys_error("create sibling image");goto done;}
    created=1;
    if(copy_image(in,out,st.st_size)<0 || fstat(in,&after)<0 || !unchanged(&st,&after)) {
        error("source changed during copy");goto done;
    }
    struct kfs_host_image host={out};
    struct kfs_device dev=device(&host,&st,1);
    struct kfs_device ro=device(&host,&st,0);
    if(check_image(ro)<0 || checkpoint("copied")<0)goto done;
    if(mode==UPGRADE) {
        struct kfs_host_image old={target};
        if(check_image(device(&old,&target_st,0))<0)goto done;
    }
    if(mode==UPDATE) {
        if(kfs_mount(&fs,dev,0)<0){error("cannot mount staging image");goto done;}
        int i=0;
        while(i<argc) {
            const char *op=argv[i++];
            if(!strcmp(op,"--remove")) {
                if(i>=argc || remove_file(argv[i++])<0)goto done;
            } else if(!strcmp(op,"--mkdir") || !strcmp(op,"--rmdir")) {
                if(i>=argc || directory_op(argv[i++],!strcmp(op,"--rmdir"))<0)goto done;
            } else if(!strcmp(op,"--file") || !strcmp(op,"--exec")) {
                if(i+1>=argc || put_file(argv[i],argv[i+1],!strcmp(op,"--exec"))<0)goto done;
                i+=2;
            } else {error("unknown update operation");goto done;}
        }
        if(checkpoint("modified")<0)goto done;
        if(kfs_unmount(&fs)<0){error("staging fsck or unmount failed");goto done;}
    }
    if(check_image(ro)<0 || checkpoint("checked")<0)goto done;
    if(mode!=INSTALL) {
        if(fstat(out,&tmpst)<0)goto done;
        if((tmpst.st_uid!=target_st.st_uid || tmpst.st_gid!=target_st.st_gid) &&
           fchown(out,target_st.st_uid,target_st.st_gid)<0){sys_error("preserve image ownership");goto done;}
        if(fchmod(out,target_st.st_mode&0777)<0){sys_error("preserve image mode");goto done;}
    }
    if(fsync(out)<0){sys_error("sync staging image");goto done;}
    if(checkpoint("synced")<0)goto done;
    if(fstat(in,&after)<0 || !unchanged(&st,&after)){error("source image changed");goto done;}
    if(mode==UPGRADE) {
        if(fstat(target,&after)<0 || !unchanged(&target_st,&after) ||
           backup_image(target,&target_st,argv[0])<0 || checkpoint("backup")<0)goto done;
    }
    if(mode==INSTALL) {
        /* link() fails if dest exists, even for a symlink. */
        if(link(tmp,dest)<0){sys_error("publish new image");goto done;}
        committed=1;
        if(unlink(tmp)<0){sys_error("remove staging link");goto done;}
        created=0;
    } else {
        if(((mode==RESTORE || mode==UPGRADE) && (fstat(target,&after)<0 || !unchanged(&target_st,&after))) ||
           lstat(dest,&after)<0 || !unchanged(&target_st,&after)){
            error("image path changed before commit");goto done;
        }
        if(rename(tmp,dest)<0){sys_error("replace image");goto done;}
        created=0;committed=1;
    }
    if(fsync(parent)<0){sys_error("sync image directory");goto done;}
    rc=0;
done:
    if(created && tmp)unlink(tmp);
    if(out>=0)close(out);
    if(target>=0)close(target);
    if(in>=0)close(in);
    if(parent>=0)close(parent);
    free(tmp);
    if(committed && rc<0)fprintf(stderr,"kilons-deploy: image was published; directory durability is uncertain\n");
    return rc;
}
static int extract(const char *image,const char *path,const char *output) {
    struct stat st;int in=open_regular(image,&st),out=-1,rc=-1,created=0;
    if(in<0)return -1;
    if(image_size(&st)<0 || !guest_path(path) || flock(in,LOCK_SH|LOCK_NB)<0)goto done;
    struct kfs_host_image host={in};struct kfs_device dev=device(&host,&st,0);
    if(check_image(dev)<0 || kfs_mount(&fs,dev,1)<0)goto done;
    struct kfs_info info;
    if(kfs_stat(&fs,path,&info)<0 || info.kind!=KFS_KIND_FILE){error("not a regular guest file");goto done;}
    int fd=kfs_open(&fs,path,KFS_READ,0,0);
    if(fd<0)goto done;
    out=open(output,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(out<0){perror(output);kfs_close(&fs,fd);goto done;}
    created=1;
    unsigned char buf[KFS_BLOCK];uint64_t left=info.size;
    while(left) {
        size_t n=left>sizeof buf?sizeof buf:(size_t)left;
        int got=kfs_read(&fs,fd,buf,n);
        if(got<=0)break;
        size_t written=0;
        while(written<(size_t)got) {
            ssize_t nwrite=write(out,buf+written,(size_t)got-written);
            if(nwrite<0 && errno==EINTR)continue;
            if(nwrite<=0)goto close_file;
            written+=(size_t)nwrite;
        }
        left-=(unsigned)got;
    }
    if(!left && fsync(out)==0)rc=0;
close_file:
    if(kfs_close(&fs,fd)<0)rc=-1;
    if(kfs_unmount(&fs)<0)rc=-1;
done:
    if(out>=0)close(out);
    if(created && rc<0)unlink(output);
    close(in);return rc;
}
int main(int argc,char **argv) {
    if(argc==4 && !strcmp(argv[1],"install"))
        return deploy(INSTALL,argv[2],argv[3],0,NULL)<0?1:0;
    if(argc==4 && !strcmp(argv[1],"restore"))
        return deploy(RESTORE,argv[2],argv[3],0,NULL)<0?1:0;
    if(argc==5 && !strcmp(argv[1],"upgrade"))
        return deploy(UPGRADE,argv[3],argv[2],1,argv+4)<0?1:0;
    if(argc>=5 && !strcmp(argv[1],"update"))
        return deploy(UPDATE,argv[2],argv[2],argc-3,argv+3)<0?1:0;
    if(argc==5 && !strcmp(argv[1],"extract"))
        return extract(argv[2],argv[3],argv[4])<0?1:0;
    fprintf(stderr,"usage:\n  %s install SOURCE_IMAGE NEW_IMAGE\n"
        "  %s restore BACKUP_IMAGE EXISTING_IMAGE\n"
        "  %s upgrade EXISTING_IMAGE RELEASE_IMAGE NEW_BACKUP_IMAGE\n"
        "  %s update IMAGE [--file PATH HOSTFILE | --exec PATH HOSTFILE | --remove PATH | --mkdir PATH | --rmdir PATH]...\n"
        "  %s extract IMAGE PATH NEW_HOST_FILE\n",argv[0],argv[0],argv[0],argv[0],argv[0]);
    return 2;
}
