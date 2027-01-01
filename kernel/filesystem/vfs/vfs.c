#include <kilons/vfs.h>
#include <kilons/identity.h>
#include <kilons/record_lock.h>
#include "../../../include/dirent.h"
#include <kilons/ramfs.h>
#include <kilons/block.h>
#include "../../../include/install_marker.h"
#include <kilons/kerrno.h>
#include <kilons/fat32_vfs.h>
#include <kilons/exfat_vfs.h>
#include <kilons/iso9660_vfs.h>
#include <kilons/kilofs.h>
#include <kilons/kilofs_block.h>
#include <kilons/irq_guard.h>
#include <kilons/ac97.h>
#include <kilons/virgl.h>
#include "../../../include/sys/soundcard.h"
#pragma weak virtio_gpu_session_open
#pragma weak virtio_gpu_session_close
#pragma weak virtio_gpu_control
#pragma weak ac97_available
#pragma weak ac97_claim
#pragma weak ac97_release
#pragma weak ac97_write
#pragma weak ac97_writable
#pragma weak ac97_control
#pragma weak ac97_capture_claim
#pragma weak ac97_capture_release
#pragma weak ac97_capture_ready
#pragma weak ac97_capture_read
#pragma weak ac97_capture_control
#pragma weak ac97_device_count
#pragma weak ac97_claim_at
#pragma weak ac97_release_at
#pragma weak ac97_capture_claim_at
#pragma weak ac97_capture_release_at
#pragma weak ac97_capture_ready_at
#pragma weak ac97_writable_at
#pragma weak ac97_read_at
#pragma weak ac97_write_at
#pragma weak ac97_control_at
#include <stdint.h>
/* Small mount-based kernel VFS. Mount selection and descriptors belong here;
 * backing filesystems implement the operations and know no absolute paths. */
#define FD_COUNT VFS_DESCRIPTOR_COUNT
#define MOUNT_COUNT 10
struct fs_ops {
    unsigned dev; /* stable filesystem instance ID, also shared by mount aliases */
    int (*open)(const char *, unsigned, int, unsigned);
    int (*close)(int);
    int (*read)(int, void *, size_t);
    int (*write)(int, const void *, size_t);
    int (*seek)(int, size_t);
    int (*unlink)(const char *);
    int (*mkdir)(const char *, unsigned);
    int (*rmdir)(const char *);
    int (*rename)(const char *, const char *);
    int (*truncate)(const char *, size_t);
    int (*ftruncate)(int, size_t);
    int (*fstat)(int, struct ramfs_info *);
    int (*stat)(const char *, struct ramfs_info *);
    int (*readdir)(const char *, unsigned, struct ramfs_dirent *);
    int (*symlink)(const char *,const char *);
    int (*readlink)(const char *,char *,size_t);
};
struct mount { const char *path; const struct fs_ops *ops; int active; int readonly; int keep_prefix; };
struct descriptor { unsigned refs,cwd_refs; uint64_t inode; int backend_fd; unsigned flags; const struct fs_ops *ops; size_t offset; unsigned append,nonblock,sync_flags,fifo; char path[256]; uint64_t detached_id; struct ramfs_info directory; };
static struct mount mounts[MOUNT_COUNT];
static int close_ref(int fd);
static int mounted_on_disk(int mounted,int disk);
static struct descriptor fds[FD_COUNT];
static const struct fs_ops ram_ops = {
    1,
    ramfs_open_mode, ramfs_close, ramfs_read, ramfs_write, ramfs_seek, ramfs_unlink, ramfs_mkdir_mode, ramfs_rmdir, ramfs_rename, ramfs_truncate, ramfs_ftruncate, ramfs_fstat, ramfs_stat, ramfs_readdir, ramfs_symlink, ramfs_readlink
};
static int fat_open_adapter(const char *path,unsigned flags,int create,unsigned mode) {
    (void)mode;
    return fat32_vfs_open(path,flags,create);
}
static const struct fs_ops fat_ops={
    3,
    fat_open_adapter,fat32_vfs_close,fat32_vfs_read,fat32_vfs_write,fat32_vfs_seek,
    fat32_vfs_unlink,fat32_vfs_mkdir,fat32_vfs_rmdir,fat32_vfs_rename,fat32_vfs_truncate,fat32_vfs_ftruncate,fat32_vfs_fstat,fat32_vfs_stat,fat32_vfs_readdir,0,0
};
static int ex_open(const char *p,unsigned f,int c,unsigned mode){(void)mode;return exfat_vfs_open(p,f,c);}
static int iso_open(const char *p,unsigned f,int c,unsigned mode){(void)mode;return iso9660_vfs_open(p,f,c);}
static const struct fs_ops ex_ops={
    8,ex_open,exfat_vfs_close,exfat_vfs_read,exfat_vfs_write,exfat_vfs_seek,
    exfat_vfs_unlink,exfat_vfs_mkdir,exfat_vfs_rmdir,exfat_vfs_rename,exfat_vfs_truncate,exfat_vfs_ftruncate,exfat_vfs_fstat,exfat_vfs_stat,exfat_vfs_readdir,0,0
};
static const struct fs_ops iso_ops={
    9,iso_open,iso9660_vfs_close,iso9660_vfs_read,0,iso9660_vfs_seek,
    0,0,0,0,0,0,iso9660_vfs_fstat,iso9660_vfs_stat,iso9660_vfs_readdir,0,0
};
static char ex_path[256],iso_path[256];
static int ex_disk=-1,iso_disk=-1;
static char fat_mount_path[256];
static char kilofs_mount_path[256];
/* Track the backing devices independently of the mount paths so an installer
 * cannot overwrite a mounted partition or its parent disk. */
static int fat_mount_disk=-1,kilofs_mount_disk=-1;
static struct kilofs diskfs;
static int persistent_boot_allowed;
static struct kfs_block_context diskctx;
static int kfs_open_adapter(const char *p,unsigned f,int create,unsigned mode){return kfs_open(&diskfs,p,f,create,mode);}
static int kfs_close_adapter(int fd){return kfs_close(&diskfs,fd);}
static int kfs_read_adapter(int fd,void *buf,size_t n){return kfs_read(&diskfs,fd,buf,n);}
static int kfs_write_adapter(int fd,const void *buf,size_t n){return kfs_write(&diskfs,fd,buf,n);}
static int kfs_seek_adapter(int fd,size_t n){return kfs_seek(&diskfs,fd,n);}
static int kfs_unlink_adapter(const char *p){return kfs_unlink(&diskfs,p);}
static int kfs_mkdir_adapter(const char *p,unsigned mode){return kfs_mkdir(&diskfs,p,mode);}
static int kfs_rmdir_adapter(const char *p){return kfs_rmdir(&diskfs,p);}
static int kfs_rename_adapter(const char *a,const char *b){return kfs_rename(&diskfs,a,b);}
static int kfs_trunc_adapter(const char *p,size_t n){return kfs_truncate(&diskfs,p,n);}
static int kfs_ftrunc_adapter(int fd,size_t n){return kfs_ftruncate(&diskfs,fd,n);}
static void kfs_copy_info(struct ramfs_info *dst,const struct kfs_info *src){
    dst->times=src->times;dst->blocks=src->blocks;
    dst->is_dir=src->kind==KFS_KIND_DIR;dst->size=(size_t)src->size;
    dst->mode=src->mode | (src->kind==KFS_KIND_SYMLINK?0120000U:
        src->kind==KFS_KIND_FIFO?0010000U:src->kind==KFS_KIND_SOCKET?0140000U:0U);dst->uid=src->uid;dst->gid=src->gid;dst->ino=src->ino;dst->links=src->links;
}
static int kfs_fstat_adapter(int fd,struct ramfs_info *out){
    struct kfs_info in;int rc=kfs_fstat(&diskfs,fd,&in);
    if(rc<0)return rc;
    kfs_copy_info(out,&in);return 0;
}
static int kfs_stat_adapter(const char *p,struct ramfs_info *out){
    struct kfs_info in;int rc=kfs_stat(&diskfs,p,&in);
    if(rc<0)return rc;
    kfs_copy_info(out,&in);return 0;
}
static int kfs_readdir_adapter(const char *p,unsigned i,struct ramfs_dirent *out){
    struct kfs_dirent in;int rc=kfs_readdir(&diskfs,p,i,&in);if(rc!=1)return rc;
    unsigned j=0;while(in.name[j]&&j<sizeof(out->name)-1){out->name[j]=in.name[j];j++;}
    out->name[j]=0;out->is_dir=in.kind==KFS_KIND_DIR;return 1;
}
static int kfs_symlink_adapter(const char *t,const char *p){return kfs_symlink(&diskfs,t,p);}
static int kfs_readlink_adapter(const char *p,char *b,size_t n){return kfs_readlink(&diskfs,p,b,n);}
static const struct fs_ops kfs_ops={
    4,
    kfs_open_adapter,kfs_close_adapter,kfs_read_adapter,kfs_write_adapter,
    kfs_seek_adapter,kfs_unlink_adapter,kfs_mkdir_adapter,kfs_rmdir_adapter,
    kfs_rename_adapter,kfs_trunc_adapter,kfs_ftrunc_adapter,kfs_fstat_adapter,
    kfs_stat_adapter,kfs_readdir_adapter,kfs_symlink_adapter,kfs_readlink_adapter
};
/* Additional read-only KILOFS mounts. Each instance has a distinct operations
 * table, so descriptors and mount lifetime never alias the boot filesystem. */
#define EXTRA_KFS_COUNT 2
static struct kilofs *extra_fs[EXTRA_KFS_COUNT];
static struct kfs_block_context extra_ctx[EXTRA_KFS_COUNT];
static char extra_path[EXTRA_KFS_COUNT][256];
static int extra_disk[EXTRA_KFS_COUNT]={-1,-1};
#if __STDC_HOSTED__
#include <stdlib.h>
static void *fs_alloc(size_t n){return malloc(n);}
static void fs_free(void *p){free(p);}
#else
#include <kilons/heap.h>
static void *fs_alloc(size_t n){return kmalloc(n);}
static void fs_free(void *p){if(p)(void)kfree(p);}
#endif
#define EXTRA_ADAPTER(N) \
static int extra_open_##N(const char *p,unsigned f,int c,unsigned m){return kfs_open(extra_fs[N],p,f,c,m);} \
static int extra_close_##N(int f){return kfs_close(extra_fs[N],f);} \
static int extra_read_##N(int f,void *p,size_t n){return kfs_read(extra_fs[N],f,p,n);} \
static int extra_seek_##N(int f,size_t n){return kfs_seek(extra_fs[N],f,n);} \
static int extra_stat_##N(const char *p,struct ramfs_info *o){ \
    struct kfs_info s;int r=kfs_stat(extra_fs[N],p,&s);if(r<0)return r;kfs_copy_info(o,&s);return 0;} \
static int extra_fstat_##N(int f,struct ramfs_info *o){ \
    struct kfs_info s;int r=kfs_fstat(extra_fs[N],f,&s);if(r<0)return r;kfs_copy_info(o,&s);return 0;} \
static int extra_dir_##N(const char *p,unsigned i,struct ramfs_dirent *o){ \
    struct kfs_dirent s;int r=kfs_readdir(extra_fs[N],p,i,&s);if(r!=1)return r; \
    unsigned j=0;while(s.name[j] && j<sizeof o->name-1){o->name[j]=s.name[j];j++;} \
    o->name[j]=0;o->is_dir=s.kind==KFS_KIND_DIR;return 1;} \
static int extra_link_##N(const char *p,char *b,size_t n){return kfs_readlink(extra_fs[N],p,b,n);} \
static const struct fs_ops extra_ops_##N={6+N,extra_open_##N,extra_close_##N,extra_read_##N,0, \
    extra_seek_##N,0,0,0,0,0,0,extra_fstat_##N,extra_stat_##N,extra_dir_##N,0,extra_link_##N}
EXTRA_ADAPTER(0);
EXTRA_ADAPTER(1);
static const struct fs_ops *const extra_ops[EXTRA_KFS_COUNT]={&extra_ops_0,&extra_ops_1};
static int extra_index(const struct fs_ops *ops) {
    for(int i=0;i<EXTRA_KFS_COUNT;i++)if(ops==extra_ops[i])return i;
    return -1;
}

/* Device backends are optional in hosted filesystem-only tests. Strong
 * implementations are linked into the kernel. */
#include <kilons/framebuffer.h>
#include <kilons/input.h>
__attribute__((weak)) bool framebuffer_available(void){return false;}
__attribute__((weak)) bool framebuffer_claim(void){return false;}
__attribute__((weak)) void framebuffer_release(void){}
__attribute__((weak)) size_t framebuffer_size(void){return 0;}
__attribute__((weak)) bool framebuffer_info(unsigned long r,void *p){(void)r;(void)p;return false;}
__attribute__((weak)) int framebuffer_read(size_t o,void *p,size_t n){(void)o;(void)p;(void)n;return -K_ENXIO;}
__attribute__((weak)) int framebuffer_write(size_t o,const void *p,size_t n){(void)o;(void)p;(void)n;return -K_ENXIO;}
__attribute__((weak)) bool input_open(void){return false;}
__attribute__((weak)) void input_close(void){}
__attribute__((weak)) bool input_ready(void){return false;}
__attribute__((weak)) int input_read(void *p,size_t n){(void)p;(void)n;return -K_ENXIO;}
/* Device nodes. Each open description owns its claim until the
 * final close, including references inherited through fork and dup. */
#define DEV_HANDLES 64
static struct {unsigned kind,flags;size_t offset;unsigned gpu_session;bool claimed;} dev_handles[DEV_HANDLES];
static int install_handle=-1;
/* A disk under installation must not be mounted while the write claim is
 * active, including through a partition device. Called under VFS_GUARD. */
static int install_conflicts_with_mount(int block_id) {
    if(install_handle<0 || install_handle>=DEV_HANDLES ||
       !dev_handles[install_handle].claimed)return 0;
    int disk=(int)dev_handles[install_handle].kind-7;
    struct block_identity id;
    return block_id==disk || (block_identity(block_id,&id) && id.parent==(uint32_t)disk);
}
static uint32_t cred_uid,cred_gid;
/* Block device kinds occupy 7..70. Additional audio devices have their
 * own range and are exposed as dsp1/mixer1 through dsp3/mixer3. */
