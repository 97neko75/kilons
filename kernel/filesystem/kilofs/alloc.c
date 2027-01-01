#include "internal.h"
/* Allocation maps are per group. Frees are deferred until all references
 * have been written and flushed. This avoids reusing a block still reachable
 * from the on-disk tree after an interrupted write. */
static int change_bit(struct kilofs *fs,unsigned group,int inode,unsigned bit,int value){
    uint32_t block=kfs_bitmap_block(group,inode);
    int rc=kfs_cache_read(fs,block,fs->scratch);if(rc<0)return rc;
    if(value)kfs_setbit(fs->scratch,bit);else kfs_clearbit(fs->scratch,bit);
    return kfs_cache_write_rank(fs,block,fs->scratch,0);
}
/* Prefer the block group containing the inode or the previous data block.
 * Search the rest of the group and then wrap through other groups before
 * reporting ENOSPC. The hint is advisory and never used as an allocation bit. */
int kfs_block_allocate_near(struct kilofs *fs,uint32_t hint,uint32_t *out){
    if(!fs||!out||fs->readonly)return -K_EROFS;
    unsigned preferred=hint<fs->dev.total_blocks?hint/KFS_GROUP_BLOCKS:0;
    unsigned offset=hint<fs->dev.total_blocks?hint%KFS_GROUP_BLOCKS:0;
    int retried=0;
retry:
    for(unsigned pass=0;pass<fs->groups;pass++){
        unsigned g=(preferred+pass)%fs->groups;
        uint32_t base=kfs_group_base(g),len=fs->dev.total_blocks-base;
        if(len>KFS_GROUP_BLOCKS)len=KFS_GROUP_BLOCKS;
        int rc=kfs_cache_read(fs,kfs_bitmap_block(g,0),fs->scratch);if(rc<0)return rc;
        unsigned start=pass==0 && offset>=KFS_GROUP_META && offset+1<len?
                       offset+1:KFS_GROUP_META;
        for(unsigned n=0;n<len-KFS_GROUP_META;n++){
            unsigned i=KFS_GROUP_META+(start-KFS_GROUP_META+n)%(len-KFS_GROUP_META);
            if(kfs_bit(fs->scratch,i))continue;
            uint32_t block=base+i;
            rc=change_bit(fs,g,0,i,1);if(rc<0)return rc;
            kfs_zero(fs->scratch,KFS_BLOCK);
            rc=kfs_write_home(fs,block,fs->scratch);
            if(rc==0)rc=kfs_cache_write_rank(fs,block,fs->scratch,1);
            if(rc<0){(void)change_bit(fs,g,0,i,0);return rc;}
            *out=block;return 0;
        }
    }
    if(!retried){
        for(unsigned i=0;i<sizeof fs->pending_blocks;i++)if(fs->pending_blocks[i]){
            int rc=kfs_sync(fs);if(rc<0)return rc;
            retried=1;goto retry;
        }
    }
    return -K_ENOSPC;
}
int kfs_block_allocate(struct kilofs *fs,uint32_t *out){
    return kfs_block_allocate_near(fs,0,out);
}
int kfs_block_free(struct kilofs *fs,uint32_t block){
    if(!fs||fs->readonly)return -K_EROFS;
    if(!kfs_data_valid(fs,block))return -K_EINVAL;
    if(kfs_bit(fs->pending_blocks,block))return -K_EIO;
    unsigned g=block/KFS_GROUP_BLOCKS,b=block%KFS_GROUP_BLOCKS;
    int rc=kfs_cache_read(fs,kfs_bitmap_block(g,0),fs->scratch);if(rc<0)return rc;
    if(!kfs_bit(fs->scratch,b))return -K_EIO;
    kfs_setbit(fs->pending_blocks,block);return 0;
}
int kfs_inode_allocate_near(struct kilofs *fs,uint32_t parent,uint32_t *out){
    if(!fs||!out||fs->readonly)return -K_EROFS;
    unsigned preferred=parent<fs->inode_count?parent/KFS_GROUP_INODES:0;
    int retried=0;
retry:
    for(unsigned pass=0;pass<fs->groups;pass++){
        unsigned g=(preferred+pass)%fs->groups;
        int rc=kfs_cache_read(fs,kfs_bitmap_block(g,1),fs->scratch);if(rc<0)return rc;
        for(unsigned i=g?0:2;i<KFS_GROUP_INODES;i++)if(!kfs_bit(fs->scratch,i)){
            rc=change_bit(fs,g,1,i,1);if(rc<0)return rc;
            *out=g*KFS_GROUP_INODES+i;return 0;
        }
    }
    if(!retried){
        for(unsigned i=0;i<sizeof fs->pending_inodes;i++)if(fs->pending_inodes[i]){
            int rc=kfs_sync(fs);if(rc<0)return rc;
            retried=1;goto retry;
        }
    }
    return -K_ENOSPC;
}
int kfs_inode_allocate(struct kilofs *fs,uint32_t *out){
    return kfs_inode_allocate_near(fs,KFS_ROOT,out);
}
int kfs_inode_free(struct kilofs *fs,uint32_t ino){
    if(!fs||fs->readonly)return -K_EROFS;
    if(ino<=KFS_ROOT||ino>=fs->inode_count)return -K_EINVAL;
    if(kfs_bit(fs->pending_inodes,ino))return -K_EIO;
    int rc=kfs_cache_read(fs,kfs_bitmap_block(ino/KFS_GROUP_INODES,1),fs->scratch);
    if(rc<0)return rc;
    if(!kfs_bit(fs->scratch,ino%KFS_GROUP_INODES))return -K_EIO;
    kfs_setbit(fs->pending_inodes,ino);return 0;
}
/* Called after data, pointer blocks, inodes and directory entries have been
 * flushed. Inode contents are cleared before their allocation bits. */
