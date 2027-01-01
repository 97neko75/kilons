#include "internal.h"

/* Check the reachable tree independently of the allocation maps. The work
 * arrays live in the filesystem object so a large volume cannot exhaust the
 * kernel stack. No disk writes are performed by the check pass. */
static int mark(struct kilofs *fs,uint32_t block){
    if(!kfs_data_valid(fs,block)||kfs_bit(fs->audit_seen,block))return -K_EIO;
    kfs_setbit(fs->audit_seen,block);return 0;
}
static int mark_node(struct kilofs *fs,const struct kfs_node *node){
    uint32_t used=(uint32_t)((node->size+KFS_BLOCK-1U)/KFS_BLOCK);
    for(unsigned i=0;i<KFS_DIRECT_BLOCKS;i++)if(node->direct[i]){
        if(i>=used||mark(fs,node->direct[i])<0)return -K_EIO;
    }
    if(node->indirect){
        if(used<=KFS_DIRECT_BLOCKS||mark(fs,node->indirect)<0)return -K_EIO;
        int rc=kfs_cache_read(fs,node->indirect,fs->scratch);if(rc<0)return rc;
        int found=0;
        for(unsigned i=0;i<KFS_POINTERS_PER_BLOCK;i++){
            uint32_t b=kfs_u32(fs->scratch+4*i);if(!b)continue;
            found=1;
            if(KFS_DIRECT_BLOCKS+i>=used||mark(fs,b)<0)return -K_EIO;
        }
        if(!found)return -K_EIO;
    }
    if(node->double_indirect){
        if(used<=KFS_DIRECT_BLOCKS+KFS_POINTERS_PER_BLOCK||
           mark(fs,node->double_indirect)<0)return -K_EIO;
        int found=0;
        for(unsigned outer=0;outer<KFS_POINTERS_PER_BLOCK;outer++){
            int rc=kfs_cache_read(fs,node->double_indirect,fs->scratch);if(rc<0)return rc;
            uint32_t level=kfs_u32(fs->scratch+4*outer);if(!level)continue;
            found=1;
            uint32_t base=KFS_DIRECT_BLOCKS+KFS_POINTERS_PER_BLOCK+outer*KFS_POINTERS_PER_BLOCK;
            if(base>=used||mark(fs,level)<0)return -K_EIO;
            rc=kfs_cache_read(fs,level,fs->scratch);if(rc<0)return rc;
            int populated=0;
            for(unsigned i=0;i<KFS_POINTERS_PER_BLOCK;i++){
                uint32_t b=kfs_u32(fs->scratch+4*i);if(!b)continue;
                populated=1;
                if(base+i>=used||mark(fs,b)<0)return -K_EIO;
            }
            if(!populated)return -K_EIO;
        }
        if(!found)return -K_EIO;
    }
    return 0;
}
/* Compare against a prior directory slot. The caller keeps the current
 * name in a local buffer because the block cache uses fs->scratch. */
static int same_name(struct kilofs *fs,struct kfs_node *dir,unsigned slot,
                     const uint8_t *name,unsigned len) {
    uint32_t block;
    int rc=kfs_data_block_get(fs,dir,slot/32,0,&block);
    if(rc<0 || !block)return rc<0?rc:-K_EIO;
    rc=kfs_cache_read(fs,block,fs->scratch);if(rc<0)return rc;
    const uint8_t *p=fs->scratch+(slot%32)*KFS_DIRENT_BYTES;
    if(!kfs_u32(p) || p[5]!=len)return 0;
    for(unsigned i=0;i<len;i++)if(p[6+i]!=name[i])return 0;
    return 1;
}
/* Hash slots hold directory slot + 1. If the bounded table fills, scan
 * earlier slots to retain correctness for very large directories. */