#define AUDIO_EXTRA 71
#define DEV_NULL 77
#define DEV_ZERO 78
static unsigned audio_count(void) {
    return ac97_device_count?ac97_device_count():(ac97_available && ac97_available()?1U:0U);
}
static int audio_kind(int k) {
    if(k==4 || k==5)return k;
    if(k>=AUDIO_EXTRA && k<AUDIO_EXTRA+6)return 4+(k-AUDIO_EXTRA)%2;
    return 0;
}
static unsigned audio_index(int k) {
    return k<AUDIO_EXTRA?0U:1U+(unsigned)(k-AUDIO_EXTRA)/2;
}
static int is_block_kind(int k) {return k>=7 && k<AUDIO_EXTRA;}
static int audio_claim(int k,int input) {
    unsigned i=audio_index(k);
    return input?(ac97_capture_claim_at?ac97_capture_claim_at(i):i==0 && ac97_capture_claim && ac97_capture_claim()):
                 (ac97_claim_at?ac97_claim_at(i):i==0 && ac97_claim && ac97_claim());
}
static void audio_release(int k,int input) {
    unsigned i=audio_index(k);
    if(input) {if(ac97_capture_release_at)ac97_capture_release_at(i);else if(ac97_capture_release)ac97_capture_release();}
    else {if(ac97_release_at)ac97_release_at(i);else if(ac97_release)ac97_release();}
}
static int audio_ready(int k,int input) {
    unsigned i=audio_index(k);
    return input?(ac97_capture_ready_at?ac97_capture_ready_at(i):ac97_capture_ready && ac97_capture_ready()):
                 (ac97_writable_at?ac97_writable_at(i):ac97_writable && ac97_writable());
}
static int audio_read(int k,void *p,size_t n) {
    return ac97_read_at?ac97_read_at(audio_index(k),p,n):ac97_capture_read?ac97_capture_read(p,n):-K_EBADF;
}
static int audio_write(int k,const void *p,size_t n) {
    return ac97_write_at?ac97_write_at(audio_index(k),p,n):ac97_write?ac97_write(p,n):-K_EBADF;
}
static int audio_control(int k,unsigned long req,void *p,int input) {
    if(ac97_control_at)return ac97_control_at(audio_index(k),req,p,input);
    return input?(ac97_capture_control?ac97_capture_control(req,p):-K_ENOTTY):
                 (ac97_control?ac97_control(req,p):-K_ENOTTY);
}
static int same(const char *a,const char *b);
static int dev_kind(const char *p) {
    const char *names[]={"","fb0","input","input/event0","dsp","mixer","gpu0"};
    if(!p)return -1;
    if(*p=='/')p++;
    if(same(p,"null"))return DEV_NULL;
    if(same(p,"zero"))return DEV_ZERO;
    for(unsigned i=0;i<7;i++) {
        unsigned j=0;while(p[j] && names[i][j] && p[j]==names[i][j])j++;
        if(!p[j] && !names[i][j])return (int)i;
    }
    for(unsigned i=1;i<audio_count() && i<4;i++) {
        char dsp[]="dsp1",mix[]="mixer1";dsp[3]=(char)('0'+i);mix[5]=(char)('0'+i);
        unsigned j=0;while(p[j] && dsp[j] && p[j]==dsp[j])j++;
        if(!p[j] && !dsp[j])return AUDIO_EXTRA+(int)(i-1)*2;
        j=0;while(p[j] && mix[j] && p[j]==mix[j])j++;
        if(!p[j] && !mix[j])return AUDIO_EXTRA+(int)(i-1)*2+1;
    }
    if(p[0]=='d' && p[1]=='i' && p[2]=='s' && p[3]=='k' && p[4]) {
        unsigned id=0,j=4;
        if(p[j]=='0' && p[j+1])return -1;
        for(;p[j];j++) {
            if(p[j]<'0' || p[j]>'9' || id>=64)return -1;
            id=id*10+(unsigned)(p[j]-'0');
        }
        if(id<block_count())return 7+(int)id;
    }
    return -1;
}
static int dev_stat_kind(int k,struct ramfs_info *out) {
    if(k<0 || !out)return -K_ENOENT;
    *out=(struct ramfs_info){0};
    out->is_dir=(k==0 || k==2);out->mode=out->is_dir?0555U:(0020000U|0660U);
    /* Raw input and framebuffer access belong to the local session.
     * Keep other users out of these exclusive devices. */
    if(!out->is_dir){out->uid=KILONS_SESSION_UID;out->gid=KILONS_SESSION_GID;}
    if(k==DEV_NULL || k==DEV_ZERO){out->uid=0;out->gid=0;out->mode=0020666U;}
    out->ino=(unsigned)k+1;out->links=1;out->size=k==1?framebuffer_size():0;
    if(is_block_kind(k)) {
        uint64_t sectors;bool writable;
        if(!block_info(k-7,&sectors,&writable) || sectors>SIZE_MAX/512)return -K_EIO;
        struct block_identity id;
        bool install=block_identity(k-7,&id) && (id.flags&BLOCK_ID_INSTALLABLE);
        out->mode=0060000U|(install?0600U:0440U);out->uid=0;out->gid=0;
        out->size=(size_t)sectors*512;out->blocks=sectors>UINT32_MAX?UINT32_MAX:(unsigned)sectors;
    }
    return 0;
}
static int dev_stat(const char *p,struct ramfs_info *out) {
    return dev_stat_kind(dev_kind(p),out);
}
static int dev_open(const char *p,unsigned flags,int create,unsigned mode) {
    (void)create;(void)mode;
    int k=dev_kind(p),ak=audio_kind(k);
    if(k!=1 && k!=3 && k!=6 && k!=DEV_NULL && k!=DEV_ZERO && !ak && !is_block_kind(k))return -K_ENOENT;
    if(is_block_kind(k) && (flags&VFS_WRITE)) {
        struct block_identity id;
        if(cred_uid || !block_identity(k-7,&id) || !(id.flags&BLOCK_ID_INSTALLABLE))return -K_EROFS;
    }
    if(k==6 && (!virtio_gpu_session_open || !(flags&VFS_WRITE)))return -K_ENXIO;
    if(ak && audio_index(k)>=audio_count())return -K_ENXIO;
    if(ak==4 && (!!(flags&VFS_READ)==!!(flags&VFS_WRITE)))return -K_EACCES;
    if(k==1 && !framebuffer_available())return -K_ENXIO;
    if(k==3 && (flags&VFS_WRITE))return -K_EACCES;
    for(unsigned i=0;i<DEV_HANDLES;i++)if(!dev_handles[i].kind) {
        int gpu_session=0;
        if(k==6) {gpu_session=virtio_gpu_session_open();if(gpu_session<0)return gpu_session;}
        if(k==1 && (flags&VFS_WRITE) && !framebuffer_claim())return -K_EBUSY;
        if(k==3 && !input_open())return -K_EBUSY;
        if(ak==4 && (flags&VFS_READ) && !audio_claim(k,1))return -K_EBUSY;
        if(ak==4 && (flags&VFS_WRITE) && !audio_claim(k,0))return -K_EBUSY;
        dev_handles[i].gpu_session=(unsigned)gpu_session;
        dev_handles[i].kind=(unsigned)k;dev_handles[i].flags=flags;dev_handles[i].offset=0;dev_handles[i].claimed=false;
        return (int)i;
    }
    return -K_ENFILE;
}
static bool dev_valid(int fd){return fd>=0 && fd<DEV_HANDLES && dev_handles[fd].kind;}
static int dev_close(int fd) {
    if(!dev_valid(fd))return -K_EBADF;
    if(dev_handles[fd].kind==1 && (dev_handles[fd].flags&VFS_WRITE))framebuffer_release();
    if(dev_handles[fd].kind==3)input_close();
    if(dev_handles[fd].kind==6 && virtio_gpu_session_close)virtio_gpu_session_close(dev_handles[fd].gpu_session);
    if(audio_kind(dev_handles[fd].kind)==4)audio_release(dev_handles[fd].kind,!!(dev_handles[fd].flags&VFS_READ));
    if(dev_handles[fd].claimed)install_handle=-1;
    dev_handles[fd].kind=0;dev_handles[fd].claimed=false;return 0;
}
static int dev_read(int fd,void *p,size_t n) {
    if(!dev_valid(fd))return -K_EBADF;
    if(dev_handles[fd].kind==DEV_NULL)return 0;
    if(dev_handles[fd].kind==DEV_ZERO){
        if(n>0x7fffffffU)n=0x7fffffffU;
        for(size_t i=0;i<n;i++)((unsigned char *)p)[i]=0;
        return (int)n;
    }
    if(is_block_kind(dev_handles[fd].kind)) {
        if(!(dev_handles[fd].flags&VFS_READ))return -K_EBADF;
        int disk=(int)dev_handles[fd].kind-7;
        uint64_t sectors;bool writable;
        if(!block_info(disk,&sectors,&writable) || sectors>SIZE_MAX/512)return -K_EIO;
        size_t total=(size_t)sectors*512,off=dev_handles[fd].offset,done=0;
        uint8_t sector[512],*dst=p;
        if(off>=total)return 0;
        if(n>total-off)n=total-off;
        if(n>0x7fffffffU)n=0x7fffffffU;
        while(done<n) {
            if(!block_read(disk,(off+done)/512,sector))break;
            size_t start=(off+done)%512,take=512-start;
            if(take>n-done)take=n-done;
            for(size_t j=0;j<take;j++)dst[done+j]=sector[start+j];
            done+=take;
        }
        dev_handles[fd].offset+=done;
        return done?(int)done:n?-K_EIO:0;
    }
    if(audio_kind(dev_handles[fd].kind)==4)
        return (dev_handles[fd].flags&VFS_READ)?audio_read(dev_handles[fd].kind,p,n):-K_EBADF;
    if(audio_kind(dev_handles[fd].kind)==5 || dev_handles[fd].kind==6)return -K_EBADF;
    int rc=dev_handles[fd].kind==1?framebuffer_read(dev_handles[fd].offset,p,n):input_read(p,n);
    if(rc>0 && dev_handles[fd].kind==1)dev_handles[fd].offset+=(size_t)rc;
    return rc;
}
static int dev_write(int fd,const void *p,size_t n) {
    if(!dev_valid(fd))return -K_EBADF;
    if(dev_handles[fd].kind==DEV_NULL || dev_handles[fd].kind==DEV_ZERO)
        return n>0x7fffffffU?0x7fffffff:(int)n;
    if(audio_kind(dev_handles[fd].kind)==4)
        return (dev_handles[fd].flags&VFS_WRITE)?audio_write(dev_handles[fd].kind,p,n):-K_EBADF;
    if(is_block_kind(dev_handles[fd].kind)) {
        if(!dev_handles[fd].claimed || !(dev_handles[fd].flags&VFS_WRITE))return -K_EACCES;
        if((dev_handles[fd].offset%512) || (n%512) || n>0x7fffffffU)return -K_EINVAL;
        int disk=(int)dev_handles[fd].kind-7;
        uint64_t sectors;bool writable;
        size_t off=dev_handles[fd].offset,done=0;
        if(!block_info(disk,&sectors,&writable) || !writable || off/512>sectors ||
           n/512>sectors-off/512)return -K_EINVAL;
        const uint8_t *src=p;
        while(done<n && block_write(disk,(off+done)/512,src+done))done+=512;
        dev_handles[fd].offset+=done;
        return done?(int)done:n?-K_EIO:0;
    }
    if(dev_handles[fd].kind!=1)return -K_EBADF;
    int rc=framebuffer_write(dev_handles[fd].offset,p,n);
    if(rc>0)dev_handles[fd].offset+=(size_t)rc;
    return rc;
}
static int dev_seek(int fd,size_t offset) {
    if(!dev_valid(fd))return -K_EBADF;
    if(dev_handles[fd].kind==DEV_NULL || dev_handles[fd].kind==DEV_ZERO){dev_handles[fd].offset=offset;return 0;}
    if(is_block_kind(dev_handles[fd].kind)) {
        struct ramfs_info info;
        if(dev_stat_kind((int)dev_handles[fd].kind,&info)<0 || offset>info.size)return -K_EINVAL;
        dev_handles[fd].offset=offset;return 0;
    }
    if(dev_handles[fd].kind!=1)return -K_ESPIPE;
    if(offset>framebuffer_size())return -K_EINVAL;
    dev_handles[fd].offset=offset;return 0;
}
static int dev_fstat(int fd,struct ramfs_info *out) {
    if(!dev_valid(fd))return -K_EBADF;
    return dev_stat_kind((int)dev_handles[fd].kind,out);
}
static int dev_readdir(const char *p,unsigned i,struct ramfs_dirent *out) {
    int k=dev_kind(p);const char *name=NULL;
    if(k==0)name=i==0?"fb0":i==1?"input":i==2?"dsp":i==3?"mixer":i==4?"gpu0":NULL;
    if(k==2)name=i==0?"event0":NULL;
    if(k==0 && i>=5 && i-5<block_count()) {
        unsigned id=i-5;char digits[12];unsigned n=0;
        do {digits[n++]=(char)('0'+id%10);id/=10;}while(id);
        const char prefix[]="disk";
        for(unsigned j=0;j<4;j++)out->name[j]=prefix[j];
        for(unsigned j=0;j<n;j++)out->name[4+j]=digits[n-1-j];
        out->name[4+n]=0;out->is_dir=0;return 1;
    }
    if(k==0 && i>=5+block_count()) {
        unsigned j=i-5-block_count(),extra=audio_count()>1?(audio_count()>4?3:audio_count()-1)*2:0;
        if(j>=extra){
            name=j==extra?"null":j==extra+1?"zero":NULL;
            if(!name)return 0;
        } else {
        unsigned index=1+j/2;
        if(index>=audio_count() || index>=4)return 0;
        const char *prefix=j%2?"mixer":"dsp";unsigned n=0;
        while(prefix[n]){out->name[n]=prefix[n];n++;}
        out->name[n++]=(char)('0'+index);out->name[n]=0;out->is_dir=0;return 1;
        }
    }
    if(!name)return 0;
    unsigned n=0;while(name[n]){out->name[n]=name[n];n++;}out->name[n]=0;
    out->is_dir=k==0 && i==1;return 1;
}
static const struct fs_ops dev_ops={5,dev_open,dev_close,dev_read,dev_write,dev_seek,
    0,0,0,0,0,0,dev_fstat,dev_stat,dev_readdir,0,0};
static int same(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}
/* Canonicalize absolute paths; reject escaping above / and bounded overflow.
 * This helper only performs lexical normalization. */
static int canonical(const char *path, char *out, size_t cap) {
    if (!path || path[0] != '/' || cap < 2) return -1;
    size_t n = 1;
    out[0] = '/'; out[1] = 0;
    while (*path) {
        while (*path == '/') path++;
        if (!*path) break;
        const char *start = path;
        while (*path && *path != '/') path++;
        size_t len = (size_t)(path - start);
        if (len == 1 && start[0] == '.') continue;
        if (len == 2 && start[0] == '.' && start[1] == '.') {
            if (n > 1) {
                while (n > 1 && out[n-1] != '/') n--;
                if (n > 1) n--;
                out[n] = 0;
            }
            continue;
        }
        if (n + (n > 1 ? 1U : 0U) + len >= cap) return -1;
        if (n > 1) out[n++] = '/';
        for (size_t i=0;i<len;i++) out[n++] = start[i];
        out[n] = 0;
    }
    return 0;
}
int vfs_normalize(const char *path,char *out,size_t capacity) {
    return canonical(path,out,capacity);
}
static size_t mount_match(const char *path, const char *mount_path) {
    size_t n = 0;
    while (mount_path[n] && path[n] == mount_path[n]) n++;
    if (mount_path[n]) return 0;
    if (n == 1 && mount_path[0] == '/') return n;
    return path[n] == 0 || path[n] == '/' ? n : 0;
}
static const struct mount *resolve(const char *path, const char **relative) {
    const struct mount *best = 0;
    size_t longest = 0;
    for (int i=0;i<MOUNT_COUNT;i++) if (mounts[i].active) {
        size_t n = mount_match(path, mounts[i].path);
        if (n > longest) { longest = n; best = &mounts[i]; }
    }
    if (!best) return 0;
    const char *p = best->keep_prefix ? path : path + longest;
    if (*p == '/') p++;
    *relative = p;
    return best;
}
static int mount_fs(const char *path, const struct fs_ops *ops) {
    if (!path || !ops || path[0] != '/') return -1;
    for (int i=0;i<MOUNT_COUNT;i++) if (mounts[i].active && same(mounts[i].path,path)) return -1;
    for (int i=0;i<MOUNT_COUNT;i++) if (!mounts[i].active) {
        mounts[i].path=path; mounts[i].ops=ops; mounts[i].active=1; mounts[i].readonly=0;mounts[i].keep_prefix=0;
        return 0;
    }
    return -1;
}
/* A bounded, allocation-free dentry and inode metadata cache. The backing
 * filesystem owns authoritative inodes and file data. All namespace/data
 * mutations invalidate cached metadata, including aliases after rename. */
