#include "internal.h"

/* Version 3 uses fixed-size block groups and no journal. The first block of
 * each group is a superblock copy and the second contains the group table.
 * Dirty volumes require an offline check before normal mounting. */
#define KFS_FEATURE_GROUPS 1U
#define KFS_GROUP_DESC_BYTES 16U

static unsigned write_rank(uint32_t block){
    unsigned offset=block%KFS_GROUP_BLOCKS;
    if(offset==2U || offset==3U)return 0;
    if(offset>=4U && offset<KFS_GROUP_META)return 3;
    return 1;
}

int kfs_write_home(struct kilofs *fs,uint32_t block,const uint8_t *data){
    if(!fs->dev.write || fs->readonly)return -K_EROFS;
    int rc=fs->dev.write(fs->dev.context,block,data);
    if(rc<0)fs->io_error=1;
    return rc;
}
static int flush_device(struct kilofs *fs){
    int rc=fs->dev.flush(fs->dev.context);
    if(rc<0)fs->io_error=1;
    return rc;
}
int kfs_cache_flush(struct kilofs *fs){
    if(!fs||!fs->dev.write||!fs->dev.flush)return -K_EINVAL;
    /* A barrier separates allocation maps, blocks, inodes and directory
     * entries. Per-slot rank can be raised by callers for indirect blocks
     * and directory data. Freed bits are held until references are durable. */
    for(unsigned rank=0;rank<5;rank++){
        int wrote=0;
        for(unsigned i=0;i<KFS_CACHE_SLOTS;i++){
            struct kfs_cache_slot *slot=&fs->cache[i];
            if(!slot->valid||!slot->dirty)continue;
            unsigned r=slot->rank>write_rank(slot->block)?slot->rank:write_rank(slot->block);
            if(r!=rank)continue;
            int rc=kfs_write_home(fs,slot->block,slot->data);if(rc<0)return rc;
            wrote=1;
        }
        if(wrote){
            int rc=flush_device(fs);if(rc<0)return rc;
            for(unsigned i=0;i<KFS_CACHE_SLOTS;i++){
                struct kfs_cache_slot *slot=&fs->cache[i];
                unsigned r=slot->rank>write_rank(slot->block)?slot->rank:write_rank(slot->block);
                if(slot->valid&&slot->dirty&&r==rank)slot->dirty=0;
            }
        }
    }
    return 0;
}
static int slot_for(struct kilofs *fs,uint32_t block,unsigned *out){
    if(block>=fs->dev.total_blocks)return -K_EINVAL;
    for(unsigned i=0;i<KFS_CACHE_SLOTS;i++)
        if(fs->cache[i].valid&&fs->cache[i].block==block){*out=i;return 0;}
    unsigned i=KFS_CACHE_SLOTS;
    for(unsigned j=0;j<KFS_CACHE_SLOTS;j++)if(!fs->cache[j].valid){i=j;break;}
    if(i==KFS_CACHE_SLOTS)i=fs->cursor++%KFS_CACHE_SLOTS;
    if(fs->cache[i].valid&&fs->cache[i].dirty){
        int rc=kfs_cache_flush(fs);if(rc<0)return rc;
    }
    int rc=fs->dev.read(fs->dev.context,block,fs->cache[i].data);
    if(rc<0){fs->cache[i].valid=0;return rc;}
    fs->cache[i].block=block;fs->cache[i].valid=1;fs->cache[i].dirty=0;
    fs->cache[i].rank=0;*out=i;return 0;
}
int kfs_cache_read(struct kilofs *fs,uint32_t block,uint8_t *dst){
    KFS_GUARD(fs);
    if(!fs||!dst||!fs->dev.read)KFS_RETURN(-K_EINVAL);
    unsigned i;int rc=slot_for(fs,block,&i);if(rc<0)KFS_RETURN(rc);
    kfs_copy(dst,fs->cache[i].data,KFS_BLOCK);KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_cache_slice(struct kilofs *fs,uint32_t block,unsigned offset,void *dst,size_t count){
    KFS_GUARD(fs);
    if(!fs || !dst || !fs->dev.read || offset>KFS_BLOCK || count>KFS_BLOCK-offset)
        KFS_RETURN(-K_EINVAL);
    unsigned slot;int rc=slot_for(fs,block,&slot);if(rc<0)KFS_RETURN(rc);
    kfs_copy(dst,fs->cache[slot].data+offset,count);
    KFS_RETURN(0);
}
int kfs_cache_write_rank(struct kilofs *fs,uint32_t block,const uint8_t *src,unsigned rank){
    KFS_GUARD(fs);
    if(!fs||!src||!fs->dev.write||fs->readonly)KFS_RETURN(-K_EROFS);
    unsigned i;int rc=slot_for(fs,block,&i);if(rc<0)KFS_RETURN(rc);
    kfs_copy(fs->cache[i].data,src,KFS_BLOCK);
    if(!fs->cache[i].dirty||rank>fs->cache[i].rank)fs->cache[i].rank=rank;
    fs->cache[i].dirty=1;KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_cache_write(struct kilofs *fs,uint32_t block,const uint8_t *src){
    return kfs_cache_write_rank(fs,block,src,0);
}
int kfs_sync(struct kilofs *fs){
    KFS_GUARD(fs);
    if(!fs||!fs->mounted)KFS_RETURN(-K_EINVAL);
    if(fs->readonly)KFS_RETURN(0);
    int rc=kfs_cache_flush(fs);if(rc<0)KFS_RETURN(rc);
    rc=kfs_release_pending(fs);if(rc<0)KFS_RETURN(rc);
    KFS_RETURN(flush_device(fs));

    kfs_guard_leave(&kfs_guard_scope);
}
static int super_write(struct kilofs *fs,unsigned state){
    kfs_zero(fs->scratch,KFS_BLOCK);
    kfs_p32(fs->scratch,KFS_MAGIC);kfs_p32(fs->scratch+4,KFS_FORMAT_VERSION);
    kfs_p32(fs->scratch+8,KFS_BLOCK);kfs_p32(fs->scratch+12,fs->dev.total_blocks);
    kfs_p32(fs->scratch+16,fs->groups);kfs_p32(fs->scratch+20,KFS_GROUP_BLOCKS);
    kfs_p32(fs->scratch+24,KFS_GROUP_INODES);kfs_p32(fs->scratch+28,KFS_ROOT);
    kfs_p32(fs->scratch+32,state);kfs_p32(fs->scratch+36,KFS_FEATURE_GROUPS);
    /* A dirty primary must reach stable storage before any metadata can
     * change. On clean shutdown, publish backups first and the primary last.
     * Mount checks every copy, so interrupted state changes fail closed. */
    int rc;
    if(state==KFS_STATE_DIRTY){
        rc=kfs_write_home(fs,0,fs->scratch);if(rc<0)return rc;
        rc=flush_device(fs);if(rc<0)return rc;
        for(unsigned g=1;g<fs->groups;g++){
            rc=kfs_write_home(fs,kfs_group_base(g),fs->scratch);if(rc<0)return rc;
        }
        if(fs->groups>1){rc=flush_device(fs);if(rc<0)return rc;}
    }else{
        for(unsigned g=1;g<fs->groups;g++){
            rc=kfs_write_home(fs,kfs_group_base(g),fs->scratch);if(rc<0)return rc;
        }
        if(fs->groups>1){rc=flush_device(fs);if(rc<0)return rc;}
        rc=kfs_write_home(fs,0,fs->scratch);if(rc<0)return rc;
        rc=flush_device(fs);if(rc<0)return rc;
    }
    fs->disk_state=state;return 0;
}
static int group_table_write(struct kilofs *fs){
    kfs_zero(fs->scratch,KFS_BLOCK);
    for(unsigned g=0;g<fs->groups;g++){
        uint8_t *p=fs->scratch+g*KFS_GROUP_DESC_BYTES;
        uint32_t base=kfs_group_base(g),length=fs->dev.total_blocks-base;
        if(length>KFS_GROUP_BLOCKS)length=KFS_GROUP_BLOCKS;
        kfs_p32(p,base);kfs_p32(p+4,length);
        kfs_p32(p+8,g*KFS_GROUP_INODES);kfs_p32(p+12,KFS_GROUP_INODES);
    }
    for(unsigned g=0;g<fs->groups;g++){
        int rc=kfs_write_home(fs,kfs_group_base(g)+1,fs->scratch);if(rc<0)return rc;
    }
    return flush_device(fs);
}
static void reset(struct kilofs *fs,struct kfs_device dev){
    fs->dev=dev;fs->cursor=0;fs->mounted=0;fs->readonly=0;fs->uid=0;fs->gid=0;
    fs->groups=(dev.total_blocks+KFS_GROUP_BLOCKS-1U)/KFS_GROUP_BLOCKS;
    fs->inode_count=fs->groups*KFS_GROUP_INODES;fs->data_start=KFS_DATA_START;
    fs->disk_state=0;fs->io_error=0;
    for(unsigned i=0;i<KFS_CACHE_SLOTS;i++){
        fs->cache[i].valid=0;fs->cache[i].dirty=0;fs->cache[i].rank=0;
    }
    for(unsigned i=0;i<KFS_HANDLES;i++)fs->handles[i].used=0;
    for(unsigned i=0;i<KFS_NAME_CACHE_SLOTS;i++)fs->names[i].valid=0;
    kfs_zero(fs->pending_blocks,sizeof fs->pending_blocks);
    kfs_zero(fs->pending_inodes,sizeof fs->pending_inodes);
}
static int reset_busy(const struct kilofs *fs){
    if(!fs||!fs->mounted)return 0;
    for(unsigned i=0;i<KFS_HANDLES;i++)if(fs->handles[i].used)return -K_EBUSY;
    for(unsigned i=0;i<KFS_CACHE_SLOTS;i++)
        if(fs->cache[i].valid&&fs->cache[i].dirty)return -K_EBUSY;
    for(unsigned i=0;i<sizeof fs->pending_blocks;i++)if(fs->pending_blocks[i])return -K_EBUSY;
    for(unsigned i=0;i<sizeof fs->pending_inodes;i++)if(fs->pending_inodes[i])return -K_EBUSY;
    return 0;
}
static int valid_device(struct kfs_device d,int write){
    if(!d.read||!d.flush||d.total_blocks<KFS_DATA_START+1||
       d.total_blocks>KFS_MAX_BLOCKS)return -K_EINVAL;
    uint32_t tail=d.total_blocks%KFS_GROUP_BLOCKS;
    if(tail && tail<=KFS_GROUP_META)return -K_EINVAL;
    if(write&&!d.write)return -K_EROFS;
    return 0;
}
int kfs_unmount(struct kilofs *fs){
    KFS_GUARD(fs);
    if(!fs||!fs->mounted)KFS_RETURN(-K_EINVAL);
    for(unsigned i=0;i<KFS_HANDLES;i++)if(fs->handles[i].used)KFS_RETURN(-K_EBUSY);
    if(!fs->readonly){
        int rc=kfs_sync(fs);if(rc<0)KFS_RETURN(rc);
        unsigned errors=0;
        rc=kfs_fsck(fs,&errors);if(rc<0)KFS_RETURN(rc);
        if(errors)KFS_RETURN(-K_EIO);
        rc=super_write(fs,KFS_STATE_CLEAN);if(rc<0)KFS_RETURN(rc);
    }
    fs->mounted=0;KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_format(struct kilofs *fs,struct kfs_device dev){
    KFS_GUARD(fs);
    if(!fs)KFS_RETURN(-K_EINVAL);
    int rc=valid_device(dev,1);if(rc<0)KFS_RETURN(rc);
    rc=reset_busy(fs);if(rc<0)KFS_RETURN(rc);
    if(fs->mounted){rc=kfs_unmount(fs);if(rc<0)KFS_RETURN(rc);}
    reset(fs,dev);
    rc=super_write(fs,KFS_STATE_DIRTY);if(rc<0)KFS_RETURN(rc);
    rc=group_table_write(fs);if(rc<0)KFS_RETURN(rc);
    for(unsigned g=0;g<fs->groups;g++){
        uint32_t base=kfs_group_base(g),length=dev.total_blocks-base;
        if(length>KFS_GROUP_BLOCKS)length=KFS_GROUP_BLOCKS;
        kfs_zero(fs->scratch,KFS_BLOCK);
        for(unsigned i=0;i<KFS_GROUP_META;i++)kfs_setbit(fs->scratch,i);
        for(unsigned i=length;i<KFS_GROUP_BLOCKS;i++)kfs_setbit(fs->scratch,i);
        rc=kfs_write_home(fs,base+2,fs->scratch);if(rc<0)KFS_RETURN(rc);
        kfs_zero(fs->scratch,KFS_BLOCK);
        if(!g){kfs_setbit(fs->scratch,0);kfs_setbit(fs->scratch,KFS_ROOT);}
        rc=kfs_write_home(fs,base+3,fs->scratch);if(rc<0)KFS_RETURN(rc);
        kfs_zero(fs->scratch,KFS_BLOCK);
        for(unsigned i=4;i<KFS_GROUP_META;i++){
            rc=kfs_write_home(fs,base+i,fs->scratch);if(rc<0)KFS_RETURN(rc);
        }
    }
    rc=flush_device(fs);if(rc<0)KFS_RETURN(rc);
    struct kfs_node root={0};root.kind=KFS_KIND_DIR;root.mode=0755;
    root.times=file_created();root.links=1;root.parent=KFS_ROOT;
    rc=kfs_inode_save(fs,KFS_ROOT,&root);if(rc<0)KFS_RETURN(rc);
    rc=kfs_cache_flush(fs);if(rc<0)KFS_RETURN(rc);
    fs->mounted=1;KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
static int mount_volume(struct kilofs *fs,struct kfs_device dev,int readonly,int checking){
    KFS_GUARD(fs);
    if(!fs)KFS_RETURN(-K_EINVAL);
    int rc=valid_device(dev,!readonly);if(rc<0)KFS_RETURN(rc);
    rc=reset_busy(fs);if(rc<0)KFS_RETURN(rc);
    if(fs->mounted){rc=kfs_unmount(fs);if(rc<0)KFS_RETURN(rc);}
    reset(fs,dev);fs->readonly=!!readonly;
    rc=dev.read(dev.context,0,fs->scratch);if(rc<0)KFS_RETURN(rc);
    unsigned state=kfs_u32(fs->scratch+32);
    if(kfs_u32(fs->scratch)!=KFS_MAGIC||kfs_u32(fs->scratch+4)!=KFS_FORMAT_VERSION||
       kfs_u32(fs->scratch+8)!=KFS_BLOCK||kfs_u32(fs->scratch+12)!=dev.total_blocks||
       kfs_u32(fs->scratch+16)!=fs->groups||kfs_u32(fs->scratch+20)!=KFS_GROUP_BLOCKS||
       kfs_u32(fs->scratch+24)!=KFS_GROUP_INODES||kfs_u32(fs->scratch+28)!=KFS_ROOT||
       kfs_u32(fs->scratch+36)!=KFS_FEATURE_GROUPS||
       (state!=KFS_STATE_CLEAN&&state!=KFS_STATE_DIRTY))KFS_RETURN(-K_EINVAL);
    if(state!=KFS_STATE_CLEAN&&!checking)KFS_RETURN(-K_EBUSY);
    fs->disk_state=state;
    for(unsigned g=0;g<fs->groups;g++){
        rc=dev.read(dev.context,kfs_group_base(g),fs->scratch);if(rc<0)KFS_RETURN(rc);
        if(kfs_u32(fs->scratch)!=KFS_MAGIC||kfs_u32(fs->scratch+4)!=KFS_FORMAT_VERSION||
           kfs_u32(fs->scratch+8)!=KFS_BLOCK||kfs_u32(fs->scratch+12)!=dev.total_blocks||
           kfs_u32(fs->scratch+16)!=fs->groups||kfs_u32(fs->scratch+20)!=KFS_GROUP_BLOCKS||
           kfs_u32(fs->scratch+24)!=KFS_GROUP_INODES||kfs_u32(fs->scratch+28)!=KFS_ROOT||
           kfs_u32(fs->scratch+36)!=KFS_FEATURE_GROUPS)KFS_RETURN(-K_EIO);
        unsigned copy_state=kfs_u32(fs->scratch+32);
        if(copy_state!=KFS_STATE_CLEAN&&copy_state!=KFS_STATE_DIRTY)KFS_RETURN(-K_EIO);
        if(copy_state!=state){if(!checking)KFS_RETURN(-K_EBUSY);fs->disk_state=KFS_STATE_DIRTY;}
        rc=dev.read(dev.context,kfs_group_base(g)+1,fs->scratch);if(rc<0)KFS_RETURN(rc);
        for(unsigned j=0;j<fs->groups;j++){
            const uint8_t *p=fs->scratch+j*KFS_GROUP_DESC_BYTES;
            uint32_t base=kfs_group_base(j),length=dev.total_blocks-base;
            if(length>KFS_GROUP_BLOCKS)length=KFS_GROUP_BLOCKS;
            if(kfs_u32(p)!=base||kfs_u32(p+4)!=length||
               kfs_u32(p+8)!=j*KFS_GROUP_INODES||kfs_u32(p+12)!=KFS_GROUP_INODES)KFS_RETURN(-K_EIO);
        }
    }
    struct kfs_node root;
    rc=kfs_inode_load(fs,KFS_ROOT,&root);
    if(rc<0||root.kind!=KFS_KIND_DIR)KFS_RETURN(-K_EIO);
    if(!readonly){rc=super_write(fs,KFS_STATE_DIRTY);if(rc<0)KFS_RETURN(rc);}
    fs->mounted=1;KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
int kfs_mount(struct kilofs *fs,struct kfs_device dev,int readonly){
    return mount_volume(fs,dev,readonly,0);
}
int kfs_mount_check(struct kilofs *fs,struct kfs_device dev,int readonly){
    return mount_volume(fs,dev,readonly,1);
}

int kfs_mount_recover(struct kilofs *fs,struct kfs_device dev,int *recovered){
    KFS_GUARD(fs);
    if(recovered)*recovered=0;
    int rc=kfs_mount(fs,dev,0);
    if(rc!=-K_EBUSY)KFS_RETURN(rc);
    /* Inspect without writes. This also validates every superblock and group
     * descriptor. Never guess at duplicate blocks or broken directory trees. */
    rc=kfs_mount_check(fs,dev,1);if(rc<0)KFS_RETURN(rc);
    unsigned errors=0;int structural=0;
    rc=kfs_fsck_assess(fs,&errors,&structural);
    int close_rc=kfs_unmount(fs);
    if(rc<0)KFS_RETURN(rc);
    if(close_rc<0)KFS_RETURN(close_rc);
    if(structural)KFS_RETURN(-K_EIO);
    /* The caller owns the device exclusively. Mark dirty before repairs,
     * then publish CLEAN only after a successful check and durable flush. */
    rc=kfs_mount_check(fs,dev,0);if(rc<0)KFS_RETURN(rc);
    if(errors)rc=kfs_fsck_repair(fs,&errors);
    if(rc<0 || errors){
        fs->mounted=0; /* Leave the on-disk volume dirty on failure. */
        KFS_RETURN(rc<0?rc:-K_EIO);
    }
    rc=kfs_unmount(fs);if(rc<0){fs->mounted=0;KFS_RETURN(rc);}
    rc=kfs_mount(fs,dev,0);
    if(!rc && recovered)*recovered=1;
    KFS_RETURN(rc);

    kfs_guard_leave(&kfs_guard_scope);
}

int kfs_grow(struct kilofs *fs,uint32_t blocks) {
    KFS_GUARD(fs);
    if(!fs || !fs->mounted || fs->readonly || blocks<=fs->dev.total_blocks)
        KFS_RETURN(-K_EINVAL);
    /* Growth changes allocation geometry and is restricted to offline use. */
    for(unsigned i=0;i<KFS_HANDLES;i++)if(fs->handles[i].used)KFS_RETURN(-K_EBUSY);
    struct kfs_device enlarged=fs->dev;enlarged.total_blocks=blocks;
    int rc=valid_device(enlarged,1);if(rc<0)KFS_RETURN(rc);
    unsigned errors=0;
    rc=kfs_fsck(fs,&errors);if(rc<0 || errors)KFS_RETURN(rc<0?rc:-K_EIO);
    rc=kfs_sync(fs);if(rc<0)KFS_RETURN(rc);
    uint32_t old=fs->dev.total_blocks;
    unsigned old_groups=fs->groups,new_groups=(blocks+KFS_GROUP_BLOCKS-1)/KFS_GROUP_BLOCKS;
    /* New group metadata is written before it is published in the table. */
    for(unsigned g=old_groups;g<new_groups;g++) {
        uint32_t base=kfs_group_base(g),len=blocks-base;
        if(len>KFS_GROUP_BLOCKS)len=KFS_GROUP_BLOCKS;
        kfs_zero(fs->scratch,KFS_BLOCK);
        for(unsigned i=0;i<KFS_GROUP_META;i++)kfs_setbit(fs->scratch,i);
        for(unsigned i=len;i<KFS_GROUP_BLOCKS;i++)kfs_setbit(fs->scratch,i);
        rc=kfs_write_home(fs,base+2,fs->scratch);if(rc<0)KFS_RETURN(rc);
        kfs_zero(fs->scratch,KFS_BLOCK);
        for(unsigned i=3;i<KFS_GROUP_META;i++) {
            rc=kfs_write_home(fs,base+i,fs->scratch);if(rc<0)KFS_RETURN(rc);
        }
    }
    rc=flush_device(fs);if(rc<0)KFS_RETURN(rc);
    if(old%KFS_GROUP_BLOCKS) {
        unsigned group=old/KFS_GROUP_BLOCKS,from=old%KFS_GROUP_BLOCKS;
        unsigned end=blocks-kfs_group_base(group);
        if(end>KFS_GROUP_BLOCKS)end=KFS_GROUP_BLOCKS;
        rc=kfs_cache_read(fs,kfs_bitmap_block(group,0),fs->scratch);if(rc<0)KFS_RETURN(rc);
        for(unsigned i=from;i<end;i++) {
            if(!kfs_bit(fs->scratch,i))KFS_RETURN(-K_EIO);
            kfs_clearbit(fs->scratch,i);
        }
        rc=kfs_cache_write(fs,kfs_bitmap_block(group,0),fs->scratch);if(rc<0)KFS_RETURN(rc);
        rc=kfs_cache_flush(fs);if(rc<0)KFS_RETURN(rc);
    }
    fs->dev.total_blocks=blocks;fs->groups=new_groups;
    fs->inode_count=new_groups*KFS_GROUP_INODES;
    rc=group_table_write(fs);if(rc<0)KFS_RETURN(rc);
    rc=super_write(fs,KFS_STATE_DIRTY);if(rc<0)KFS_RETURN(rc);
    KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