int kfs_release_pending(struct kilofs *fs){
    int dirty=0;
    for(uint32_t ino=2;ino<fs->inode_count;ino++)if(kfs_bit(fs->pending_inodes,ino)){
        uint32_t block=kfs_inode_block(ino);
        int rc=kfs_cache_read(fs,block,fs->scratch);if(rc<0)return rc;
        kfs_zero(fs->scratch+kfs_inode_offset(ino),128);
        rc=kfs_cache_write_rank(fs,block,fs->scratch,3);if(rc<0)return rc;
        dirty=1;
    }
    if(dirty){int rc=kfs_cache_flush(fs);if(rc<0)return rc;
        rc=fs->dev.flush(fs->dev.context);if(rc<0){fs->io_error=1;return rc;}}
    for(unsigned g=0;g<fs->groups;g++){
        int changed=0;
        uint32_t base=kfs_group_base(g),len=fs->dev.total_blocks-base;
        if(len>KFS_GROUP_BLOCKS)len=KFS_GROUP_BLOCKS;
        int rc=kfs_cache_read(fs,kfs_bitmap_block(g,0),fs->scratch);if(rc<0)return rc;
        for(unsigned i=KFS_GROUP_META;i<len;i++)if(kfs_bit(fs->pending_blocks,base+i)){
            kfs_clearbit(fs->scratch,i);changed=1;
        }
        if(changed){rc=kfs_cache_write_rank(fs,kfs_bitmap_block(g,0),fs->scratch,0);if(rc<0)return rc;}
        changed=0;
        rc=kfs_cache_read(fs,kfs_bitmap_block(g,1),fs->scratch);if(rc<0)return rc;
        for(unsigned i=0;i<KFS_GROUP_INODES;i++)if(kfs_bit(fs->pending_inodes,g*KFS_GROUP_INODES+i)){
            kfs_clearbit(fs->scratch,i);changed=1;
        }
        if(changed){rc=kfs_cache_write_rank(fs,kfs_bitmap_block(g,1),fs->scratch,0);if(rc<0)return rc;}
    }
    int rc=kfs_cache_flush(fs);if(rc<0)return rc;
    rc=fs->dev.flush(fs->dev.context);if(rc<0){fs->io_error=1;return rc;}
    kfs_zero(fs->pending_blocks,sizeof fs->pending_blocks);
    kfs_zero(fs->pending_inodes,sizeof fs->pending_inodes);
    return 0;
}

/* Count the current allocation maps without flushing or modifying them.
 * Pending frees remain allocated until their references are durable. */
int kfs_space(struct kilofs *fs,struct kilons_statvfs *out) {
    KFS_GUARD(fs);
    if(!fs||!fs->mounted||!out)KFS_RETURN(-K_EINVAL);
    unsigned long blocks=0,free_blocks=0,free_inodes=0;
    for(unsigned g=0;g<fs->groups;g++){
        uint32_t base=kfs_group_base(g),len=fs->dev.total_blocks-base;
        if(len>KFS_GROUP_BLOCKS)len=KFS_GROUP_BLOCKS;
        int rc=kfs_cache_read(fs,kfs_bitmap_block(g,0),fs->scratch);
        if(rc<0)KFS_RETURN(rc);
        blocks+=len-KFS_GROUP_META;
        for(unsigned i=KFS_GROUP_META;i<len;i++)
            if(!kfs_bit(fs->scratch,i))free_blocks++;
        rc=kfs_cache_read(fs,kfs_bitmap_block(g,1),fs->scratch);
        if(rc<0)KFS_RETURN(rc);
        for(unsigned i=g?0:2;i<KFS_GROUP_INODES;i++)
            if(!kfs_bit(fs->scratch,i))free_inodes++;
    }
    *out=(struct kilons_statvfs){
        .bsize=KFS_BLOCK,.frsize=KFS_BLOCK,.blocks=blocks,
        .bfree=free_blocks,.bavail=free_blocks,.files=fs->inode_count-1,
        .ffree=free_inodes,.favail=free_inodes,
        .flag=fs->readonly?KILONS_ST_RDONLY:0,.namemax=KFS_NAME_MAX
    };
    KFS_RETURN(0);

    kfs_guard_leave(&kfs_guard_scope);
}