#define DENTRY_SLOTS 512U
struct dentry_cache {
    const struct mount *mnt;
    char path[256];
    struct ramfs_info info;
    int valid;
};
static struct dentry_cache dentry_cache[DENTRY_SLOTS];

static int last_errno;
/* The kernel dispatcher holds the global SMP lock while accessing VFS.
 * This nested guard also masks local interrupts during VFS updates. */
struct vfs_guard { int unused; };
static unsigned vfs_guard_depth;
#if !__STDC_HOSTED__
static uint64_t vfs_guard_flags;
#endif
static struct vfs_guard vfs_guard_enter(void){
    struct vfs_guard guard={0};
    if(vfs_guard_depth++==0){
#if !__STDC_HOSTED__
        vfs_guard_flags=kilons_irq_save();
#endif
    }
    return guard;
}
static void vfs_guard_leave(struct vfs_guard *guard){
    (void)guard;
    if(vfs_guard_depth && --vfs_guard_depth==0){
#if !__STDC_HOSTED__
        kilons_irq_restore(vfs_guard_flags);
#endif
    }
}
/* Evaluate the result before restoring the previous interrupt state. */
#define VFS_GUARD struct vfs_guard vfs_guard_scope = vfs_guard_enter()
#define VFS_RETURN(value) do { __typeof__(value) vfs_result_ = (value); \
    vfs_guard_leave(&vfs_guard_scope); return vfs_result_; } while (0)
#define VFS_RETURN_VOID() do { vfs_guard_leave(&vfs_guard_scope); return; } while (0)

static int fail(int err) {last_errno=err;return -1;}
/* Backends use -1 for an unspecified failure and negative K_errno values
 * when they know the exact cause. Preserve the latter at the VFS boundary. */
static int backend_errno(int rc,int fallback) {
    return rc<-1?-rc:fallback;
}
int vfs_errno(void) {return last_errno;}
void vfs_set_credentials(uint32_t uid,uint32_t gid) {
    VFS_GUARD;
    cred_uid=uid;cred_gid=gid;ramfs_set_identity(uid,gid);
    diskfs.uid=uid;diskfs.gid=gid;
    for(unsigned i=0;i<EXTRA_KFS_COUNT;i++)if(extra_fs[i]){
        extra_fs[i]->uid=uid;extra_fs[i]->gid=gid;
    }

    vfs_guard_leave(&vfs_guard_scope);
}
static void cache_invalidate(void) {
    for(unsigned i=0;i<DENTRY_SLOTS;i++)dentry_cache[i].valid=0;
}
static void copy_path(char *dst,const char *src) {
    unsigned i=0;while(src[i] && i<255){dst[i]=src[i];i++;}dst[i]=0;
}
static unsigned path_hash(const char *path) {
    uint32_t hash=2166136261U;
    while(*path){hash^=(unsigned char)*path++;hash*=16777619U;}
    return hash;
}
static int raw_stat(const char *full,struct ramfs_info *info) {
    const char *relative;const struct mount *mnt=resolve(full,&relative);
    if(!mnt || !mnt->ops->stat)return -1;
    struct dentry_cache *entry=&dentry_cache[path_hash(full)&(DENTRY_SLOTS-1)];
    if(entry->valid && entry->mnt==mnt && same(entry->path,full)){
        *info=entry->info;return 0;
    }
    int rc=mnt->ops->stat(relative,info);
    if(rc<0)return rc;
    entry->mnt=mnt;entry->info=*info;copy_path(entry->path,full);entry->valid=1;
    return 0;
}
/* Evaluate R/W/X with standard owner, group, other bits. Root bypasses
 * ordinary R/W checks, but executing still requires at least one X bit. */
static int permitted(const struct ramfs_info *info,unsigned mask) {
    if(cred_uid==0) return !(mask&1U) || (info->mode&0111U);
    unsigned bits=cred_uid==info->uid?(info->mode>>6):cred_gid==info->gid?(info->mode>>3):info->mode;
    return (bits&mask)==mask;
}
static int parent_permission(const char *full,unsigned mask) {
    char parent[256];copy_path(parent,full);
    unsigned n=0;while(parent[n])n++;
    while(n>1 && parent[n-1]!='/')n--;
    if(n>1)parent[n-1]=0;else {parent[0]='/';parent[1]=0;}
    struct ramfs_info info;
    return raw_stat(parent,&info)==0 && info.is_dir && permitted(&info,mask);
}
/* In a sticky directory (e.g. /tmp), removal and rename require root,
 * ownership of the directory, or ownership of the entry. Merely having
 * write permission on /tmp must not allow deleting another user's file. */
static int sticky_denied(const char *full,const struct ramfs_info *target) {
    char parent[256];copy_path(parent,full);
    unsigned n=0;while(parent[n])n++;
    while(n>1 && parent[n-1]!='/')n--;
    if(n>1)parent[n-1]=0;else {parent[0]='/';parent[1]=0;}
    struct ramfs_info dir;
    if(raw_stat(parent,&dir)<0)return 1;
    return (dir.mode&01000U) && cred_uid!=0 && cred_uid!=dir.uid && cred_uid!=target->uid;
}
static int sticky_destination_denied(const char *full,const struct ramfs_info *source) {
    char parent[256];copy_path(parent,full);
    unsigned n=0;while(parent[n])n++;
    while(n>1 && parent[n-1]!='/')n--;
    if(n>1)parent[n-1]=0;else {parent[0]='/';parent[1]=0;}
    struct ramfs_info dir;
    if(raw_stat(parent,&dir)<0)return 1;
    return (dir.mode&01000U) && cred_uid!=0 &&
           cred_uid!=dir.uid && cred_uid!=source->uid;
}
/* Component-by-component traversal matters: /missing/../good must not
 * silently bypass a nonexistent directory; /file/../good is ENOTDIR.
 * A user-level relative pathname has already been joined to its CWD. */
enum final_link { FOLLOW, LINK_ITSELF, ENTRY };
static int walk_at(struct vfs_base base,const char *path,char *out,int allow_missing_leaf,int *exists,enum final_link policy) {
    char expanded[256];
    unsigned hops=0;
    if(exists)*exists=1;
    if(!path || !*path)return fail(K_ENOENT);
    char full[256];
    const char *p=path;
    size_t n;
    struct ramfs_info cur;
    int granted=base.search;
    if(*p=='/') {
root:
        full[0]='/';full[1]=0;
        granted=0;
    } else {
        if(!base.dir)return fail(K_EINVAL);
        copy_path(full,base.dir);
    }
    n=0;while(full[n])n++;
    int rc=raw_stat(full,&cur);if(rc<0)return fail(backend_errno(rc,K_ENOENT));
    while(*p) {
        while(*p=='/')p++;
        if(!*p)break;
        const char *start=p;while(*p && *p!='/')p++;
        size_t len=(size_t)(p-start);
        const char *next=p;while(*next=='/')next++;
        int last=!*next;
        if(!cur.is_dir)return fail(K_ENOTDIR);
        if(!granted && !permitted(&cur,1U))return fail(K_EACCES);
        if(len==1 && start[0]=='.')continue;
        if(len==2 && start[0]=='.' && start[1]=='.') {
            granted=0;
            if(n>1) {while(n>1 && full[n-1]!='/')n--;if(n>1)n--;full[n]=0;}
            rc=raw_stat(full,&cur);if(rc<0)return fail(backend_errno(rc,K_ENOENT));
            continue;
        }
        if(len>127 || n+(n>1?1U:0U)+len>=sizeof(full))return fail(K_ENAMETOOLONG);
        size_t parent_len=n;
        if(n>1)full[n++]='/';
        for(size_t i=0;i<len;i++)full[n++]=start[i];
        full[n]=0;
        int rc=raw_stat(full,&cur);
        if(rc==0 && (cur.mode&0170000)==0120000) {
            /* A trailing slash requires directory resolution, so it follows
             * the final symlink even for entry-oriented operations. */
            if(!last || *p || policy==FOLLOW) {
                if(++hops>40)return fail(K_ELOOP);
                char target[256], joined[256];
                const char *relative;
                const struct mount *mnt=resolve(full,&relative);
                if(!mnt || !mnt->ops->readlink)return fail(K_EIO);
                int bytes=mnt->ops->readlink(relative,target,sizeof target);
                if(bytes<0)return fail(backend_errno(bytes,K_EIO));
                if(!bytes || bytes>=(int)sizeof target)return fail(K_EIO);
                for(int i=0;i<bytes;i++)if(!target[i])return fail(K_EIO);
                size_t at=0;
                if(at+(size_t)bytes>=sizeof joined)return fail(K_ENAMETOOLONG);
                for(int i=0;i<bytes;i++)joined[at++]=target[i];
                while(*p) {
                    if(at+1>=sizeof joined)return fail(K_ENAMETOOLONG);
                    joined[at++]=*p++;
                }
                joined[at]=0;
                copy_path(expanded,joined);
                p=expanded;
                if(*p=='/')goto root;
                n=parent_len;full[n]=0;
                rc=raw_stat(full,&cur);if(rc<0)return fail(backend_errno(rc,K_ENOENT));
                continue;
            }
        }
        granted=0;
        if(rc<0) {
            if(rc<-1 && rc!=-K_ENOENT)return fail(-rc);
            if(last && allow_missing_leaf) {
                /* A trailing slash requires a directory: mkdir may create
                 * that missing directory, but open(O_CREAT) cannot create
                 * a regular file with a trailing slash. */
                if(*p && allow_missing_leaf!=2)return fail(K_ENOTDIR);
                copy_path(out,full);if(exists)*exists=0;return 0;
            }
            return fail(K_ENOENT);
        }
    }
    if(p[-1]=='/' && !cur.is_dir)return fail(K_ENOTDIR);
    copy_path(out,full);return 0;
}
static int walk(const char *path,char *out,int missing,int *exists,enum final_link policy) {
    return walk_at((struct vfs_base){0},path,out,missing,exists,policy);
}
static int checked(const char *path,char *out,int missing,int *exists) {
    return walk(path,out,missing,exists,FOLLOW);
}
int vfs_resolve_path(const char *path,char out[256]) {
    VFS_GUARD;
    VFS_RETURN(checked(path,out,0,0));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_resolve_from(struct vfs_base base,const char *path,char out[256]) {
    VFS_GUARD;
    VFS_RETURN(walk_at(base,path,out,0,0,FOLLOW));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_readlink_from(struct vfs_base base,const char *path,char *buf,size_t size) {
    VFS_GUARD;
    char full[256];
    if(!buf&&size)VFS_RETURN(fail(K_EFAULT));
    if(walk_at(base,path,full,0,0,LINK_ITSELF)<0)VFS_RETURN(-1);
    const char *relative;
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || !mnt->ops->readlink)VFS_RETURN(fail(K_EINVAL));
    int rc=mnt->ops->readlink(relative,buf,size);
    VFS_RETURN(rc<0?fail(backend_errno(rc,K_EIO)):rc);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_readlink(const char *path,char *buf,size_t size) {
    return vfs_readlink_from((struct vfs_base){0},path,buf,size);
}
int vfs_symlink_from(struct vfs_base base,const char *target,const char *path) {
    VFS_GUARD;
    char full[256];
    int exists;
    if(!target)VFS_RETURN(fail(K_EFAULT));
    if(walk_at(base,path,full,1,&exists,ENTRY)<0)VFS_RETURN(-1);
    if(exists)VFS_RETURN(fail(K_EEXIST));
    if(!parent_permission(full,2U))VFS_RETURN(fail(K_EACCES));
    const char *relative;
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || mnt->readonly)VFS_RETURN(fail(K_EROFS));
    if(!mnt->ops->symlink)VFS_RETURN(fail(K_ENOTSUP));
    int rc=mnt->ops->symlink(target,relative);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    cache_invalidate();
    VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_symlink(const char *target,const char *path) {
    return vfs_symlink_from((struct vfs_base){0},target,path);
}
/* Reject aliases of a mounted disk or its parent before claiming a backend. */
static int disk_in_use(int disk) {
    int used[6]={fat_mount_disk,kilofs_mount_disk,ex_disk,iso_disk,extra_disk[0],extra_disk[1]};
    for(unsigned i=0;i<6;i++)
        if(used[i]>=0 && (mounted_on_disk(used[i],disk) || mounted_on_disk(disk,used[i])))return 1;
    return 0;
}
static int mount_readonly_fs(const char *path,int disk,int ex) {
    VFS_GUARD;
    if(cred_uid!=0)VFS_RETURN(fail(K_EACCES));
    if(install_conflicts_with_mount(disk) || disk_in_use(disk))VFS_RETURN(fail(K_EBUSY));
    char full[256];struct ramfs_info info;
    if(checked(path,full,0,0)<0)VFS_RETURN(-1);
    int rc=raw_stat(full,&info);if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_ENOENT)));
    if(!info.is_dir)VFS_RETURN(fail(K_ENOTDIR));
    for(unsigned i=0;i<MOUNT_COUNT;i++)
        if(mounts[i].active && same(mounts[i].path,full))VFS_RETURN(fail(K_EEXIST));
    char *dst=ex?ex_path:iso_path;
    if(dst[0])VFS_RETURN(fail(K_EEXIST));
    rc=ex?exfat_vfs_attach(disk):iso9660_vfs_attach(disk);
    if(rc<0)VFS_RETURN(fail(K_EINVAL));
    copy_path(dst,full);
    if(mount_fs(dst,ex?&ex_ops:&iso_ops)<0) {
        dst[0]=0;if(ex)exfat_vfs_detach();else iso9660_vfs_detach();
        VFS_RETURN(fail(K_ENOSPC));
    }
    if(ex)ex_disk=disk;else iso_disk=disk;
    for(unsigned i=0;i<MOUNT_COUNT;i++)
        if(mounts[i].active && mounts[i].ops==(ex?&ex_ops:&iso_ops))mounts[i].readonly=ex?!exfat_vfs_writable():1;
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_mount_exfat(const char *path,int disk){return mount_readonly_fs(path,disk,1);}
int vfs_mount_iso9660(const char *path,int disk){return mount_readonly_fs(path,disk,0);}
int vfs_mount_fat32(const char *path,int block_id) {
    VFS_GUARD;
    if(cred_uid!=0)VFS_RETURN(fail(K_EACCES));
    if(install_conflicts_with_mount(block_id))VFS_RETURN(fail(K_EBUSY));
    char full[256];struct ramfs_info info;
    if(checked(path,full,0,0)<0)VFS_RETURN(-1);
    int rc=raw_stat(full,&info);if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_ENOENT)));
    if(!info.is_dir)VFS_RETURN(fail(K_ENOTDIR));
    if(fat_mount_path[0])VFS_RETURN(fail(K_EEXIST));
    if(disk_in_use(block_id))VFS_RETURN(fail(K_EBUSY));
    if(fat32_vfs_attach(block_id)<0)VFS_RETURN(fail(K_EINVAL));
    copy_path(fat_mount_path,full);
    if(mount_fs(fat_mount_path,&fat_ops)<0){fat_mount_path[0]=0;VFS_RETURN(fail(K_ENOSPC));}
    for(unsigned i=0;i<MOUNT_COUNT;i++)
        if(mounts[i].active && mounts[i].ops==&fat_ops)mounts[i].readonly=!fat32_vfs_writable();
    fat_mount_disk=block_id;
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
static int slot(int fd) { return fd>=3 && fd<3+FD_COUNT && fds[fd-3].refs; }
/* Normal mounts are read-only. Tests may use the registered RAM disk;
 * persistent writes require the explicit boot path and a flushable device. */