static int duplicate_name(struct kilofs *fs,struct kfs_node *dir,unsigned slot,
                          const uint8_t *name,unsigned len) {
    uint32_t hash=2166136261U;
    for(unsigned i=0;i<len;i++)hash=(hash^name[i])*16777619U;
    const unsigned capacity=sizeof fs->audit_names/sizeof fs->audit_names[0];
    for(unsigned n=0;n<capacity;n++) {
        unsigned bucket=(hash+n)%capacity,prior=fs->audit_names[bucket];
        if(!prior){fs->audit_names[bucket]=slot+1;return 0;}
        int rc=same_name(fs,dir,prior-1,name,len);
        if(rc)return rc;
    }
    for(unsigned prior=0;prior<slot;prior++) {
        int rc=same_name(fs,dir,prior,name,len);
        if(rc)return rc;
    }
    return 0;
}
static int inspect(struct kilofs *fs,unsigned *errors,int *structural){
    unsigned bad=0;*structural=0;
    kfs_zero(fs->audit_seen,sizeof fs->audit_seen);
    kfs_zero(fs->audit_kind,sizeof fs->audit_kind);
    kfs_zero(fs->audit_entry_kind,sizeof fs->audit_entry_kind);
    kfs_zero(fs->audit_refs,sizeof fs->audit_refs);
    kfs_zero(fs->audit_links,sizeof fs->audit_links);
    kfs_zero(fs->audit_parent,sizeof fs->audit_parent);
    kfs_zero(fs->audit_owner,sizeof fs->audit_owner);
    kfs_zero(fs->audit_blocks,sizeof fs->audit_blocks);
    kfs_zero(fs->audit_inodes,sizeof fs->audit_inodes);
    for(unsigned g=0;g<fs->groups;g++){
        int rc=kfs_cache_read(fs,kfs_bitmap_block(g,0),fs->scratch);if(rc<0)return rc;
        kfs_copy(fs->audit_blocks+g*(KFS_GROUP_BLOCKS/8),fs->scratch,KFS_GROUP_BLOCKS/8);
        rc=kfs_cache_read(fs,kfs_bitmap_block(g,1),fs->scratch);if(rc<0)return rc;
        kfs_copy(fs->audit_inodes+g*(KFS_GROUP_INODES/8),fs->scratch,KFS_GROUP_INODES/8);
        uint32_t base=kfs_group_base(g),len=fs->dev.total_blocks-base;
        if(len>KFS_GROUP_BLOCKS)len=KFS_GROUP_BLOCKS;
        for(unsigned i=0;i<KFS_GROUP_META;i++)kfs_setbit(fs->audit_seen,base+i);
        for(unsigned i=len;i<KFS_GROUP_BLOCKS;i++){
            kfs_setbit(fs->audit_seen,base+i);
            if(!kfs_bit(fs->audit_blocks,base+i)){bad++;*structural=1;}
        }
        for(unsigned i=KFS_GROUP_INODES;i<KFS_BLOCK*8U;i++)
            if(kfs_bit(fs->scratch,i)){bad++;*structural=1;}
    }
    if(!kfs_bit(fs->audit_inodes,0)){bad++;*structural=1;}
    unsigned head=0,tail=0;
    struct kfs_node root;int rc=kfs_inode_load(fs,KFS_ROOT,&root);
    if(rc<0||root.kind!=KFS_KIND_DIR||root.parent!=KFS_ROOT){
        *errors=1;*structural=1;return 0;
    }
    fs->audit_kind[KFS_ROOT]=KFS_KIND_DIR;
    fs->audit_links[KFS_ROOT]=root.links;
    if(root.links!=1)bad++;
    fs->audit_queue[tail++]=KFS_ROOT;
    rc=mark_node(fs,&root);
    if(rc<0){bad++;*structural=1;}
    while(head<tail){
        uint32_t ino=fs->audit_queue[head++];
        struct kfs_node dir;rc=kfs_inode_load(fs,ino,&dir);
        if(rc<0||dir.kind!=KFS_KIND_DIR){bad++;*structural=1;continue;}
        unsigned slots=(unsigned)(dir.size/KFS_DIRENT_BYTES);
        kfs_zero(fs->audit_names,sizeof fs->audit_names);
        for(unsigned j=0;j<slots;j++){
            uint32_t block;rc=kfs_data_block_get(fs,&dir,j/32,0,&block);
            if(rc<0||!block){bad++;*structural=1;continue;}
            rc=kfs_cache_read(fs,block,fs->scratch);if(rc<0)return rc;
            const uint8_t *p=fs->scratch+(j%32)*KFS_DIRENT_BYTES;
            uint32_t target=kfs_u32(p);unsigned kind=p[4],len=p[5];
            if(!target){if(kind||len){bad++;*structural=1;}continue;}
            if(target>=fs->inode_count||target==KFS_ROOT||
               kind<KFS_KIND_FILE||kind>KFS_KIND_SOCKET||!kfs_name_bytes_valid(p+6,len)){
                bad++;*structural=1;continue;
            }
            uint8_t name[KFS_NAME_MAX];
            kfs_copy(name,p+6,len);
            rc=duplicate_name(fs,&dir,j,name,len);
            if(rc<0)return rc;
            if(rc){bad++;*structural=1;continue;}
            fs->audit_refs[target]++;
            if(fs->audit_kind[target]){
                if(fs->audit_kind[target]!=kind||kind==KFS_KIND_DIR){bad++;*structural=1;}
                continue;
            }
            struct kfs_node child;rc=kfs_inode_load(fs,target,&child);
            if(rc<0||child.kind!=kind){bad++;*structural=1;continue;}
            fs->audit_kind[target]=(uint8_t)kind;fs->audit_links[target]=child.links;
            fs->audit_parent[target]=child.parent;fs->audit_owner[target]=ino;
            rc=mark_node(fs,&child);
            if(rc<0){bad++;*structural=1;}
            if(kind==KFS_KIND_DIR){
                if(child.parent!=ino||tail>=fs->inode_count){bad++;*structural=1;continue;}
                fs->audit_queue[tail++]=target;
            }
        }
    }
    for(uint32_t ino=2;ino<fs->inode_count;ino++){
        if(fs->audit_kind[ino]){
            /* A coherent directory tree determines the correct link count.
             * Directory hard links and cycles were already rejected above. */
            if(fs->audit_refs[ino]!=fs->audit_links[ino])bad++;
        }else if(kfs_bit(fs->audit_inodes,ino)&&!kfs_bit(fs->pending_inodes,ino)){
            /* An unlinked open file is live until the last close. */
            int open=0;
            for(unsigned h=0;h<KFS_HANDLES;h++)
                if(fs->handles[h].used&&fs->handles[h].ino==ino){open=1;break;}
            struct kfs_node n;
            rc=kfs_inode_load(fs,ino,&n);
            if(rc<0 || mark_node(fs,&n)<0){
                bad++;*structural=1;
            }else if(open){
                if(n.links){bad++;*structural=1;}
            }else if(n.kind!=KFS_KIND_DIR){
                /* Preserve orphaned files, symlinks and special nodes.
                 * Repair can attach them under lost+found. */
                fs->audit_entry_kind[ino]=(uint8_t)n.kind;
                bad++;
            }else {
                /* A disconnected directory may contain a second tree.
                 * Do not guess how to splice it into the root. */
                bad++;*structural=1;
            }
        }
    }
    for(uint32_t ino=1;ino<fs->inode_count;ino++)
        if(fs->audit_kind[ino]&&!kfs_bit(fs->audit_inodes,ino))bad++;
    for(uint32_t b=0;b<fs->dev.total_blocks;b++){
        int actual=kfs_bit(fs->audit_blocks,b),expected=kfs_bit(fs->audit_seen,b);
        if(actual&&!expected&&kfs_bit(fs->pending_blocks,b))continue;
        if(actual!=expected){bad++;if(actual)*structural=1;}
    }
    *errors=bad;return 0;
}
int kfs_fsck_assess(struct kilofs *fs,unsigned *errors,int *structural){
    KFS_GUARD(fs);
    if(!fs||!errors||!structural||!fs->mounted)KFS_RETURN(-K_EINVAL);
    KFS_RETURN(inspect(fs,errors,structural));

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_fsck(struct kilofs *fs,unsigned *errors){
    int structural;
    return kfs_fsck_assess(fs,errors,&structural);
}
/* Use decimal inode numbers for recovery names without depending on libc. */
static void recovery_name(uint32_t ino,char name[32]){
    static const char prefix[]="lost+found/inode-";
    unsigned n=0;while(prefix[n]){name[n]=prefix[n];n++;}
    char digits[10];unsigned count=0;
    do{digits[count++]=(char)('0'+ino%10);ino/=10;}while(ino);
    while(count)name[n++]=digits[--count];
    name[n]=0;
}
static int recover_orphans(struct kilofs *fs){
    int needed=0;
    for(uint32_t ino=2;ino<fs->inode_count;ino++)
        if(fs->audit_entry_kind[ino]){needed=1;break;}
    if(!needed)return 0;
    uint32_t parent;struct kfs_node dir;
    int rc=kfs_path(fs,"lost+found",&parent);
    if(rc==-K_ENOENT){
        rc=kfs_mkdir(fs,"lost+found",0700);if(rc<0)return rc;
        rc=kfs_path(fs,"lost+found",&parent);
    }
    if(rc<0)return rc;
    rc=kfs_inode_load(fs,parent,&dir);
    if(rc<0 || dir.kind!=KFS_KIND_DIR)return -K_EIO;
    for(uint32_t ino=2;ino<fs->inode_count;ino++){
        if(!fs->audit_entry_kind[ino])continue;
        char path[32];recovery_name(ino,path);
        const char *name=path+sizeof("lost+found/")-1;
        uint32_t existing;
        rc=kfs_dir_find(fs,parent,name,&existing,NULL);
        if(rc==0)return -K_EEXIST;
        if(rc!=-K_ENOENT)return rc;
        struct kfs_node node;
        rc=kfs_inode_load(fs,ino,&node);if(rc<0)return rc;
        struct kfs_node original=node;
        node.parent=parent;node.links=1;node.times.change=file_now();
        rc=kfs_inode_save(fs,ino,&node);if(rc<0)return rc;
        rc=kfs_dir_add(fs,parent,name,ino,(uint8_t)node.kind);
        if(rc<0){(void)kfs_inode_save(fs,ino,&original);return rc;}
    }
    return 0;
}
/* Repair missing allocation bits and link counts proven by a coherent
 * tree. Preserve recoverable orphan non-directories in lost+found.
 * Duplicate pointers and malformed directories require manual recovery. */
int kfs_fsck_repair(struct kilofs *fs,unsigned *errors){
    KFS_GUARD(fs);
    if(!fs||!errors||!fs->mounted)KFS_RETURN(-K_EINVAL);
    if(fs->readonly)KFS_RETURN(-K_EROFS);
    for(unsigned h=0;h<KFS_HANDLES;h++)if(fs->handles[h].used)KFS_RETURN(-K_EBUSY);
    int rc=kfs_sync(fs);if(rc<0)KFS_RETURN(rc);
    int structural=0;rc=inspect(fs,errors,&structural);if(rc<0)KFS_RETURN(rc);
    if(structural)KFS_RETURN(-K_EIO);
    if(!*errors)KFS_RETURN(0);
    if(fs->audit_links[KFS_ROOT]!=1){
        struct kfs_node root;
        rc=kfs_inode_load(fs,KFS_ROOT,&root);if(rc<0)KFS_RETURN(rc);
        root.links=1;
        rc=kfs_inode_save(fs,KFS_ROOT,&root);if(rc<0)KFS_RETURN(rc);
    }
    for(uint32_t ino=2;ino<fs->inode_count;ino++){
        if(!fs->audit_kind[ino] || fs->audit_refs[ino]==fs->audit_links[ino])continue;
        struct kfs_node node;
        rc=kfs_inode_load(fs,ino,&node);if(rc<0)KFS_RETURN(rc);
        node.links=fs->audit_refs[ino];
        rc=kfs_inode_save(fs,ino,&node);if(rc<0)KFS_RETURN(rc);
    }
    for(unsigned g=0;g<fs->groups;g++){
        uint32_t base=kfs_group_base(g);
        kfs_zero(fs->scratch,KFS_BLOCK);
        kfs_copy(fs->scratch,fs->audit_seen+g*(KFS_GROUP_BLOCKS/8),KFS_GROUP_BLOCKS/8);
        rc=kfs_cache_write(fs,kfs_bitmap_block(g,0),fs->scratch);if(rc<0)KFS_RETURN(rc);
        kfs_zero(fs->scratch,KFS_BLOCK);
        kfs_copy(fs->scratch,fs->audit_inodes+g*(KFS_GROUP_INODES/8),KFS_GROUP_INODES/8);
        for(unsigned i=0;i<KFS_GROUP_INODES;i++)
            if(fs->audit_kind[g*KFS_GROUP_INODES+i] ||
               fs->audit_entry_kind[g*KFS_GROUP_INODES+i])kfs_setbit(fs->scratch,i);
        (void)base;
        rc=kfs_cache_write(fs,kfs_bitmap_block(g,1),fs->scratch);if(rc<0)KFS_RETURN(rc);
    }
    rc=kfs_sync(fs);if(rc<0)KFS_RETURN(rc);
    rc=recover_orphans(fs);if(rc<0)KFS_RETURN(rc);
    rc=kfs_sync(fs);if(rc<0)KFS_RETURN(rc);
    KFS_RETURN(kfs_fsck(fs,errors));

    kfs_guard_leave(&kfs_guard_scope);
}
