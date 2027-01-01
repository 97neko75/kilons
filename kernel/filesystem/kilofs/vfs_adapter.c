#include "internal.h"
/* Process-global backend instance: one kilofs mount in the initial release.
 * The generic VFS owns pathname permissions and open-description lifetime.
 * These calls are serialized under one FS lock by their caller. */
static int get_node(struct kilofs *fs,const char *path,uint32_t *ino,struct kfs_node *node){
    int rc=kfs_path(fs,path,ino);if(rc<0)return rc;
    return kfs_inode_load(fs,*ino,node);
}
static int busy_inode(struct kilofs *fs,uint32_t ino){
    for(unsigned i=0;i<KFS_HANDLES;i++)if(fs->handles[i].used&&fs->handles[i].ino==ino)return 1;
    return 0;
}
int kfs_open(struct kilofs *fs,const char *path,unsigned flags,int create,unsigned mode){
    KFS_GUARD(fs);
    if(!fs||!fs->mounted||!path||!(flags&(KFS_READ|KFS_WRITE))||
       (flags&~(KFS_READ|KFS_WRITE)))KFS_RETURN(-K_EINVAL);
    if(fs->readonly&&(flags&KFS_WRITE))KFS_RETURN(-K_EROFS);
    unsigned slot=KFS_HANDLES;
    for(unsigned i=0;i<KFS_HANDLES;i++)if(!fs->handles[i].used){slot=i;break;}
    if(slot==KFS_HANDLES)KFS_RETURN(-K_ENFILE);
    uint32_t ino;struct kfs_node node;
    int rc=get_node(fs,path,&ino,&node);
    if(rc==-K_ENOENT&&create){
        if(fs->readonly)KFS_RETURN(-K_EROFS);
        uint32_t parent;char name[KFS_NAME_MAX+1];
        rc=kfs_parent(fs,path,&parent,name);if(rc<0)KFS_RETURN(rc);
        struct kfs_node pnode;rc=kfs_inode_load(fs,parent,&pnode);if(rc<0)KFS_RETURN(rc);
        if(pnode.kind!=KFS_KIND_DIR)KFS_RETURN(-K_ENOTDIR);
        rc=kfs_inode_allocate_near(fs,parent,&ino);if(rc<0)KFS_RETURN(rc);
        node=(struct kfs_node){0};node.kind=KFS_KIND_FILE;node.times=file_created();
        node.mode=(uint16_t)(mode&0777U);node.links=1;node.parent=parent;
        node.uid=fs->uid;node.gid=fs->gid;
        rc=kfs_inode_save(fs,ino,&node);
        if(rc<0){(void)kfs_inode_free(fs,ino);KFS_RETURN(rc);}
        rc=kfs_dir_add(fs,parent,name,ino,KFS_KIND_FILE);
        if(rc<0){(void)kfs_drop_inode(fs,ino,&node);KFS_RETURN(rc);}
    } else if(rc<0)KFS_RETURN(rc);
    if(node.kind!=KFS_KIND_FILE && node.kind!=KFS_KIND_FIFO)KFS_RETURN(-K_EISDIR);
    fs->handles[slot]=(struct kfs_handle){ino,0,flags,1};
    KFS_RETURN((int)slot);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_close(struct kilofs *fs,int fd){
    KFS_GUARD(fs);
    if(!fs||fd<0||fd>=(int)KFS_HANDLES||!fs->handles[fd].used)KFS_RETURN(-K_EBADF);
    uint32_t ino=fs->handles[fd].ino;
    struct kfs_node n;int rc=kfs_inode_load(fs,ino,&n);
    if(rc<0)KFS_RETURN(rc);
    int other=0;
    for(unsigned i=0;i<KFS_HANDLES;i++)
        if(i!=(unsigned)fd && fs->handles[i].used && fs->handles[i].ino==ino){other=1;break;}
    if(n.links==0&&!other){rc=kfs_drop_inode(fs,ino,&n);if(rc<0)KFS_RETURN(rc);}
    fs->handles[fd].used=0;
    KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_read(struct kilofs *fs,int fd,void *buf,size_t count){
    KFS_GUARD(fs);
    if(!fs||fd<0||fd>=(int)KFS_HANDLES||!fs->handles[fd].used)KFS_RETURN(-K_EBADF);
    struct kfs_handle *h=&fs->handles[fd];
    if(!(h->flags&KFS_READ))KFS_RETURN(-K_EBADF);
    struct kfs_node n;int rc=kfs_inode_load(fs,h->ino,&n);if(rc<0)KFS_RETURN(rc);
    if(n.kind!=KFS_KIND_FILE)KFS_RETURN(-K_ENOTSUP);
    rc=kfs_read_bytes(fs,&n,h->offset,buf,count);
    if(rc>=0 && count && !fs->readonly) {
        n.times.access=file_now();
        int update=kfs_inode_save(fs,h->ino,&n);
        if(update<0)KFS_RETURN(update);
    }
    if(rc>0)h->offset+=(uint64_t)rc;
    KFS_RETURN(rc);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_write(struct kilofs *fs,int fd,const void *buf,size_t count){
    KFS_GUARD(fs);
    if(!fs||fd<0||fd>=(int)KFS_HANDLES||!fs->handles[fd].used)KFS_RETURN(-K_EBADF);
    struct kfs_handle *h=&fs->handles[fd];
    if(!(h->flags&KFS_WRITE))KFS_RETURN(-K_EBADF);
    struct kfs_node n;int rc=kfs_inode_load(fs,h->ino,&n);if(rc<0)KFS_RETURN(rc);
    if(n.kind!=KFS_KIND_FILE)KFS_RETURN(-K_ENOTSUP);
    rc=kfs_write_bytes(fs,&n,h->offset,buf,count);
    if(rc>=0){
        if(rc && fs->uid)n.mode&=~06000U;
        if(rc)n.times.modify=n.times.change=file_now();
        int save=kfs_inode_save(fs,h->ino,&n);
        if(save<0)KFS_RETURN(save);
        h->offset+=(uint64_t)rc;
    }
    KFS_RETURN(rc);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_seek(struct kilofs *fs,int fd,uint64_t offset){
    KFS_GUARD(fs);
    if(!fs||fd<0||fd>=(int)KFS_HANDLES||!fs->handles[fd].used)KFS_RETURN(-K_EBADF);
    /* Seeking alone does not allocate blocks or grow the file. */
    fs->handles[fd].offset=offset;KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
static int info_from_node(struct kilofs *fs,uint32_t ino,const struct kfs_node *n,
                          struct kfs_info *out){
    out->times=n->times;
    int rc=kfs_node_block_count(fs,n,&out->blocks);if(rc<0)return rc;
    out->ino=ino;out->links=n->links;out->uid=n->uid;out->gid=n->gid;
    out->kind=n->kind;out->mode=n->mode;out->size=n->size;return 0;
}
int kfs_fstat(struct kilofs *fs,int fd,struct kfs_info *out){
    KFS_GUARD(fs);
    if(!fs||!out)KFS_RETURN(-K_EFAULT);
    if(fd<0||fd>=(int)KFS_HANDLES||!fs->handles[fd].used)KFS_RETURN(-K_EBADF);
    struct kfs_node n;uint32_t ino=fs->handles[fd].ino;
    int rc=kfs_inode_load(fs,ino,&n);if(rc<0)KFS_RETURN(rc);
    KFS_RETURN(info_from_node(fs,ino,&n,out));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_stat(struct kilofs *fs,const char *path,struct kfs_info *out){
    KFS_GUARD(fs);
    if(!fs||!out||!path)KFS_RETURN(-K_EINVAL);
    uint32_t ino;struct kfs_node n;
    int rc=get_node(fs,path,&ino,&n);if(rc<0)KFS_RETURN(rc);
    KFS_RETURN(info_from_node(fs,ino,&n,out));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_readdir(struct kilofs *fs,const char *path,unsigned idx,struct kfs_dirent *out){
    KFS_GUARD(fs);
    if(!out)KFS_RETURN(-K_EFAULT);
    uint32_t ino;struct kfs_node n;int rc=get_node(fs,path,&ino,&n);if(rc<0)KFS_RETURN(rc);
    KFS_RETURN(kfs_dir_index(fs,ino,idx,out));

    kfs_guard_leave(&kfs_guard_scope);
}
/* Publish the directory entry only after all inode data exists. */
static int create_node(struct kilofs *fs,const char *path,unsigned mode,const char *target,unsigned kind){
    size_t size=0;
    if(target) {
        while(target[size])if(++size>=256)return -K_ENAMETOOLONG;
        if(!size)return -K_ENOENT;
    }
    if(!fs||fs->readonly)return -K_EROFS;
    uint32_t parent;char name[KFS_NAME_MAX+1];
    int rc=kfs_parent(fs,path,&parent,name);if(rc<0)return rc;
    uint32_t exists;rc=kfs_dir_find(fs,parent,name,&exists,0);
    if(rc==0)return -K_EEXIST;
    if(rc!=-K_ENOENT)return rc;
    struct kfs_node pn;rc=kfs_inode_load(fs,parent,&pn);if(rc<0)return rc;
    if(pn.kind!=KFS_KIND_DIR)return -K_ENOTDIR;
    uint32_t ino;rc=kfs_inode_allocate_near(fs,parent,&ino);if(rc<0)return rc;
    struct kfs_node n={0};n.kind=(uint16_t)kind;n.mode=(uint16_t)(mode&07777U);
    n.times=file_created();n.links=1;n.parent=parent;n.uid=fs->uid;n.gid=fs->gid;
    if(target) {
        rc=kfs_write_bytes(fs,&n,0,target,size);
        if(rc!=(int)size) {
            (void)kfs_drop_inode(fs,ino,&n);
            return rc<0?rc:-K_ENOSPC;
        }
    }
    rc=kfs_inode_save(fs,ino,&n);
    if(rc<0){(void)kfs_drop_inode(fs,ino,&n);return rc;}
    rc=kfs_dir_add(fs,parent,name,ino,n.kind);
    if(rc<0){(void)kfs_drop_inode(fs,ino,&n);return rc;}
    return 0;
}
int kfs_mkdir(struct kilofs *fs,const char *path,unsigned mode) {
    KFS_GUARD(fs);
    KFS_RETURN(create_node(fs,path,mode,0,KFS_KIND_DIR));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_symlink(struct kilofs *fs,const char *target,const char *path) {
    KFS_GUARD(fs);
    if(!target)KFS_RETURN(-K_EFAULT);
    KFS_RETURN(create_node(fs,path,0777,target,KFS_KIND_SYMLINK));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_mknod(struct kilofs *fs,const char *path,unsigned mode,unsigned kind) {
    KFS_GUARD(fs);
    if(kind!=KFS_KIND_FIFO && kind!=KFS_KIND_SOCKET)KFS_RETURN(-K_EINVAL);
    KFS_RETURN(create_node(fs,path,mode,0,kind));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_readlink(struct kilofs *fs,const char *path,char *buf,size_t size) {
    KFS_GUARD(fs);
    struct kfs_node node;
    uint32_t ino;
    int rc=get_node(fs,path,&ino,&node);
    if(rc<0)KFS_RETURN(rc);
    if(node.kind!=KFS_KIND_SYMLINK)KFS_RETURN(-K_EINVAL);
    if(!node.size || node.size>=256)KFS_RETURN(-K_EIO);
    KFS_RETURN(kfs_read_bytes(fs,&node,0,buf,size));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_link(struct kilofs *fs,const char *source,const char *dest) {
    KFS_GUARD(fs);
    if(!fs || fs->readonly)KFS_RETURN(-K_EROFS);
    uint32_t ino,parent;
    struct kfs_node node;
    char leaf[KFS_NAME_MAX+1];
    int rc=get_node(fs,source,&ino,&node);
    if(rc<0)KFS_RETURN(rc);
    if(node.kind==KFS_KIND_DIR)KFS_RETURN(-K_EPERM);
    rc=kfs_parent(fs,dest,&parent,leaf);
    if(rc<0)KFS_RETURN(rc);
    if(node.links==UINT32_MAX)KFS_RETURN(-K_EOVERFLOW);
    struct kfs_node old=node;
    node.times.change=file_now();node.links++;
    rc=kfs_inode_save(fs,ino,&node);
    if(rc<0)KFS_RETURN(rc);
    rc=kfs_dir_add(fs,parent,leaf,ino,node.kind);
    if(rc<0){int rollback=kfs_inode_save(fs,ino,&old);if(rollback<0)KFS_RETURN(rollback);}
    KFS_RETURN(rc);

    kfs_guard_leave(&kfs_guard_scope);
}
static int delete_entry(struct kilofs *fs,const char *path,int directory){
    if(!fs||fs->readonly)return -K_EROFS;
    uint32_t parent;char name[KFS_NAME_MAX+1];
    int rc=kfs_parent(fs,path,&parent,name);if(rc<0)return rc;
    uint32_t ino;rc=kfs_dir_find(fs,parent,name,&ino,0);if(rc<0)return rc;
    struct kfs_node n;rc=kfs_inode_load(fs,ino,&n);if(rc<0)return rc;
    if(directory && n.kind!=KFS_KIND_DIR)return -K_ENOTDIR;
    if(!directory && n.kind==KFS_KIND_DIR)return -K_EISDIR;
    if(!n.links)return -K_EIO;
    if(directory){
        struct kfs_dirent e;rc=kfs_dir_index(fs,ino,0,&e);
        if(rc<0)return rc;
        if(rc>0)return -K_ENOTEMPTY;
    }
    n.times.change=file_now();n.links--;
    rc=kfs_inode_save(fs,ino,&n);if(rc<0)return rc;
    rc=kfs_dir_remove(fs,parent,name);
    if(rc<0){n.links++;(void)kfs_inode_save(fs,ino,&n);return rc;}
    if(!n.links && !busy_inode(fs,ino))return kfs_drop_inode(fs,ino,&n);
    return 0;
}
int kfs_unlink(struct kilofs *fs,const char *path){
    KFS_GUARD(fs);
    KFS_RETURN(delete_entry(fs,path,0));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_rmdir(struct kilofs *fs,const char *path){
    KFS_GUARD(fs);
    KFS_RETURN(delete_entry(fs,path,1));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_rename(struct kilofs *fs,const char *oldpath,const char *newpath){
    KFS_GUARD(fs);
    if(!fs||fs->readonly)KFS_RETURN(-K_EROFS);
    uint32_t oldparent,newparent;char oldname[KFS_NAME_MAX+1],newname[KFS_NAME_MAX+1];
    int rc=kfs_parent(fs,oldpath,&oldparent,oldname);if(rc<0)KFS_RETURN(rc);
    rc=kfs_parent(fs,newpath,&newparent,newname);if(rc<0)KFS_RETURN(rc);
    uint32_t ino;uint8_t kind;
    rc=kfs_dir_find(fs,oldparent,oldname,&ino,&kind);if(rc<0)KFS_RETURN(rc);
    if(oldparent==newparent&&kfs_equal(oldname,newname))KFS_RETURN(0);
    uint32_t unused;rc=kfs_dir_find(fs,newparent,newname,&unused,0);
    int replacing=rc==0;
    struct kfs_node victim={0};
    if(replacing) {
        if(unused==ino)KFS_RETURN(0);
        rc=kfs_inode_load(fs,unused,&victim);
        if(rc<0)KFS_RETURN(rc);
        if(!victim.links)KFS_RETURN(-K_EIO);
        if(victim.kind==KFS_KIND_DIR && kind!=KFS_KIND_DIR)KFS_RETURN(-K_EISDIR);
        if(victim.kind!=KFS_KIND_DIR && kind==KFS_KIND_DIR)KFS_RETURN(-K_ENOTDIR);
        if(victim.kind==KFS_KIND_DIR) {
            struct kfs_dirent first;
            rc=kfs_dir_index(fs,unused,0,&first);
            if(rc)KFS_RETURN(rc>0?-K_ENOTEMPTY:rc);
        }
    } else if(rc!=-K_ENOENT)KFS_RETURN(rc);
    struct kfs_node n;rc=kfs_inode_load(fs,ino,&n);if(rc<0)KFS_RETURN(rc);
    if(kind==KFS_KIND_DIR){
        uint32_t p=newparent;
        unsigned depth;
        for(depth=0;depth<fs->inode_count;depth++){
            if(p==ino)KFS_RETURN(-K_EINVAL);
            if(p==KFS_ROOT)break;
            struct kfs_node parent_node;rc=kfs_inode_load(fs,p,&parent_node);if(rc<0)KFS_RETURN(rc);
            if(parent_node.kind!=KFS_KIND_DIR || parent_node.parent==p)KFS_RETURN(-K_EIO);
            p=parent_node.parent;
        }
        if(depth==fs->inode_count)KFS_RETURN(-K_EIO);
    }
    if(replacing) {
        rc=kfs_dir_remove(fs,newparent,newname);
        if(rc<0)KFS_RETURN(rc);
    }
    rc=kfs_dir_add(fs,newparent,newname,ino,kind);
    if(rc<0)goto restore_dest;
    rc=kfs_dir_remove(fs,oldparent,oldname);
    if(rc<0)goto remove_new;
    n.parent=newparent;
    n.times.change=file_now();
    rc=kfs_inode_save(fs,ino,&n);
    if(rc<0) {
        (void)kfs_dir_add(fs,oldparent,oldname,ino,kind);
        goto remove_new;
    }
    if(!replacing)KFS_RETURN(0);
    victim.links--;
    victim.times.change=file_now();
    if(!victim.links && !busy_inode(fs,unused))KFS_RETURN(kfs_drop_inode(fs,unused,&victim));
    KFS_RETURN(kfs_inode_save(fs,unused,&victim));
remove_new:
    (void)kfs_dir_remove(fs,newparent,newname);
restore_dest:
    if(replacing)(void)kfs_dir_add(fs,newparent,newname,unused,victim.kind);
    KFS_RETURN(rc);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_truncate(struct kilofs *fs,const char *path,uint64_t size){
    KFS_GUARD(fs);
    uint32_t ino;struct kfs_node n;int rc=get_node(fs,path,&ino,&n);if(rc<0)KFS_RETURN(rc);
    if(n.kind!=KFS_KIND_FILE)KFS_RETURN(-K_EISDIR);
    KFS_RETURN(kfs_resize(fs,ino,&n,size));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_ftruncate(struct kilofs *fs,int fd,uint64_t size){
    KFS_GUARD(fs);
    if(!fs||fd<0||fd>=(int)KFS_HANDLES||!fs->handles[fd].used)KFS_RETURN(-K_EBADF);
    if(!(fs->handles[fd].flags&KFS_WRITE))KFS_RETURN(-K_EBADF);
    uint32_t ino=fs->handles[fd].ino;
    struct kfs_node n;int rc=kfs_inode_load(fs,ino,&n);if(rc<0)KFS_RETURN(rc);
    KFS_RETURN(kfs_resize(fs,ino,&n,size));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_update_metadata(struct kilofs *fs,const char *path,int fd,const struct inode_update *update) {
    KFS_GUARD(fs);
    if(!fs||!update)KFS_RETURN(-K_EFAULT);
    if(fs->readonly)KFS_RETURN(-K_EROFS);
    uint32_t ino;
    if(path) {
        int rc=kfs_path(fs,path,&ino);
        if(rc<0)KFS_RETURN(rc);
    } else {
        if(fd<0 || fd>=(int)KFS_HANDLES || !fs->handles[fd].used)KFS_RETURN(-K_EBADF);
        ino=fs->handles[fd].ino;
    }
    struct kfs_node node;
    int rc=kfs_inode_load(fs,ino,&node);
    if(rc<0)KFS_RETURN(rc);
    if(update->ownership) {
        node.uid=update->uid;
        node.gid=update->gid;
        if(node.kind==KFS_KIND_FILE)node.mode&=~06000U;
    }
    change_times(&node.times,update);
    KFS_RETURN(kfs_inode_save(fs,ino,&node));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_fchmod(struct kilofs *fs,int fd,unsigned mode) {
    KFS_GUARD(fs);
    if(!fs || fd<0 || fd>=(int)KFS_HANDLES || !fs->handles[fd].used)KFS_RETURN(-K_EBADF);
    if(fs->readonly)KFS_RETURN(-K_EROFS);
    uint32_t ino=fs->handles[fd].ino;
    struct kfs_node node;
    int rc=kfs_inode_load(fs,ino,&node);
    if(rc<0)KFS_RETURN(rc);
    node.times.change=file_now();node.mode=(uint16_t)(mode&07777);
    KFS_RETURN(kfs_inode_save(fs,ino,&node));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_chmod(struct kilofs *fs,const char *path,unsigned mode){
    KFS_GUARD(fs);
    if(!fs||fs->readonly)KFS_RETURN(-K_EROFS);
    uint32_t ino;struct kfs_node n;int rc=get_node(fs,path,&ino,&n);if(rc<0)KFS_RETURN(rc);
    n.times.change=file_now();n.mode=(uint16_t)(mode&07777U);KFS_RETURN(kfs_inode_save(fs,ino,&n));

    kfs_guard_leave(&kfs_guard_scope);
}