static int mount_kilofs(const char *path,int block_id,int writable,int persistent,
                        int *recovered,int recover){
    VFS_GUARD;
    char full[256];struct ramfs_info info;
    if(cred_uid!=0)VFS_RETURN(fail(K_EACCES));
    if(install_conflicts_with_mount(block_id))VFS_RETURN(fail(K_EBUSY));
    if(checked(path,full,0,0)<0)VFS_RETURN(-1);
    int rc=raw_stat(full,&info);if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_ENOENT)));
    if(!info.is_dir)VFS_RETURN(fail(K_ENOTDIR));
    if(kilofs_mount_path[0])VFS_RETURN(fail(K_EEXIST));
    if(disk_in_use(block_id))VFS_RETURN(fail(K_EBUSY));
    if(writable && !persistent && !block_is_test_ramdisk(block_id))VFS_RETURN(fail(K_EROFS));
    struct kfs_device dev;
    rc=kfs_bind_block(&dev,&diskctx,block_id,writable);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    /* Verify device durability before allowing a writable mount. */
    if(writable && !block_flush(block_id))VFS_RETURN(fail(K_EIO));
    if(recover==2) {
        /* A read-only fallback is safe only when the complete tree and
         * allocation maps agree. Never mark a dirty volume clean here. */
        rc=kfs_mount_check(&diskfs,dev,1);
        if(rc==0) {
            unsigned errors=0;int structural=0;
            rc=kfs_fsck_assess(&diskfs,&errors,&structural);
            if(rc<0 || errors || structural) {
                (void)kfs_unmount(&diskfs);
                if(rc==0)rc=-K_EIO;
            } else if(recovered)*recovered=2;
        }
    } else if(recover) {
        rc=kfs_mount_recover(&diskfs,dev,recovered);
    } else {
        int readonly=1;
        if(writable)readonly=0;
        rc=kfs_mount(&diskfs,dev,readonly);
    }
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    copy_path(kilofs_mount_path,full);
    if(mount_fs(kilofs_mount_path,&kfs_ops)<0){
        kilofs_mount_path[0]=0;
        (void)kfs_unmount(&diskfs);
        VFS_RETURN(fail(K_ENOSPC));
    }
    for(int i=0;i<MOUNT_COUNT;i++)if(mounts[i].active&&mounts[i].ops==&kfs_ops)
        mounts[i].readonly=!writable;
    kilofs_mount_disk=block_id;
    persistent_boot_allowed=persistent && writable;
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_mount_kilofs(const char *path,int block_id,int rw_test_ramdisk) {
    return mount_kilofs(path,block_id,!!rw_test_ramdisk,0,0,0);
}
int vfs_mount_kilofs_persistent(const char *path,int block_id) {
    return mount_kilofs(path,block_id,1,1,0,0);
}
int vfs_mount_kilofs_boot(const char *path,int block_id,int *recovered) {
    if(recovered)*recovered=0;
    if(mount_kilofs(path,block_id,1,1,recovered,1)==0)return 0;
    /* Some firmware exposes a disk without a durable flush operation.
     * Permit a checked read-only root so that recovery tools can run. */
    return mount_kilofs(path,block_id,0,0,recovered,2);
}
int vfs_mount_kilofs_extra(const char *path,int block_id) {
    VFS_GUARD;
    if(cred_uid!=0)VFS_RETURN(fail(K_EACCES));
    if(install_conflicts_with_mount(block_id))VFS_RETURN(fail(K_EBUSY));
    if(block_id<0)VFS_RETURN(fail(K_EINVAL));
    if(disk_in_use(block_id))VFS_RETURN(fail(K_EBUSY));
    int existing[2+EXTRA_KFS_COUNT]={fat_mount_disk,kilofs_mount_disk};
    for(unsigned i=0;i<EXTRA_KFS_COUNT;i++)existing[2+i]=extra_disk[i];
    for(unsigned i=0;i<2+EXTRA_KFS_COUNT;i++)
        if(existing[i]>=0 && (mounted_on_disk(existing[i],block_id) ||
                              mounted_on_disk(block_id,existing[i])))VFS_RETURN(fail(K_EBUSY));
    char full[256];struct ramfs_info info;
    if(checked(path,full,0,0)<0)VFS_RETURN(-1);
    int rc=raw_stat(full,&info);if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_ENOENT)));
    if(!info.is_dir)VFS_RETURN(fail(K_ENOTDIR));
    for(unsigned i=0;i<MOUNT_COUNT;i++)
        if(mounts[i].active && same(mounts[i].path,full))VFS_RETURN(fail(K_EEXIST));
    int slot=0;
    while(slot<EXTRA_KFS_COUNT && extra_fs[slot])slot++;
    if(slot==EXTRA_KFS_COUNT)VFS_RETURN(fail(K_ENOSPC));
    struct kilofs *fs=fs_alloc(sizeof *fs);if(!fs)VFS_RETURN(fail(K_ENOMEM));
    /* kfs_mount checks the previous mount state before resetting the object. */
    unsigned char *bytes=(unsigned char *)fs;
    for(size_t i=0;i<sizeof *fs;i++)bytes[i]=0;
    struct kfs_device dev;
    rc=kfs_bind_block(&dev,&extra_ctx[slot],block_id,0);
    if(rc>=0)rc=kfs_mount(fs,dev,1);
    if(rc<0){fs_free(fs);VFS_RETURN(fail(backend_errno(rc,K_EIO)));}
    fs->uid=cred_uid;fs->gid=cred_gid;
    copy_path(extra_path[slot],full);
    if(mount_fs(extra_path[slot],extra_ops[slot])<0){
        (void)kfs_unmount(fs);fs_free(fs);extra_path[slot][0]=0;VFS_RETURN(fail(K_ENOSPC));
    }
    extra_fs[slot]=fs;extra_disk[slot]=block_id;
    for(unsigned i=0;i<MOUNT_COUNT;i++)
        if(mounts[i].active && mounts[i].ops==extra_ops[slot])mounts[i].readonly=1;
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
/* Only detachable, explicitly mounted disk filesystems are accepted.
 * Root, boot aliases, device mounts and volatile filesystems stay pinned. */
int vfs_umount(const char *path) {
    VFS_GUARD;
    char full[256];
    if(cred_uid!=0)VFS_RETURN(fail(K_EACCES));
    if(checked(path,full,0,0)<0)VFS_RETURN(-1);
    struct mount *m=NULL;
    for(unsigned i=0;i<MOUNT_COUNT;i++)
        if(mounts[i].active && same(mounts[i].path,full)) {m=&mounts[i];break;}
    if(!m)VFS_RETURN(fail(K_ENOENT));
    int extra=extra_index(m->ops);
    if(extra>=0){
        for(unsigned i=0;i<MOUNT_COUNT;i++)
            if(&mounts[i]!=m && mounts[i].active && mount_match(mounts[i].path,full))VFS_RETURN(fail(K_EBUSY));
        for(unsigned i=0;i<FD_COUNT;i++)
            if(fds[i].refs && fds[i].ops==m->ops)VFS_RETURN(fail(K_EBUSY));
        int rc=kfs_unmount(extra_fs[extra]);
        if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
        m->active=0;fs_free(extra_fs[extra]);extra_fs[extra]=NULL;
        extra_disk[extra]=-1;extra_path[extra][0]=0;
        cache_invalidate();last_errno=0;VFS_RETURN(0);
    }
    if(m->ops==&ex_ops || m->ops==&iso_ops) {
        for(unsigned i=0;i<MOUNT_COUNT;i++)
            if(&mounts[i]!=m && mounts[i].active && mount_match(mounts[i].path,full))VFS_RETURN(fail(K_EBUSY));
        for(unsigned i=0;i<FD_COUNT;i++)if(fds[i].refs && fds[i].ops==m->ops)VFS_RETURN(fail(K_EBUSY));
        if(m->ops==&ex_ops){if(exfat_vfs_sync()<0 || exfat_vfs_detach()<0)VFS_RETURN(fail(K_EIO));ex_disk=-1;ex_path[0]=0;}
        else {iso9660_vfs_detach();iso_disk=-1;iso_path[0]=0;}
        m->active=0;cache_invalidate();last_errno=0;VFS_RETURN(0);
    }
    if((m->ops!=&fat_ops && m->ops!=&kfs_ops) ||
       same(full,"/") || !same(m->path,m->ops==&fat_ops?fat_mount_path:kilofs_mount_path))
        VFS_RETURN(fail(K_EBUSY));
    for(unsigned i=0;i<MOUNT_COUNT;i++)
        if(&mounts[i]!=m && mounts[i].active && mount_match(mounts[i].path,full))
            VFS_RETURN(fail(K_EBUSY));
    for(unsigned i=0;i<FD_COUNT;i++)
        if(fds[i].refs && fds[i].ops==m->ops)VFS_RETURN(fail(K_EBUSY));
    if(m->ops==&kfs_ops) {
        int rc=kfs_unmount(&diskfs);
        if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
        kilofs_mount_path[0]=0;kilofs_mount_disk=-1;persistent_boot_allowed=0;
    } else {
        if(fat32_vfs_sync()<0 || fat32_vfs_detach()<0)VFS_RETURN(fail(K_EIO));
        fat_mount_path[0]=0;fat_mount_disk=-1;
    }
    m->active=0;cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
/* Reject missing or incompatible boot programs before changing either
 * mount. The ELF loader still validates every segment before execution. */
static int boot_program(const char *path) {
    struct kfs_info info;
    unsigned char h[24];
    if(kfs_stat(&diskfs,path,&info)<0 || info.kind!=KFS_KIND_FILE ||
       !(info.mode&0111) || info.size<64)return 0;
    int fd=kfs_open(&diskfs,path,KFS_READ,0,0);
    if(fd<0)return 0;
    int n=kfs_read(&diskfs,fd,h,sizeof h);
    if(kfs_close(&diskfs,fd)<0 || n!=(int)sizeof h)return 0;
    return h[0]==127 && h[1]=='E' && h[2]=='L' && h[3]=='F' &&
           h[4]==2 && h[5]==1 && h[6]==1 && h[16]==2 && !h[17] &&
           h[18]==62 && !h[19] && h[20]==1 && !h[21] && !h[22] && !h[23];
}
/* Called once before userspace. Keep the module accessible at its original
 * mount, and retain the RAMFS /tmp subtree for volatile files. */
int vfs_use_boot_root(void) {
    VFS_GUARD;
    struct kfs_info tmp;
    if(!diskfs.mounted || (!diskfs.readonly && !persistent_boot_allowed) ||
       !boot_program("sbin/init") || !boot_program("bin/sh") ||
       kfs_stat(&diskfs,"tmp",&tmp)<0 || tmp.kind!=KFS_KIND_DIR)
        VFS_RETURN(fail(K_EINVAL));
    if(mount_fs("/tmp",&ram_ops)<0)VFS_RETURN(fail(K_ENOSPC));
    for(unsigned i=0;i<MOUNT_COUNT;i++){
        if(!mounts[i].active)continue;
        if(same(mounts[i].path,"/tmp"))mounts[i].keep_prefix=1;
        if(same(mounts[i].path,"/")){
            mounts[i].ops=&kfs_ops;
            mounts[i].readonly=diskfs.readonly;
        }
    }
    cache_invalidate();VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_set_nonblock(int fd,int enabled) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    fds[fd-3].nonblock=!!enabled;
    VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_get_nonblock(int fd) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    VFS_RETURN((int)fds[fd-3].nonblock);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_set_append(int fd,int enabled){
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    fds[fd-3].append=!!enabled;last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
void vfs_set_sync(int fd,unsigned flags) {
    VFS_GUARD;
    if(slot(fd))fds[fd-3].sync_flags=flags;

    vfs_guard_leave(&vfs_guard_scope);
}
unsigned vfs_get_sync(int fd) {
    VFS_GUARD;
    VFS_RETURN(slot(fd)?fds[fd-3].sync_flags:0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_get_append(int fd){
    VFS_GUARD;
    if(!slot(fd)){(void)fail(K_EBADF);VFS_RETURN(-1);}
    last_errno=0;VFS_RETURN(!!fds[fd-3].append);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_sync_all(void){
    VFS_GUARD;
    if(fat_mount_disk>=0 && fat32_vfs_sync()<0)VFS_RETURN(fail(K_EIO));
    if(ex_disk>=0 && exfat_vfs_sync()<0)VFS_RETURN(fail(K_EIO));
    if(diskfs.mounted) {
        int rc=kfs_sync(&diskfs);
        if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    }
    last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_fsync(int fd){
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    if(d->ops==&dev_ops && dev_valid(d->backend_fd) && dev_handles[d->backend_fd].claimed) {
        if(!block_flush((int)dev_handles[d->backend_fd].kind-7))VFS_RETURN(fail(K_EIO));
    }
    if(d->ops==&fat_ops && fat32_vfs_sync()<0)VFS_RETURN(fail(K_EIO));
    if(d->ops==&ex_ops && exfat_vfs_sync()<0)VFS_RETURN(fail(K_EIO));
    if(d->ops==&kfs_ops){int rc=kfs_sync(&diskfs);if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));}
    /* Volatile RAMFS has no persistent device. Read-only disk has no dirtied data. */
    last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}

int vfs_shutdown(void){
    VFS_GUARD;
    /* The dispatcher has stopped userspace. Release open descriptions,
     * including unlinked files, before publishing the clean superblock. */
    for(int i=0;i<FD_COUNT;i++)if(fds[i].refs && fds[i].ops==&kfs_ops){
        struct descriptor *d=&fds[i];
        d->refs=1;d->cwd_refs=0;
        if(close_ref(i+3)<0)VFS_RETURN(-1);
    }
    if(diskfs.mounted){
        int rc=kfs_unmount(&diskfs);
        if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    }
    for(int i=0;i<FD_COUNT;i++)
        if(fds[i].refs && extra_index(fds[i].ops)>=0){
            fds[i].refs=1;fds[i].cwd_refs=0;
            if(close_ref(i+3)<0)VFS_RETURN(-1);
        }
    for(int i=0;i<EXTRA_KFS_COUNT;i++)if(extra_fs[i]){
        int rc=kfs_unmount(extra_fs[i]);if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
        fs_free(extra_fs[i]);extra_fs[i]=NULL;extra_disk[i]=-1;extra_path[i][0]=0;
    }
    if(fat_mount_disk>=0) {
        if(fat32_vfs_sync()<0 || fat32_vfs_detach()<0)VFS_RETURN(fail(K_EIO));
    }
    if(ex_disk>=0) {
        if(exfat_vfs_sync()<0 || exfat_vfs_detach()<0)VFS_RETURN(fail(K_EIO));
    }
    for(int i=0;i<MOUNT_COUNT;i++)mounts[i].active=0;
    last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}

void vfs_init(void) {
    VFS_GUARD;
    /* Initialization is also used to reset hosted test instances. */
    for(unsigned i=0;i<FD_COUNT;i++)
        if(fds[i].refs && extra_index(fds[i].ops)>=0){
            fds[i].refs=1;fds[i].cwd_refs=0;(void)close_ref((int)i+3);
        }
    for(unsigned i=0;i<EXTRA_KFS_COUNT;i++)if(extra_fs[i]){
        (void)kfs_unmount(extra_fs[i]);fs_free(extra_fs[i]);
        extra_fs[i]=NULL;extra_disk[i]=-1;extra_path[i][0]=0;
    }
    for(int i=0;i<FD_COUNT;i++) fds[i]=(struct descriptor){0};
    for(int i=0;i<MOUNT_COUNT;i++) mounts[i].active=0;
    install_handle=-1;
    fat_mount_disk=kilofs_mount_disk=ex_disk=iso_disk=-1;
    ex_path[0]=iso_path[0]=0;exfat_vfs_detach();iso9660_vfs_detach();
    persistent_boot_allowed=0;last_errno=0;fat_mount_path[0]=0;kilofs_mount_path[0]=0;cache_invalidate();vfs_set_credentials(0,0);
    /* The device namespace is independent of the root filesystem. */
    for(unsigned i=0;i<DEV_HANDLES;i++)dev_handles[i].kind=0;
    (void)mount_fs("/", &ram_ops);
    (void)mount_fs("/dev", &dev_ops);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_open(const char *path, unsigned flags, int create) {
    return vfs_open_mode(path,flags,create,0644U);
}
int vfs_open_mode_from(struct vfs_base base,const char *path,unsigned flags,int create,unsigned mode) {
    VFS_GUARD;
    char full[256];const char *relative;int exists;struct ramfs_info info;
    unsigned exec=flags&VFS_EXEC;
    flags&=~VFS_EXEC;
    unsigned exclusive=flags&VFS_EXCLUSIVE;
    unsigned nofollow=flags&VFS_NOFOLLOW;
    unsigned directory=flags&VFS_DIRECTORY;
    flags&=~(VFS_EXCLUSIVE|VFS_NOFOLLOW|VFS_DIRECTORY);
    if(!flags || (flags & ~(VFS_READ|VFS_WRITE)))VFS_RETURN(fail(K_EINVAL));
    if(walk_at(base,path,full,create,&exists,exclusive?ENTRY:nofollow?LINK_ITSELF:FOLLOW)<0)VFS_RETURN(-1);
    if(exclusive && exists)VFS_RETURN(fail(K_EEXIST));
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt)VFS_RETURN(fail(K_ENOENT));
    if(exists) {
        int stat_rc=raw_stat(full,&info);
        if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
        if((info.mode&0170000U)==0140000U)VFS_RETURN(fail(6));
        if(nofollow && (info.mode&0170000U)==0120000U)VFS_RETURN(fail(K_ELOOP));
        if(exec && !directory && (info.is_dir || (info.mode&0170000U)==0010000U))VFS_RETURN(fail(K_EACCES));
        if(directory && !info.is_dir)VFS_RETURN(fail(K_ENOTDIR));
        if(info.is_dir && (flags&VFS_WRITE))VFS_RETURN(fail(K_EISDIR));
        unsigned required=exec?1U:(((flags&VFS_READ)?4U:0U)|((flags&VFS_WRITE)?2U:0U));
        if(!permitted(&info,required))VFS_RETURN(fail(K_EACCES));
    } else {
        if(!parent_permission(full,2U))VFS_RETURN(fail(K_EACCES));
    }
    if(((flags&VFS_WRITE) || (!exists && create)) && (!mnt->ops->write||mnt->readonly))VFS_RETURN(fail(K_EROFS));
    int free_slot=-1;for(int i=0;i<FD_COUNT;i++)if(!fds[i].refs){free_slot=i;break;}
    if(free_slot<0)VFS_RETURN(fail(K_ENFILE));
    if(exists && info.is_dir){
        struct descriptor *d=&fds[free_slot];
        *d=(struct descriptor){.refs=1,.flags=flags,.ops=mnt->ops,.directory=info};
        copy_path(d->path,full);last_errno=0;VFS_RETURN(free_slot+3);
    }
    if(!mnt->ops->open)VFS_RETURN(fail(K_EACCES));
    int backend=mnt->ops->open(relative,flags,create,mode&07777U);
    if(backend<0)VFS_RETURN(fail(backend<-1?-backend:(exists?K_EIO:K_ENOSPC)));
    if(!exists) {
        int stat_rc=mnt->ops->fstat?mnt->ops->fstat(backend,&info):-K_EIO;
        if(stat_rc<0) {
            if(mnt->ops->close)(void)mnt->ops->close(backend);
            cache_invalidate();
            VFS_RETURN(fail(backend_errno(stat_rc,K_EIO)));
        }
    }
    fds[free_slot]=(struct descriptor){.refs=1,.inode=info.ino,.fifo=(info.mode&0170000U)==0010000U,.backend_fd=backend,.flags=flags,.ops=mnt->ops};
    if(!exists)cache_invalidate();
    last_errno=0;VFS_RETURN(free_slot+3);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_open_mode(const char *path,unsigned flags,int create,unsigned mode) {
    return vfs_open_mode_from((struct vfs_base){0},path,flags,create,mode);
}
/* Only the volatile mount currently implements FIFO nodes. Each open
 * retains its inode through the normal descriptor, even after unlink. */
uint64_t vfs_fifo_inode(int fd) {
    return slot(fd) && fds[fd-3].fifo?
        ((uint64_t)fds[fd-3].ops->dev<<56)|fds[fd-3].inode:0;
}
int vfs_lock_file(int fd,struct lock_file *file) {
    VFS_GUARD;
    if(!slot(fd) || fds[fd-3].directory.is_dir || fds[fd-3].fifo)VFS_RETURN(0);
    const struct descriptor *d=&fds[fd-3];
    /* Each backend currently owns one filesystem instance. Boot root can
     * expose the same kilofs instance through two different mounts. */
    *file=(struct lock_file){d->ops,d->inode};
    VFS_RETURN(1);

    vfs_guard_leave(&vfs_guard_scope);
}
int64_t vfs_offset(int fd) {
    return slot(fd)?(int64_t)fds[fd-3].offset:-K_EBADF;
}
int vfs_last_reference(int fd) {
    VFS_GUARD;
    VFS_RETURN(slot(fd) && fds[fd-3].refs==1);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_retain(int fd) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    if(fds[fd-3].refs==0xffffU)VFS_RETURN(fail(K_ENFILE));
    fds[fd-3].refs++;last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_cwd_mark(int fd) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    if(!d->directory.is_dir)VFS_RETURN(fail(K_ENOTDIR));
    if(!d->path[0])VFS_RETURN(fail(K_ENOENT));
    if(d->cwd_refs==0xffffU)VFS_RETURN(fail(K_ENFILE));
    d->cwd_refs++;last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_cwd_retain(int fd) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    if(!d->directory.is_dir)VFS_RETURN(fail(K_ENOTDIR));
    if(!d->path[0])VFS_RETURN(fail(K_ENOENT));
    if(d->refs==0xffffU || d->cwd_refs==0xffffU)VFS_RETURN(fail(K_ENFILE));
    d->refs++;d->cwd_refs++;last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
static int close_ref(int fd) {
    if(!slot(fd))return fail(K_EBADF);
    struct descriptor *d=&fds[fd-3];
    if(d->refs>1) {d->refs--;last_errno=0;return 0;}
    if(!d->directory.is_dir) {
        if(!d->ops->close)return fail(K_EIO);
        int rc=d->ops->close(d->backend_fd);
        if(rc<0)return fail(backend_errno(rc,K_EIO));
    }
    d->refs=0;last_errno=0;return 0;
}
int vfs_cwd_release(int fd) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    if(!d->cwd_refs)VFS_RETURN(fail(K_EINVAL));
    d->cwd_refs--;
    if(close_ref(fd)<0){d->cwd_refs++;VFS_RETURN(-1);}
    VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_close(int fd) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    if(fds[fd-3].refs<=fds[fd-3].cwd_refs)VFS_RETURN(fail(K_EBADF));
    VFS_RETURN(close_ref(fd));

    vfs_guard_leave(&vfs_guard_scope);
}
size_t vfs_directory_record_size(int fd){
    VFS_GUARD;
    VFS_RETURN(slot(fd) && fds[fd-3].directory.is_dir?sizeof(struct dirent):0);

    vfs_guard_leave(&vfs_guard_scope);
}
/* Directory reads yield one complete public dirent. The open description
 * owns the cursor; dup and fork therefore share it. */
static int read_directory(struct descriptor *d,void *buf,size_t size){
    if(!size || !d->path[0])return 0;
    if(size<sizeof(struct dirent))return fail(K_EINVAL);
    const char *rel;
    const struct mount *m=resolve(d->path,&rel);
    if(!m || !m->ops->readdir)return fail(K_EIO);
    struct ramfs_dirent e;
    int rc=m->ops->readdir(rel,(unsigned)d->offset,&e);
    if(rc<0)return fail(backend_errno(rc,K_EIO));
    if(!rc)return 0;
    char child[256];
    size_t n=0;
    while(rel[n]){child[n]=rel[n];n++;}
    if(n && n+1<sizeof child)child[n++]='/';
    size_t j=0;
    while(e.name[j] && n+1<sizeof child)child[n++]=e.name[j++];
    if(e.name[j])return fail(K_ENAMETOOLONG);
    child[n]=0;
    struct ramfs_info info;
    rc=m->ops->stat(child,&info);
    if(rc<0)return fail(backend_errno(rc,K_EIO));
    struct dirent entry;
    for(j=0;j<sizeof entry;j++)((unsigned char *)&entry)[j]=0;
    entry.d_ino=info.ino;
    for(j=0;e.name[j];j++)entry.d_name[j]=e.name[j];
    for(j=0;j<sizeof entry;j++)((unsigned char *)buf)[j]=((unsigned char *)&entry)[j];
    d->offset++;return sizeof entry;
}
int vfs_read(int fd,void *buf,size_t n) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    if(!(d->flags&VFS_READ))VFS_RETURN(fail(K_EBADF));
    if(!buf && n)VFS_RETURN(fail(K_EFAULT));
    if(d->directory.is_dir)VFS_RETURN(read_directory(d,buf,n));
    if(!d->ops->read)VFS_RETURN(fail(K_EISDIR));
    int rc=d->ops->read(d->backend_fd,buf,n);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    /* Read-only boot files cannot change their metadata. Keeping their
     * cached path lookups avoids rescanning the tree on every read. */
    if(n && d->ops!=&dev_ops && !(d->ops==&kfs_ops && diskfs.readonly))
        cache_invalidate();
    d->offset+=(size_t)rc;last_errno=0;VFS_RETURN(rc);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_write(int fd, const void *buf, size_t n) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    if(!(d->flags&VFS_WRITE))VFS_RETURN(fail(K_EBADF));
    if(!buf && n)VFS_RETURN(fail(K_EFAULT));
    if(!d->ops->write)VFS_RETURN(fail(K_EROFS));
    if(!n){last_errno=0;VFS_RETURN(0);}
    if(d->append){
        struct ramfs_info info;
        if(!d->ops->fstat || !d->ops->seek)VFS_RETURN(fail(K_EIO));
        int append_rc=d->ops->fstat(d->backend_fd,&info);
        if(append_rc<0)VFS_RETURN(fail(backend_errno(append_rc,K_EIO)));
        append_rc=d->ops->seek(d->backend_fd,info.size);
        if(append_rc<0)VFS_RETURN(fail(backend_errno(append_rc,K_EIO)));
        d->offset=info.size;
    }
    int rc=d->ops->write(d->backend_fd,buf,n);
    if(rc<0 || (!rc && n))VFS_RETURN(fail(rc<0?backend_errno(rc,K_ENOSPC):K_ENOSPC));
    d->offset+=(size_t)rc;
    if(rc && d->ops!=&dev_ops)cache_invalidate();
    if(d->sync_flags && vfs_fsync(fd)<0)VFS_RETURN(-1);
    last_errno=0;VFS_RETURN(rc);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_device_kind(int fd) {
    if(!slot(fd) || fds[fd-3].ops!=&dev_ops)return 0;
    int h=fds[fd-3].backend_fd;
    if(!dev_valid(h))return 0;
    int k=(int)dev_handles[h].kind,ak=audio_kind(k);
    return ak?ak:k;
}
int vfs_block_identity(int fd,struct block_identity *out) {
    if(!slot(fd) || fds[fd-3].ops!=&dev_ops)return -K_ENOTTY;
    int h=fds[fd-3].backend_fd;
    if(!dev_valid(h) || !is_block_kind(dev_handles[h].kind))return -K_ENOTTY;
    return block_identity((int)dev_handles[h].kind-7,out)?0:-K_EIO;
}
int vfs_audio_control(int fd,unsigned long request,void *value) {
    if(!slot(fd) || fds[fd-3].ops!=&dev_ops)return -K_ENOTTY;
    int h=fds[fd-3].backend_fd;
    if(!dev_valid(h))return -K_ENOTTY;
    int k=(int)dev_handles[h].kind,kind=audio_kind(k);
    if(!kind || (kind==5)!=(kilons_sound_is_mixer(request)!=0))return -K_ENOTTY;
    if(kind==5 && kilons_sound_ioctl_kind(request)==4 && !(dev_handles[h].flags&VFS_WRITE))return -K_EACCES;
    return audio_control(k,request,value,kind==4 && !!(dev_handles[h].flags&VFS_READ));
}
int vfs_audio_readable(int fd) {
    if(!slot(fd) || fds[fd-3].ops!=&dev_ops)return 0;
    int h=fds[fd-3].backend_fd;
    if(!dev_valid(h) || audio_kind(dev_handles[h].kind)!=4)return 0;
    return (dev_handles[h].flags&VFS_READ) && audio_ready(dev_handles[h].kind,1);
}
int vfs_audio_writable(int fd) {
    if(!slot(fd) || fds[fd-3].ops!=&dev_ops)return 0;
    int h=fds[fd-3].backend_fd;
    if(!dev_valid(h) || audio_kind(dev_handles[h].kind)!=4)return 0;
    return (dev_handles[h].flags&VFS_WRITE) && audio_ready(dev_handles[h].kind,0);
}
int vfs_gpu_control(int fd,unsigned long request,void *out) {
    VFS_GUARD;
    if(vfs_device_kind(fd)!=6 || !virtio_gpu_control)VFS_RETURN(-K_ENOTTY);
    VFS_RETURN(virtio_gpu_control(dev_handles[fds[fd-3].backend_fd].gpu_session,request,out));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_framebuffer_info(int fd,unsigned long request,void *out) {
    if(vfs_device_kind(fd)!=1)return -K_ENOTTY;
    return framebuffer_info(request,out)?0:-K_EINVAL;
}
int vfs_seek(int fd, size_t offset) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    if(d->directory.is_dir || d->fifo || !d->ops->seek)VFS_RETURN(fail(K_ESPIPE));
    int rc=d->ops->seek(d->backend_fd,offset);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EINVAL)));
    d->offset=offset;last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
/* A mount and every directory containing it must remain reachable. */
static int is_mount_ancestor(const char *full) {
    for(int i=0;i<MOUNT_COUNT;i++)
        if(mounts[i].active && mount_match(mounts[i].path,full)) return 1;
    return 0;
}
int vfs_unlink_from(struct vfs_base base,const char *path) {
    VFS_GUARD;
    char full[256];const char *relative;struct ramfs_info info;
    if(walk_at(base,path,full,0,0,ENTRY)<0)VFS_RETURN(-1);
    if(is_mount_ancestor(full))VFS_RETURN(fail(K_EACCES));
    int stat_rc=raw_stat(full,&info);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
    if(info.is_dir)VFS_RETURN(fail(K_EISDIR));
    if(!parent_permission(full,2U))VFS_RETURN(fail(K_EACCES));
    if(sticky_denied(full,&info))VFS_RETURN(fail(K_EPERM));
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || !mnt->ops->unlink||mnt->readonly)VFS_RETURN(fail(K_EROFS));
    int rc=mnt->ops->unlink(relative);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_unlink(const char *path) {
    return vfs_unlink_from((struct vfs_base){0},path);
}
int vfs_mkfifo_from(struct vfs_base base,const char *path,unsigned mode) {
    VFS_GUARD;
    char full[256];const char *relative;int exists;
    if(walk_at(base,path,full,1,&exists,ENTRY)<0)VFS_RETURN(-1);
    if(exists)VFS_RETURN(fail(K_EEXIST));
    if(!parent_permission(full,2U))VFS_RETURN(fail(K_EACCES));
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || mnt->readonly)VFS_RETURN(fail(K_EROFS));
    if(mnt->ops!=&ram_ops && mnt->ops!=&kfs_ops)VFS_RETURN(fail(K_ENOTSUP));
    int rc=mnt->ops==&ram_ops?ramfs_mkfifo(relative,mode&07777U):
        kfs_mknod(&diskfs,relative,mode,KFS_KIND_FIFO);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_ENOSPC)));
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
/* The socket layer owns the live endpoint; the filesystem owns its name. */
int vfs_mksocket_from(struct vfs_base base,const char *path,unsigned mode) {
    VFS_GUARD;
    char full[256];const char *relative;int exists;
    if(walk_at(base,path,full,1,&exists,ENTRY)<0)VFS_RETURN(-1);
    if(exists)VFS_RETURN(fail(K_EEXIST));
    if(!parent_permission(full,2U))VFS_RETURN(fail(K_EACCES));
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || mnt->readonly)VFS_RETURN(fail(K_EROFS));
    if(mnt->ops!=&ram_ops && mnt->ops!=&kfs_ops)VFS_RETURN(fail(K_ENOTSUP));
    int rc=mnt->ops==&ram_ops?ramfs_mksocket(relative,mode&07777U):
        kfs_mknod(&diskfs,relative,mode,KFS_KIND_SOCKET);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_ENOSPC)));
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_mkdir(const char *path) {
    return vfs_mkdir_mode(path,0755U);
}
int vfs_mkdir_mode_from(struct vfs_base base,const char *path,unsigned mode) {
    VFS_GUARD;
    char full[256];const char *relative;int exists;
    if(walk_at(base,path,full,2,&exists,ENTRY)<0)VFS_RETURN(-1);
    if(exists)VFS_RETURN(fail(K_EEXIST));
    if(!parent_permission(full,2U))VFS_RETURN(fail(K_EACCES));
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || !mnt->ops->mkdir||mnt->readonly)VFS_RETURN(fail(K_EROFS));
    int rc=mnt->ops->mkdir(relative,mode&07777U);
    if(rc<0)VFS_RETURN(fail(rc<-1?-rc:K_ENOSPC));
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_mkdir_mode(const char *path,unsigned mode) {
    return vfs_mkdir_mode_from((struct vfs_base){0},path,mode);
}
/* Preserve the terminal component before checked() collapses dot entries. */
static int dot_leaf(const char *path) {
    const char *end=path;
    while(*end)end++;
    while(end>path && end[-1]=='/')end--;
    const char *start=end;
    while(start>path && start[-1]!='/')start--;
    return (end-start==1 && start[0]=='.') ||
           (end-start==2 && start[0]=='.' && start[1]=='.');
}
/* Backend directories may immediately reuse the removed inode number. Keep
 * independent open descriptions tied to this particular removed object. */
static void detach_directory(const char *path,const struct ramfs_info *info) {
    static uint64_t generation;
    uint64_t id=++generation;
    for(unsigned i=0;i<FD_COUNT;i++) {
        struct descriptor *d=&fds[i];
        if(!d->refs || !d->directory.is_dir || !same(d->path,path))continue;
        d->path[0]=0;
        d->detached_id=id;
        d->directory=*info;
    }
}
static int directory_is_cwd(const struct mount *mnt,uint64_t ino) {
    for(unsigned i=0;i<FD_COUNT;i++) {
        const struct descriptor *d=&fds[i];
        if(d->refs && d->cwd_refs && d->directory.is_dir &&
           d->ops==mnt->ops && d->directory.ino==ino)return 1;
    }
    return 0;
}
int vfs_rmdir_from(struct vfs_base base,const char *path) {
    VFS_GUARD;
    char full[256];const char *relative;struct ramfs_info info;
    if(walk_at(base,path,full,0,0,ENTRY)<0)VFS_RETURN(-1);
    if(dot_leaf(path))VFS_RETURN(fail(K_EINVAL));
    if(is_mount_ancestor(full))VFS_RETURN(fail(K_EACCES));
    int stat_rc=raw_stat(full,&info);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
    if(!info.is_dir)VFS_RETURN(fail(K_ENOTDIR));
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt)VFS_RETURN(fail(K_ENOENT));
    if(directory_is_cwd(mnt,info.ino))VFS_RETURN(fail(K_EBUSY));
    if(!parent_permission(full,2U))VFS_RETURN(fail(K_EACCES));
    if(sticky_denied(full,&info))VFS_RETURN(fail(K_EPERM));
    if(!mnt || !mnt->ops->rmdir||mnt->readonly)VFS_RETURN(fail(K_EROFS));
    int rc=mnt->ops->rmdir(relative);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_ENOTEMPTY)));
    detach_directory(full,&info);
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_rmdir(const char *path) {
    return vfs_rmdir_from((struct vfs_base){0},path);
}
int vfs_link_from(struct vfs_base base,struct vfs_base destination,const char *source,const char *dest,int follow) {
    VFS_GUARD;
    char oldpath[256],newpath[256];
    int exists;
    if(walk_at(base,source,oldpath,0,0,follow?FOLLOW:LINK_ITSELF)<0 ||
       walk_at(destination,dest,newpath,1,&exists,ENTRY)<0)VFS_RETURN(-1);
    if(exists)VFS_RETURN(fail(K_EEXIST));
    struct ramfs_info st;
    int stat_rc=raw_stat(oldpath,&st);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
    if(st.is_dir)VFS_RETURN(fail(K_EPERM));
    if(!parent_permission(newpath,2U))VFS_RETURN(fail(K_EACCES));
    const char *oldrel,*newrel;
    const struct mount *a=resolve(oldpath,&oldrel),*b=resolve(newpath,&newrel);
    if(!a || a!=b)VFS_RETURN(fail(K_EXDEV));
    if(a->readonly)VFS_RETURN(fail(K_EROFS));
    int rc;
    if(a->ops==&ram_ops)rc=ramfs_link(oldrel,newrel);
    else if(a->ops==&kfs_ops)rc=kfs_link(&diskfs,oldrel,newrel);
    else VFS_RETURN(fail(K_EROFS));
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    cache_invalidate();
    VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_link(const char *source,const char *dest,int follow) {
    return vfs_link_from((struct vfs_base){0},(struct vfs_base){0},source,dest,follow);
}
int vfs_rename_from(struct vfs_base base,struct vfs_base destination,const char *oldpath,const char *newpath) {
    VFS_GUARD;
    char oldfull[256],newfull[256];const char *oldrel,*newrel;int exists;
    if(walk_at(base,oldpath,oldfull,0,0,ENTRY)<0 || walk_at(destination,newpath,newfull,1,&exists,ENTRY)<0)VFS_RETURN(-1);
    if(dot_leaf(oldpath) || dot_leaf(newpath))VFS_RETURN(fail(K_EINVAL));
    const struct mount *a=resolve(oldfull,&oldrel),*b=resolve(newfull,&newrel);
    if(!a || a!=b)VFS_RETURN(fail(K_EXDEV));
    if(!*oldrel || !*newrel)VFS_RETURN(fail(K_EACCES));
    for(int i=0;i<MOUNT_COUNT;i++)if(mounts[i].active &&
        (mount_match(mounts[i].path,oldfull) || mount_match(mounts[i].path,newfull)))VFS_RETURN(fail(K_EACCES));
    struct ramfs_info source;
    int stat_rc=raw_stat(oldfull,&source);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
    struct ramfs_info dest;
    if(exists) {
        stat_rc=raw_stat(newfull,&dest);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
        /* POSIX rename is a successful no-op when both names already denote
         * the same directory entry or inode. */
        if(same(oldfull,newfull) || source.ino==dest.ino) {
            last_errno=0;VFS_RETURN(0);
        }
    }
    if(!parent_permission(oldfull,2U) || !parent_permission(newfull,2U))VFS_RETURN(fail(K_EACCES));
    if(sticky_denied(oldfull,&source))VFS_RETURN(fail(K_EPERM));
    if(exists) {
        if(sticky_denied(newfull,&dest))VFS_RETURN(fail(K_EPERM));
        if(dest.is_dir && !same(oldfull,newfull) && directory_is_cwd(b,dest.ino))VFS_RETURN(fail(K_EBUSY));
    } else if(sticky_destination_denied(newfull,&source)) {
        VFS_RETURN(fail(K_EPERM));
    }
    if(!a->ops->rename||a->readonly)VFS_RETURN(fail(K_EROFS));
    size_t oldlen=0,newlen=0;
    while(oldfull[oldlen])oldlen++;
    while(newfull[newlen])newlen++;
    for(unsigned i=0;i<FD_COUNT;i++){
        const struct descriptor *d=&fds[i];
        if(!d->refs || !d->directory.is_dir || !mount_match(d->path,oldfull))continue;
        size_t tail=0;while(d->path[oldlen+tail])tail++;
        if(newlen+tail>=sizeof d->path)VFS_RETURN(fail(K_ENAMETOOLONG));
    }
    int rc=a->ops->rename(oldrel,newrel);
    if(rc<0)VFS_RETURN(fail(rc<-1?-rc:(exists?K_EEXIST:K_EINVAL)));
    if(exists && dest.is_dir && !same(oldfull,newfull))detach_directory(newfull,&dest);
    if(!same(oldfull,newfull))for(unsigned i=0;i<FD_COUNT;i++){
        struct descriptor *d=&fds[i];
        if(!d->refs || !d->directory.is_dir)continue;
        if(mount_match(d->path,oldfull)){
            char next[256];copy_path(next,newfull);
            size_t k=0;do{next[newlen+k]=d->path[oldlen+k];}while(d->path[oldlen+k++]);
            copy_path(d->path,next);
        }
    }
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_rename(const char *oldpath,const char *newpath) {
    return vfs_rename_from((struct vfs_base){0},(struct vfs_base){0},oldpath,newpath);
}
int vfs_truncate_from(struct vfs_base base,const char *path,size_t size) {
    VFS_GUARD;
    char full[256];const char *relative;struct ramfs_info info;
    if(walk_at(base,path,full,0,0,FOLLOW)<0)VFS_RETURN(-1);
    int stat_rc=raw_stat(full,&info);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
    if(info.is_dir)VFS_RETURN(fail(K_EISDIR));
    if(!permitted(&info,2U))VFS_RETURN(fail(K_EACCES));
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || !mnt->ops->truncate||mnt->readonly)VFS_RETURN(fail(K_EROFS));
    int rc=mnt->ops->truncate(relative,size);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EINVAL)));
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_truncate(const char *path,size_t size) {
    return vfs_truncate_from((struct vfs_base){0},path,size);
}
int vfs_ftruncate(int fd, size_t size) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    if(!(d->flags&VFS_WRITE))VFS_RETURN(fail(K_EBADF));
    if(!d->ops->ftruncate)VFS_RETURN(fail(K_EROFS));
    int rc=d->ops->ftruncate(d->backend_fd,size);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EINVAL)));
    cache_invalidate();last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
const char *vfs_directory_path(int fd) {
    VFS_GUARD;
    if(!slot(fd)){fail(K_EBADF);VFS_RETURN(NULL);}
    struct descriptor *d=&fds[fd-3];
    if(!d->directory.is_dir){fail(K_ENOTDIR);VFS_RETURN(NULL);}
    if(!d->path[0]){fail(K_ENOENT);VFS_RETURN(NULL);}
    VFS_RETURN((const char *)d->path);

    vfs_guard_leave(&vfs_guard_scope);
}
/* The dispatcher serializes filesystem operations; restore the shared
 * open description before returning, including on short reads/errors. */
/* Read an executable without retaining a whole ELF image in kernel memory.
 * The descriptor position is restored even when the read fails. */
int vfs_exec_read_at(int fd,size_t offset,void *buffer,size_t count) {
    VFS_GUARD;
    if(!slot(fd) || (!buffer && count))VFS_RETURN(-K_EBADF);
    struct descriptor *d=&fds[fd-3];
    struct ramfs_info info;
    if(d->directory.is_dir || d->fifo || !(d->flags&VFS_READ) ||
       !d->ops->fstat || !d->ops->seek || !d->ops->read)VFS_RETURN(-K_EACCES);
    int rc=d->ops->fstat(d->backend_fd,&info);
    if(rc<0)VFS_RETURN(-backend_errno(rc,K_EIO));
    if(!permitted(&info,1U))VFS_RETURN(-K_EACCES);
    if(offset>info.size || count>info.size-offset)VFS_RETURN(-8);
    size_t saved=d->offset;
    if(vfs_seek(fd,offset)<0)VFS_RETURN(-vfs_errno());
    size_t done=0;int error=0;
    while(done<count) {
        int n=vfs_read(fd,(char *)buffer+done,count-done);
        if(n<=0){error=n<0?-vfs_errno():-8;break;}
        done+=(size_t)n;
    }
    if(vfs_seek(fd,saved)<0 && !error)error=-vfs_errno();
    VFS_RETURN(error?error:(int)done);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_exec_image(int fd,void *buffer,size_t capacity) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(-K_EBADF);
    if(!buffer&&capacity)VFS_RETURN(-K_EFAULT);
    struct descriptor *d=&fds[fd-3];
    if(d->directory.is_dir || d->fifo || !(d->flags&VFS_READ))VFS_RETURN(-K_EACCES);
    struct ramfs_info info;
    if(!d->ops->fstat)VFS_RETURN(-K_EIO);
    int rc=d->ops->fstat(d->backend_fd,&info);
    if(rc<0)VFS_RETURN(-backend_errno(rc,K_EIO));
    if(!permitted(&info,1U))VFS_RETURN(-K_EACCES);
    if(!info.size || info.size>capacity)VFS_RETURN(-8);
    size_t saved=d->offset;
    if(vfs_seek(fd,0)<0)VFS_RETURN(-vfs_errno());
    size_t used=0;
    int error=0;
    while(used<info.size) {
        int count=vfs_read(fd,(char *)buffer+used,info.size-used);
        if(count<=0){error=count<0?-vfs_errno():-8;break;}
        used+=(size_t)count;
    }
    if(vfs_seek(fd,saved)<0)VFS_RETURN(-vfs_errno());
    VFS_RETURN(error?error:(int)used);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_fstat(int fd,struct vfs_info *info) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    if(!info)VFS_RETURN(fail(K_EFAULT));
    struct descriptor *d=&fds[fd-3];
    if(d->directory.is_dir){
        struct ramfs_info entry=d->directory;
        if(d->path[0]){
            int stat_rc=raw_stat(d->path,&entry);
            if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_EIO)));
        }
        *info=(struct vfs_info){1,entry.size,entry.mode,entry.uid,entry.gid,entry.ino,d->path[0]?entry.links:0,d->ops->dev,entry.times,entry.blocks};
        VFS_RETURN(0);
    }
    if(!d->ops->fstat)VFS_RETURN(fail(K_EBADF));
    struct ramfs_info result;
    int rc=d->ops->fstat(d->backend_fd,&result);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    *info=(struct vfs_info){result.is_dir,result.size,result.mode,result.uid,result.gid,result.ino,result.links,d->ops->dev,result.times,result.blocks};last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
/* Filesystem statistics follow the same mount selection as pathname and
 * descriptor operations. Unsupported read-only drivers return ENOTSUP. */
static int mount_space(const struct fs_ops *ops,int readonly,struct kilons_statvfs *out) {
    if(!out)return fail(K_EFAULT);
    struct kilons_statvfs info={0};
    int extra=extra_index(ops);
    if(extra>=0){
        int rc=kfs_space(extra_fs[extra],&info);
        if(rc<0)return fail(backend_errno(rc,K_EIO));
    } else if(ops==&ram_ops)ramfs_space(&info);
    else if(ops==&kfs_ops){
        int rc=kfs_space(&diskfs,&info);
        if(rc<0)return fail(backend_errno(rc,K_EIO));
    } else return fail(K_ENOTSUP);
    info.fsid=ops->dev;
    if(readonly)info.flag|=KILONS_ST_RDONLY;
    *out=info;last_errno=0;return 0;
}
int vfs_statvfs_from(struct vfs_base base,const char *path,struct kilons_statvfs *out) {
    VFS_GUARD;
    char full[256];const char *relative;
    if(!out)VFS_RETURN(fail(K_EFAULT));
    if(walk_at(base,path,full,0,0,FOLLOW)<0)VFS_RETURN(-1);
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt)VFS_RETURN(fail(K_ENOENT));
    VFS_RETURN(mount_space(mnt->ops,mnt->readonly,out));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_fstatvfs(int fd,struct kilons_statvfs *out) {
    VFS_GUARD;
    if(!slot(fd))VFS_RETURN(fail(K_EBADF));
    struct descriptor *d=&fds[fd-3];
    /* A descriptor retains its filesystem even if its pathname was renamed. */
    int readonly=0;
    for(unsigned i=0;i<MOUNT_COUNT;i++)
        if(mounts[i].active && mounts[i].ops==d->ops)readonly|=mounts[i].readonly;
    VFS_RETURN(mount_space(d->ops,readonly,out));

    vfs_guard_leave(&vfs_guard_scope);
}
static int stat_resolved(const char *full,struct vfs_info *info) {
    struct ramfs_info backend;
    int stat_rc=raw_stat(full,&backend);if(stat_rc<0)return fail(backend_errno(stat_rc,K_ENOENT));
    const char *relative;
    const struct mount *mnt=resolve(full,&relative);
    *info=(struct vfs_info){backend.is_dir,backend.size,backend.mode,backend.uid,backend.gid,backend.ino,backend.links,mnt->ops->dev,backend.times,backend.blocks};
    last_errno=0;return 0;
}
int vfs_stat_from(struct vfs_base base,const char *path,struct vfs_info *info,int nofollow) {
    VFS_GUARD;
    char full[256];
    if(!info)VFS_RETURN(fail(K_EFAULT));
    if(walk_at(base,path,full,0,0,nofollow?LINK_ITSELF:FOLLOW)<0)VFS_RETURN(-1);
    VFS_RETURN(stat_resolved(full,info));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_stat(const char *path,struct vfs_info *info) {return vfs_stat_from((struct vfs_base){0},path,info,0);}
int vfs_lstat(const char *path,struct vfs_info *info) {return vfs_stat_from((struct vfs_base){0},path,info,1);}
int vfs_readdir(const char *path,unsigned index,struct vfs_dirent *entry) {
    VFS_GUARD;
    char full[256];const char *relative;struct ramfs_info info;
    if(!entry)VFS_RETURN(fail(K_EFAULT));
    if(checked(path,full,0,0)<0)VFS_RETURN(-1);
    int stat_rc=raw_stat(full,&info);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
    if(!info.is_dir)VFS_RETURN(fail(K_ENOTDIR));
    /* Reading directory entries requires R; pathname lookup uses X.
     * checked() has already enforced search on every ancestor. */
    if(!permitted(&info,4U))VFS_RETURN(fail(K_EACCES));
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || !mnt->ops->readdir)VFS_RETURN(fail(K_EACCES));
    struct ramfs_dirent backend;int rc=mnt->ops->readdir(relative,index,&backend);
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    if(rc==1){size_t i=0;while(backend.name[i] && i<sizeof(entry->name)-1){entry->name[i]=backend.name[i];i++;}entry->name[i]=0;entry->is_dir=backend.is_dir;}
    last_errno=0;VFS_RETURN(rc);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_accessat_from(struct vfs_base base,const char *path,unsigned mask,int nofollow) {
    VFS_GUARD;
    char full[256];struct ramfs_info info;
    if(mask&~7U)VFS_RETURN(fail(K_EINVAL));
    if(walk_at(base,path,full,0,0,nofollow?LINK_ITSELF:FOLLOW)<0)VFS_RETURN(-1);
    int stat_rc=raw_stat(full,&info);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
    if((mask&2U)) {
        const char *relative;const struct mount *mnt=resolve(full,&relative);
        if(!mnt || !mnt->ops->write||mnt->readonly)VFS_RETURN(fail(K_EROFS));
    }
    if(!permitted(&info,mask))VFS_RETURN(fail(K_EACCES));
    last_errno=0;VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_accessat(const char *path,unsigned mask,int nofollow) {
    VFS_GUARD;
    VFS_RETURN(vfs_accessat_from((struct vfs_base){0},path,mask,nofollow));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_access(const char *path,unsigned mask) {return vfs_accessat(path,mask,0);}
int vfs_faccess(int fd,unsigned mask) {
    VFS_GUARD;
    struct vfs_info st;
    if(vfs_fstat(fd,&st)<0)VFS_RETURN(-1);
    struct ramfs_info info={st.is_dir,st.size,st.mode,st.uid,st.gid,st.ino,st.links,st.times,st.blocks};
    VFS_RETURN(permitted(&info,mask)?0:fail(K_EACCES));

    vfs_guard_leave(&vfs_guard_scope);
}
static int chmod_resolved(const char *full,unsigned mode) {
    const char *relative;
    const struct mount *mnt=resolve(full,&relative);
    if(!mnt || mnt->readonly)return fail(K_EROFS);
    if(mnt->ops==&ram_ops){if(ramfs_chmod(relative,mode)<0)return fail(K_EPERM);}
    else if(mnt->ops==&kfs_ops){int rc=kfs_chmod(&diskfs,relative,mode);if(rc<0)return fail(backend_errno(rc,K_EIO));}
    else return fail(K_EROFS);
    cache_invalidate();last_errno=0;return 0;
}
int vfs_chmodat_from(struct vfs_base base,const char *path,unsigned mode,int nofollow) {
    VFS_GUARD;
    char full[256];struct ramfs_info info;
    if(mode>07777U)VFS_RETURN(fail(K_EINVAL));
    if(walk_at(base,path,full,0,0,nofollow?LINK_ITSELF:FOLLOW)<0)VFS_RETURN(-1);
    int stat_rc=raw_stat(full,&info);if(stat_rc<0)VFS_RETURN(fail(backend_errno(stat_rc,K_ENOENT)));
    if(cred_uid!=0 && cred_uid!=info.uid)VFS_RETURN(fail(K_EPERM));
    if(cred_uid && cred_gid!=info.gid)mode&=~02000U;
    if((info.mode&0170000U)==0120000U)VFS_RETURN(fail(K_ENOTSUP));
    VFS_RETURN(chmod_resolved(full,mode));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_chmodat(const char *path,unsigned mode,int nofollow) {
    VFS_GUARD;
    VFS_RETURN(vfs_chmodat_from((struct vfs_base){0},path,mode,nofollow));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_chmod(const char *path,unsigned mode) {return vfs_chmodat(path,mode,0);}
int vfs_update_metadata_from(struct vfs_base base,const char *path,int fd,int nofollow,const struct inode_update *update) {
    VFS_GUARD;
    struct vfs_info st;
    const struct fs_ops *ops;
    const char *relative=NULL;
    char full[256];
    int backend=-1;
    struct descriptor *d=NULL;
    if(!update)VFS_RETURN(fail(K_EFAULT));
    if(path) {
        if(walk_at(base,path,full,0,0,nofollow?LINK_ITSELF:FOLLOW)<0)VFS_RETURN(-1);
        if(stat_resolved(full,&st)<0)VFS_RETURN(-1);
        path=full;
    } else {
        if(vfs_fstat(fd,&st)<0)VFS_RETURN(-1);
        d=&fds[fd-3];
        if(st.is_dir && d->path[0])path=d->path;
    }
    struct inode_update resolved=*update;
    if(update->ownership) {
        if(resolved.uid==UINT32_MAX)resolved.uid=st.uid;
        if(resolved.gid==UINT32_MAX)resolved.gid=st.gid;
        if(cred_uid && (st.uid!=cred_uid || resolved.uid!=st.uid ||
           (resolved.gid!=st.gid && resolved.gid!=cred_gid)))VFS_RETURN(fail(K_EPERM));
        update=&resolved;
    } else if(!update->mask)VFS_RETURN(0);
    else if(cred_uid && cred_uid!=st.uid) {
        if(update->explicit_time)VFS_RETURN(fail(K_EPERM));
        const struct ramfs_info info={.mode=st.mode,.uid=st.uid,.gid=st.gid};
        if(!permitted(&info,2))VFS_RETURN(fail(K_EACCES));
    }
    if(path) {
        const struct mount *mnt=resolve(path,&relative);
        if(!mnt || mnt->readonly)VFS_RETURN(fail(K_EROFS));
        ops=mnt->ops;
    } else if(d->detached_id) {
        for(unsigned i=0;i<FD_COUNT;i++)
            if(fds[i].refs && fds[i].detached_id==d->detached_id) {
                if(update->ownership){fds[i].directory.uid=update->uid;fds[i].directory.gid=update->gid;}
                change_times(&fds[i].directory.times,update);
            }
        VFS_RETURN(0);
    } else {
        ops=d->ops;
        backend=d->backend_fd;
    }
    int rc;
    if(ops==&ram_ops)rc=ramfs_update_metadata(relative,backend,update);
    else if(ops==&kfs_ops)rc=kfs_update_metadata(&diskfs,relative,backend,update);
    else VFS_RETURN(fail(K_EROFS));
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    cache_invalidate();
    VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_update_metadata(const char *path,int fd,int nofollow,const struct inode_update *update) {
    VFS_GUARD;
    VFS_RETURN(vfs_update_metadata_from((struct vfs_base){0},path,fd,nofollow,update));

    vfs_guard_leave(&vfs_guard_scope);
}
int vfs_fchmod(int fd,unsigned mode) {
    VFS_GUARD;
    struct vfs_info st;
    if(mode>07777U)VFS_RETURN(fail(K_EINVAL));
    if(vfs_fstat(fd,&st)<0)VFS_RETURN(-1);
    if(cred_uid!=0 && cred_uid!=st.uid)VFS_RETURN(fail(K_EPERM));
    if(cred_uid && cred_gid!=st.gid)mode&=~02000U;
    struct descriptor *d=&fds[fd-3];
    if(st.is_dir) {
        if(d->path[0])VFS_RETURN(chmod_resolved(d->path,mode));
        for(unsigned i=0;i<FD_COUNT;i++)
            if(fds[i].refs && fds[i].detached_id==d->detached_id)
                fds[i].directory.mode=mode;
        VFS_RETURN(0);
    }
    int rc;
    if(d->ops==&ram_ops)rc=ramfs_fchmod(d->backend_fd,mode);
    else if(d->ops==&kfs_ops)rc=kfs_fchmod(&diskfs,d->backend_fd,mode);
    else VFS_RETURN(fail(K_EROFS));
    if(rc<0)VFS_RETURN(fail(backend_errno(rc,K_EIO)));
    cache_invalidate();VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
int64_t vfs_lseek(int fd,int64_t offset,unsigned whence) {
    if(!slot(fd))return -(int64_t)K_EBADF;
    struct descriptor *d=&fds[fd-3];
    if(d->directory.is_dir) {
        /* Directory streams use the backend enumeration index as a cookie. */
        if(whence==1 && !offset)return (int64_t)d->offset;
        if(whence!=0 || offset<0 || (uint64_t)offset>UINT32_MAX)return -K_EINVAL;
        d->offset=(size_t)offset;
        return offset;
    }
    if(d->fifo || !d->ops->seek)return -(int64_t)K_ESPIPE;
    if(whence==3 || whence==4) {
        if(offset<0)return -K_EINVAL;
        struct vfs_info st;
        if(vfs_fstat(fd,&st)<0)return -vfs_errno();
        if((uint64_t)offset>st.size)return -K_ENXIO;
        if(whence==3 && (uint64_t)offset==st.size)return -K_ENXIO;
        /* Every byte before EOF may be reported as data. */
        if(whence==4)offset=(int64_t)st.size;
        whence=0;
    }
    uint64_t base=0;
    if(whence==1)base=d->offset;
    else if(whence==2) {
        struct ramfs_info info;
        if(!d->ops->fstat)return -(int64_t)K_EIO;
        int rc=d->ops->fstat(d->backend_fd,&info);
        if(rc<0)return -(int64_t)backend_errno(rc,K_EIO);
        base=info.size;
    } else if(whence!=0)return -(int64_t)K_EINVAL;
    /* Safe signed arithmetic for SEEK_SET/CUR/END and negative offsets. */
    if(base>0x7fffffffffffffffULL)return -(int64_t)K_EOVERFLOW;
    uint64_t target;
    if(offset<0) {
        uint64_t mag=(uint64_t)(-(offset+1))+1U;
        if(mag>base)return -(int64_t)K_EINVAL;
        target=base-mag;
    } else {
        if((uint64_t)offset>0x7fffffffffffffffULL-base)return -(int64_t)K_EOVERFLOW;
        target=base+(uint64_t)offset;
    }
    if(vfs_seek(fd,(size_t)target)<0)return -(int64_t)vfs_errno();
    return (int64_t)target;
}
int vfs_mount_info(unsigned index, struct vfs_mount_info *out) {
    VFS_GUARD;
    if(!out) VFS_RETURN(-1);
    /* Present the synthetic device namespace after filesystem mounts. */
    for(int pass=0;pass<2;pass++)
    for(int i=0;i<MOUNT_COUNT;i++) if(mounts[i].active &&
        (same(mounts[i].path,"/dev")?1:0)==pass) {
        if(index) { index--; continue; }
        const char *p=mounts[i].path;
        size_t j=0;
        while(p[j] && j<sizeof(out->path)-1) { out->path[j]=p[j]; j++; }
        out->path[j]=0;
        out->read_only=mounts[i].readonly||mounts[i].ops->write==0;
        unsigned opened=0;
        for(int k=0;k<FD_COUNT;k++)
            if(fds[k].refs && fds[k].ops==mounts[i].ops) opened++;
        out->open_descriptors=opened;
        VFS_RETURN(1);
    }
    VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
static unsigned vfs_failure_line;
unsigned vfs_selftest_failure_line(void) { return vfs_failure_line; }
int vfs_selftest(void) {
    VFS_GUARD;
    vfs_failure_line=0;
#define TEST_FAIL() do { ok=0; if(!vfs_failure_line) vfs_failure_line=__LINE__; } while(0)
    static const char message[]="vfs check";
    char readback[sizeof(message)]={0};
    int fd=vfs_open("/tmp/./../tmp/.vfs-check",VFS_READ|VFS_WRITE,1);
    if(fd<3) VFS_RETURN(0);
    int ok=vfs_write(fd,message,sizeof(message))==(int)sizeof(message)
        && vfs_seek(fd,0)==0
        && vfs_read(fd,readback,sizeof(readback))==(int)sizeof(readback);
    for(size_t i=0;i<sizeof(message);i++) if(readback[i]!=message[i]) TEST_FAIL();
    if(vfs_close(fd)!=0) TEST_FAIL();
    if(vfs_read(fd,readback,1)!=-1) TEST_FAIL();
    if(vfs_unlink("/tmp/.vfs-check")!=0) TEST_FAIL();
    if(vfs_open("/invalid",VFS_READ,0)!=-1) TEST_FAIL();
    if(vfs_open("/tmpish/no",VFS_READ,0)!=-1) TEST_FAIL();
    struct vfs_info info;
    struct vfs_dirent ent;
    if(vfs_stat("/",&info)!=0 || !info.is_dir) TEST_FAIL();
    if(vfs_stat("/tmp",&info)!=0 || !info.is_dir) TEST_FAIL();
    if(vfs_stat("/tmp/missing",&info)!=-1) TEST_FAIL();
    if(vfs_readdir("/",0,&ent)!=1 || !ent.is_dir) TEST_FAIL();
    if(vfs_readdir("/tmp/missing",0,&ent)!=-1) TEST_FAIL();
    if(vfs_mkdir("/tmp/vfs-dir")!=0) TEST_FAIL();
    if(vfs_mkdir("/tmp/vfs-dir/child")!=0) TEST_FAIL();
    if(vfs_rmdir("/tmp/vfs-dir")!=-1) TEST_FAIL();
    if(vfs_stat("/tmp/vfs-dir",&info)!=0 || !info.is_dir) TEST_FAIL();
    if(vfs_readdir("/tmp/vfs-dir",0,&ent)!=1 || !ent.is_dir) TEST_FAIL();
    int nested=vfs_open("/tmp/vfs-dir/child/nested",VFS_READ|VFS_WRITE,1);
    if(nested<3) TEST_FAIL();
    else {
        if(vfs_write(nested,message,sizeof(message))!=(int)sizeof(message)) TEST_FAIL();
        if(vfs_stat("/tmp/vfs-dir/child/nested",&info)!=0 || info.is_dir || info.size!=sizeof(message)) TEST_FAIL();
        if(vfs_readdir("/tmp/vfs-dir/child",0,&ent)!=1 || ent.is_dir || !same(ent.name,"nested")) TEST_FAIL();
        if(vfs_readdir("/tmp/vfs-dir/child",1,&ent)!=0) TEST_FAIL();
        if(vfs_unlink("/tmp/vfs-dir/child/nested")!=0) TEST_FAIL();
        if(vfs_open("/tmp/vfs-dir/child/nested",VFS_READ,0)!=-1) TEST_FAIL();
        if(vfs_seek(nested,0)!=0 || vfs_read(nested,readback,sizeof(readback))!=(int)sizeof(readback)) TEST_FAIL();
        for(size_t i=0;i<sizeof(message);i++) if(readback[i]!=message[i]) TEST_FAIL();
        if(vfs_close(nested)!=0) TEST_FAIL();
    }
    if(vfs_rmdir("/tmp/vfs-dir/child")!=0 || vfs_rmdir("/tmp/vfs-dir")!=0) TEST_FAIL();
    /* Access flags and invalid descriptors must be enforced by the VFS path. */
    int ro=vfs_open("/tmp/vfs-access",VFS_READ,1);
    if(ro<3) TEST_FAIL();
    else {
        if(vfs_write(ro,message,1)!=-1) TEST_FAIL();
        if(vfs_close(ro)!=0) TEST_FAIL();
    }
    int wo=vfs_open("/tmp/vfs-access",VFS_WRITE,0);
    if(wo<3) TEST_FAIL();
    else {
        if(vfs_read(wo,readback,1)!=-1) TEST_FAIL();
        if(vfs_close(wo)!=0) TEST_FAIL();
    }
    if(vfs_unlink("/tmp/vfs-access")!=0) TEST_FAIL();
    if(vfs_open("/tmp/vfs-missing/file",VFS_WRITE,1)!=-1) TEST_FAIL();
    if(vfs_close(2)!=-1 || vfs_read(2,readback,1)!=-1) TEST_FAIL();
    /* Rename files, directory trees and open handles without losing data. */
    if(vfs_mkdir("/tmp/vfs-move")!=0) TEST_FAIL();
    int moved=vfs_open("/tmp/vfs-move/before",VFS_READ|VFS_WRITE,1);
    if(moved<3) TEST_FAIL();
    else {
        if(vfs_write(moved,message,sizeof(message))!=(int)sizeof(message)) TEST_FAIL();
        if(vfs_rename("/tmp/vfs-move/before","/tmp/vfs-move/after")!=0) TEST_FAIL();
        if(vfs_stat("/tmp/vfs-move/before",&info)!=-1 || vfs_stat("/tmp/vfs-move/after",&info)!=0) TEST_FAIL();
        if(vfs_rename("/tmp/vfs-move","/tmp/vfs-moved")!=0) TEST_FAIL();
        if(vfs_stat("/tmp/vfs-moved/after",&info)!=0) TEST_FAIL();
        if(vfs_rename("/tmp/vfs-moved","/tmp/vfs-moved/child")!=-1) TEST_FAIL();
        if(vfs_rename("/tmp/vfs-moved/after","/tmp/vfs-move-back")!=0) TEST_FAIL();
        if(vfs_seek(moved,0)!=0 || vfs_read(moved,readback,sizeof(readback))!=(int)sizeof(readback)) TEST_FAIL();
        if(vfs_close(moved)!=0) TEST_FAIL();
        if(vfs_unlink("/tmp/vfs-move-back")!=0) TEST_FAIL();
    }
    if(vfs_rmdir("/tmp/vfs-moved")!=0) TEST_FAIL();
    /* Seeking beyond EOF must produce a zero-filled hole on write. */
    int sparse=vfs_open("/tmp/vfs-sparse",VFS_READ|VFS_WRITE,1);
    if(sparse<3) TEST_FAIL();
    else {
        char hole[8];
        if(vfs_seek(sparse,6)!=0 || vfs_write(sparse,"Z",1)!=1 || vfs_seek(sparse,0)!=0 || vfs_read(sparse,hole,7)!=7) TEST_FAIL();
        else { for(int i=0;i<6;i++) if(hole[i]!=0) TEST_FAIL(); if(hole[6]!='Z') TEST_FAIL(); }
        if(vfs_close(sparse)!=0) TEST_FAIL();
        if(vfs_unlink("/tmp/vfs-sparse")!=0) TEST_FAIL();
    }
    /* Truncation, zero-fill on extension, descriptor lifetime and bounds. */
    int truncfd=vfs_open("/tmp/vfs-truncate",VFS_READ|VFS_WRITE,1);
    if(truncfd<3) TEST_FAIL();
    else {
        char sample[8];
        if(vfs_write(truncfd,"abcdef",6)!=6) TEST_FAIL();
        if(vfs_truncate("/tmp/vfs-truncate",3)!=0) TEST_FAIL();
        if(vfs_stat("/tmp/vfs-truncate",&info)!=0 || info.size!=3) TEST_FAIL();
        if(vfs_ftruncate(truncfd,8)!=0) TEST_FAIL();
        if(vfs_seek(truncfd,0)!=0 || vfs_read(truncfd,sample,8)!=8) TEST_FAIL();
        if(sample[0]!='a'||sample[1]!='b'||sample[2]!='c') TEST_FAIL();
        for(int i=3;i<8;i++) if(sample[i]!=0) TEST_FAIL();
        if(vfs_ftruncate(truncfd,RAMFS_FILE_CAPACITY+1)!=-1) TEST_FAIL();
        if(vfs_stat("/tmp/vfs-truncate",&info)!=0 || info.size!=8) TEST_FAIL();
        if(vfs_unlink("/tmp/vfs-truncate")!=0) TEST_FAIL();
        if(vfs_ftruncate(truncfd,2)!=0) TEST_FAIL(); /* unlinked, still open */
        if(vfs_close(truncfd)!=0) TEST_FAIL();
    }
    if(vfs_truncate("/tmp/vfs-truncate",0)!=-1 || vfs_truncate("/tmp",0)!=-1) TEST_FAIL();
    int readonly=vfs_open("/tmp/vfs-readonly",VFS_READ,1);
    if(readonly<3) TEST_FAIL();
    else {
        if(vfs_ftruncate(readonly,0)!=-1) TEST_FAIL();
        if(vfs_close(readonly)!=0) TEST_FAIL();
        if(vfs_unlink("/tmp/vfs-readonly")!=0) TEST_FAIL();
    }
    /* Every mounted root and its ancestors must remain reachable. */
    struct vfs_mount_info protected_mount;
    for(unsigned i=0;vfs_mount_info(i,&protected_mount)==1;i++) {
        if(vfs_rmdir(protected_mount.path)!=-1 ||
           vfs_unlink(protected_mount.path)!=-1) TEST_FAIL();
        if(mount_match(protected_mount.path,"/mnt") &&
           (vfs_rmdir("/mnt")!=-1 || vfs_unlink("/mnt")!=-1)) TEST_FAIL();
    }
    struct vfs_mount_info mount_info;
    if(vfs_mount_info(0,&mount_info)!=1 || !same(mount_info.path,"/") || mount_info.read_only) TEST_FAIL();
    if(vfs_mount_info(MOUNT_COUNT,&mount_info)!=0 || vfs_mount_info(0,0)!=-1) TEST_FAIL();
    /* Normalize repeated separators, dot components and parent traversal. */
    if(vfs_stat("/tmp//./../tmp",&info)!=0 || !info.is_dir) TEST_FAIL();
    if(vfs_open("relative",VFS_READ,0)!=-1) TEST_FAIL();
    if(vfs_open("/tmp/vfs-bad-flags",4U,1)!=-1) TEST_FAIL();

    if(vfs_rmdir("/")!=-1 || vfs_unlink("/")!=-1) TEST_FAIL();
    VFS_RETURN(ok);
#undef TEST_FAIL

    vfs_guard_leave(&vfs_guard_scope);
}

static int mounted_on_disk(int mounted,int disk) {
    if(mounted<0)return 0;
    if(mounted==disk)return 1;
    struct block_identity id;
    return block_identity(mounted,&id) && id.parent==(uint32_t)disk;
}
/* Mode 0 requires blank boundaries, 1 resumes a matching installation, and
 * 2 permits replacement after the installer has obtained confirmation.
 * All modes reject mounted disks and their parent devices. */
int vfs_install_claim(int fd,int mode) {
    VFS_GUARD;
    if(cred_uid || !slot(fd) || fds[fd-3].ops!=&dev_ops)VFS_RETURN(-K_EACCES);
    int h=fds[fd-3].backend_fd;
    if(!dev_valid(h) || !is_block_kind(dev_handles[h].kind) || !(dev_handles[h].flags&VFS_WRITE))VFS_RETURN(-K_EACCES);
    if(install_handle>=0)VFS_RETURN(-K_EBUSY);
    int disk=(int)dev_handles[h].kind-7;
    struct block_identity id;
    if(!block_identity(disk,&id) || id.parent!=UINT32_MAX || id.sectors<2048 ||
       (id.flags&BLOCK_ID_INSTALL_SOURCE) ||
       (id.flags&(BLOCK_ID_INSTALLABLE|BLOCK_ID_WRITABLE|BLOCK_ID_FLUSH))!=
       (BLOCK_ID_INSTALLABLE|BLOCK_ID_WRITABLE|BLOCK_ID_FLUSH))VFS_RETURN(-K_EACCES);
    if(mode<0 || mode>2)VFS_RETURN(-K_EINVAL);
    if(mounted_on_disk(fat_mount_disk,disk) || mounted_on_disk(kilofs_mount_disk,disk) ||
       mounted_on_disk(ex_disk,disk) || mounted_on_disk(iso_disk,disk))
        VFS_RETURN(-K_EBUSY);
    for(unsigned i=0;i<EXTRA_KFS_COUNT;i++)
        if(mounted_on_disk(extra_disk[i],disk))VFS_RETURN(-K_EBUSY);
    uint8_t sector[512];
    if(mode==1) {
        if(!block_read(disk,KILONS_INSTALL_MARKER_LBA,sector))VFS_RETURN(-K_EIO);
        const char magic[]=KILONS_INSTALL_MARKER_MAGIC;
        for(unsigned i=0;i<8;i++)if(sector[i]!=(uint8_t)magic[i])VFS_RETURN(-K_EACCES);
        uint64_t n=0,inv=0;
        for(unsigned i=0;i<8;i++){n|=(uint64_t)sector[8+i]<<(8*i);inv|=(uint64_t)sector[16+i]<<(8*i);}
        if(n!=id.sectors || inv!=~n)VFS_RETURN(-K_EACCES);
        dev_handles[h].claimed=true;install_handle=h;VFS_RETURN(0);
    }
    if(mode==2) {
        dev_handles[h].claimed=true;install_handle=h;VFS_RETURN(0);
    }
    for(unsigned i=0;i<2048;i++) {
        uint64_t lba=i<1024?i:id.sectors-(2048-i);
        if(!block_read(disk,lba,sector))VFS_RETURN(-K_EIO);
        for(unsigned j=0;j<512;j++)if(sector[j])VFS_RETURN(-K_EEXIST);
    }
    dev_handles[h].claimed=true;install_handle=h;
    VFS_RETURN(0);

    vfs_guard_leave(&vfs_guard_scope);
}
