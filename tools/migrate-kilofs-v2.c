#define _POSIX_C_SOURCE 200809L
/* Offline, read-only KILOFS v2 -> v3 migration. This tool never replays a
 * journal and never modifies the source. Use only with an unmounted image. */
#include "kilofs_image.h"
#include "../kernel/filesystem/kilofs/internal.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>

#define OLD_INODES 128U
#define OLD_DATA 39U
#define OLD_JOURNAL 7U
/* v2 stores its allocation bitmap in a single 4096-byte block. */
#define OLD_MAX_BLOCKS (KFS_BLOCK * 8U)
static struct kilofs dst;
static const uint8_t *image;
static uint32_t total;
static uint8_t claimed[OLD_MAX_BLOCKS/8];
static struct kfs_node nodes[OLD_INODES];
static unsigned allocated[OLD_INODES],refs[OLD_INODES],seen[OLD_INODES];
static char *paths[OLD_INODES];

static const uint8_t *block(uint32_t n) {return image+(size_t)n*KFS_BLOCK;}
static int claim(uint32_t n) {
    if(n<OLD_DATA||n>=total||kfs_bit(claimed,n))return -1;
    kfs_setbit(claimed,n);return 0;
}
static uint32_t pointer(uint32_t table,unsigned i) {
    return kfs_u32(block(table)+4U*i);
}
static int claim_node(const struct kfs_node *n) {
    uint64_t limit=(uint64_t)(total-OLD_DATA)*KFS_BLOCK;
    if(n->size>limit || n->parent<1 || n->parent>=OLD_INODES ||
       n->kind<KFS_KIND_FILE || n->kind>KFS_KIND_SOCKET ||
       (n->kind==KFS_KIND_DIR && n->size%128) ||
       (n->kind==KFS_KIND_SYMLINK && (!n->size || n->size>=256 || !n->direct[0])) ||
       ((n->kind==KFS_KIND_FIFO || n->kind==KFS_KIND_SOCKET) && n->size))return -1;
    uint32_t used=(uint32_t)((n->size+KFS_BLOCK-1)/KFS_BLOCK);
    for(unsigned i=0;i<KFS_DIRECT_BLOCKS;i++)
        if(n->direct[i] && (i>=used || claim(n->direct[i])))return -1;
    if(n->indirect){
        if(used<=KFS_DIRECT_BLOCKS || claim(n->indirect))return -1;
        for(unsigned i=0;i<KFS_POINTERS_PER_BLOCK;i++){
            uint32_t b=pointer(n->indirect,i);
            if(b && (KFS_DIRECT_BLOCKS+i>=used || claim(b)))return -1;
        }
    }
    if(n->double_indirect){
        if(used<=KFS_DIRECT_BLOCKS+KFS_POINTERS_PER_BLOCK || claim(n->double_indirect))return -1;
        for(unsigned i=0;i<KFS_POINTERS_PER_BLOCK;i++){
            uint32_t level=pointer(n->double_indirect,i);if(!level)continue;
            uint32_t first=KFS_DIRECT_BLOCKS+KFS_POINTERS_PER_BLOCK+i*KFS_POINTERS_PER_BLOCK;
            if(first>=used || claim(level))return -1;
            for(unsigned j=0;j<KFS_POINTERS_PER_BLOCK;j++){
                uint32_t b=pointer(level,j);
                if(b && (first+j>=used || claim(b)))return -1;
            }
        }
    }
    return 0;
}
static uint32_t data_block(const struct kfs_node *n,uint32_t i) {
    if(i<KFS_DIRECT_BLOCKS)return n->direct[i];
    i-=KFS_DIRECT_BLOCKS;
    if(i<KFS_POINTERS_PER_BLOCK)return n->indirect?pointer(n->indirect,i):0;
    i-=KFS_POINTERS_PER_BLOCK;
    if(!n->double_indirect || i/KFS_POINTERS_PER_BLOCK>=KFS_POINTERS_PER_BLOCK)return 0;
    uint32_t level=pointer(n->double_indirect,i/KFS_POINTERS_PER_BLOCK);
    return level?pointer(level,i%KFS_POINTERS_PER_BLOCK):0;
}
struct entry {uint32_t ino;char name[KFS_NAME_MAX+1];};
static int cmp_entry(const void *a,const void *b) {
    return strcmp(((const struct entry *)a)->name,((const struct entry *)b)->name);
}
/* Read all directory entries, checking names and duplicates. */
static int entries(unsigned ino,struct entry **out,size_t *count) {
    const struct kfs_node *n=&nodes[ino];
    size_t slots=(size_t)(n->size/128),num=0;
    if(slots>SIZE_MAX/sizeof(struct entry))return -1;
    struct entry *list=slots?malloc(slots*sizeof *list):NULL;
    if(slots&&!list)return -1;
    for(size_t i=0;i<slots;i++){
        uint32_t b=data_block(n,(uint32_t)(i/32));
        if(!b){free(list);return -1;}
        const uint8_t *p=block(b)+(i%32)*128;
        uint32_t target=kfs_u32(p);unsigned kind=p[4],len=p[5];
        if(!target){if(kind||len){free(list);return -1;}continue;}
        if(target>=OLD_INODES || !allocated[target] || target==1 ||
           kind!=nodes[target].kind || !kfs_name_bytes_valid(p+6,len)){
            free(list);return -1;
        }
        list[num].ino=target;memcpy(list[num].name,p+6,len);list[num].name[len]=0;num++;
    }
    if(num>1)qsort(list,num,sizeof *list,cmp_entry);
    for(size_t i=1;i<num;i++)if(!strcmp(list[i-1].name,list[i].name)){free(list);return -1;}
    *out=list;*count=num;return 0;
}
static int validate(void) {
    const uint8_t *s=block(0);
    if(kfs_u32(s)!=KFS_MAGIC || kfs_u32(s+4)!=2 || kfs_u32(s+8)!=KFS_BLOCK ||
       kfs_u32(s+12)!=total || kfs_u32(s+16)!=OLD_INODES ||
       kfs_u32(s+20)!=OLD_DATA || kfs_u32(s+24)!=1 ||
       kfs_u32(s+28)!=OLD_JOURNAL || kfs_u32(s+32)!=32)return -1;
    /* A nonempty header may contain a committed transaction. Do not guess
     * whether the home blocks are current. */
    for(unsigned i=0;i<KFS_BLOCK;i++)if(block(OLD_JOURNAL)[i])return -1;
    const uint8_t *ib=block(2),*bb=block(1);
    if(!kfs_bit(ib,0)||!kfs_bit(ib,1))return -1;
    for(unsigned i=OLD_INODES;i<KFS_BLOCK*8U;i++)if(kfs_bit(ib,i))return -1;
    for(unsigned i=0;i<OLD_DATA;i++)kfs_setbit(claimed,i);
    for(unsigned i=1;i<OLD_INODES;i++)if(kfs_bit(ib,i)){
        allocated[i]=1;
        const uint8_t *p=block(3+i/32)+(i%32)*128;
        struct kfs_node *n=&nodes[i];
        n->kind=kfs_u16(p);n->mode=kfs_u16(p+2);
        n->uid=kfs_u32(p+4);n->gid=kfs_u32(p+8);
        n->links=kfs_u32(p+12);n->parent=kfs_u32(p+16);n->size=kfs_u64(p+24);
        n->times=(struct file_times){(int64_t)kfs_u64(p+96),(int64_t)kfs_u64(p+104),(int64_t)kfs_u64(p+112)};
        for(unsigned j=0;j<KFS_DIRECT_BLOCKS;j++)n->direct[j]=kfs_u32(p+32+4*j);
        n->indirect=kfs_u32(p+120);n->double_indirect=kfs_u32(p+124);
        if(claim_node(n))return -1;
    }
    if(nodes[1].kind!=KFS_KIND_DIR || nodes[1].parent!=1 || nodes[1].links!=1)return -1;
    for(unsigned i=0;i<OLD_MAX_BLOCKS;i++)
        if(kfs_bit(bb,i)!=(i<total && kfs_bit(claimed,i)))return -1;
    unsigned queue[OLD_INODES],head=0,tail=0;
    seen[1]=1;queue[tail++]=1;
    while(head<tail){
        unsigned dir=queue[head++];struct entry *list=NULL;size_t count=0;
        if(entries(dir,&list,&count))return -1;
        for(size_t j=0;j<count;j++){
            unsigned t=list[j].ino;refs[t]++;
            if(nodes[t].kind==KFS_KIND_DIR){
                if(seen[t] || nodes[t].parent!=dir || tail==OLD_INODES){free(list);return -1;}
                seen[t]=1;queue[tail++]=t;
            }else seen[t]=1;
        }
        free(list);
    }
    for(unsigned i=2;i<OLD_INODES;i++)if(allocated[i] &&
        (!seen[i] || refs[i]!=nodes[i].links || !refs[i]))return -1;
    return 0;
}
static char *child_path(const char *parent,const char *name) {
    size_t a=strlen(parent),b=strlen(name),slash=a>1;
    if(a>SIZE_MAX-b-2)return NULL;
    char *p=malloc(a+slash+b+1);if(!p)return NULL;
    memcpy(p,parent,a);if(slash)p[a++]='/';memcpy(p+a,name,b+1);return p;
}
static int copy_file(const struct kfs_node *n,const char *path) {
    int fd=kfs_open(&dst,path,KFS_WRITE,1,n->mode);if(fd<0)return -1;
    int rc=0;
    for(uint32_t i=0;(uint64_t)i*KFS_BLOCK<n->size;i++){
        uint32_t b=data_block(n,i);if(!b)continue;
        uint64_t offset=(uint64_t)i*KFS_BLOCK;
        size_t amount=n->size-offset>KFS_BLOCK?KFS_BLOCK:(size_t)(n->size-offset);
        if(kfs_seek(&dst,fd,offset)<0 || kfs_write(&dst,fd,block(b),amount)!=(int)amount){rc=-1;break;}
    }
    if(!rc && kfs_ftruncate(&dst,fd,n->size)<0)rc=-1;
    if(kfs_close(&dst,fd)<0)rc=-1;
    return rc;
}
static int import_tree(void) {
    unsigned queue[OLD_INODES],head=0,tail=0;
    paths[1]=strdup("/");if(!paths[1])return -1;
    queue[tail++]=1;
    while(head<tail){
        unsigned dir=queue[head++];struct entry *list=NULL;size_t count=0;
        if(entries(dir,&list,&count))return -1;
        for(size_t j=0;j<count;j++){
            unsigned t=list[j].ino;struct kfs_node *n=&nodes[t];
            char *path=child_path(paths[dir],list[j].name);
            if(!path){free(list);return -1;}
            int rc=0;
            if(paths[t])rc=kfs_link(&dst,paths[t],path);
            else if(n->kind==KFS_KIND_DIR)rc=kfs_mkdir(&dst,path,n->mode);
            else if(n->kind==KFS_KIND_FILE)rc=copy_file(n,path);
            else if(n->kind==KFS_KIND_SYMLINK){
                char target[256];uint32_t b=data_block(n,0);
                if(!b || memchr(block(b),0,(size_t)n->size))rc=-1;
                else {memcpy(target,block(b),(size_t)n->size);target[n->size]=0;rc=kfs_symlink(&dst,target,path);}
            }else rc=kfs_mknod(&dst,path,n->mode,n->kind);
            if(rc<0){free(path);free(list);return -1;}
            if(paths[t])free(path);
            else {paths[t]=path;if(n->kind==KFS_KIND_DIR)queue[tail++]=t;}
        }
        free(list);
    }
    /* Restore metadata last, after child creation and writes have touched it. */
    for(unsigned i=1;i<OLD_INODES;i++)if(paths[i]){
        uint32_t ino;struct kfs_node n;
        if(kfs_path(&dst,paths[i],&ino)<0 || kfs_inode_load(&dst,ino,&n)<0)return -1;
        n.uid=nodes[i].uid;n.gid=nodes[i].gid;n.mode=nodes[i].mode;n.times=nodes[i].times;
        if(kfs_inode_save(&dst,ino,&n)<0)return -1;
    }
    return 0;
}
int main(int argc,char **argv) {
    if(argc<3 || argc>4){fprintf(stderr,"usage: %s OLD_V2_IMAGE NEW_V3_IMAGE [BLOCKS]\n",argv[0]);return 2;}
    int in=open(argv[1],O_RDONLY|O_NOFOLLOW);struct stat st;
    if(in<0){perror("open source");return 2;}
    if(fstat(in,&st)<0 || !S_ISREG(st.st_mode) || st.st_size<(off_t)(OLD_DATA+1)*KFS_BLOCK ||
       st.st_size%(off_t)KFS_BLOCK || st.st_size/(off_t)KFS_BLOCK>OLD_MAX_BLOCKS){
        fprintf(stderr,"source must be a regular KILOFS image of valid size\n");close(in);return 2;
    }
    total=(uint32_t)(st.st_size/KFS_BLOCK);
    void *map=mmap(NULL,(size_t)st.st_size,PROT_READ,MAP_PRIVATE,in,0);
    if(map==MAP_FAILED){perror("mmap");close(in);return 2;}
    image=map;
    if(validate()){
        fprintf(stderr,"invalid, inconsistent or pending-journal v2 image; source unchanged\n");
        munmap(map,(size_t)st.st_size);close(in);return 1;
    }
    unsigned long blocks=((total+KFS_GROUP_BLOCKS-1)/KFS_GROUP_BLOCKS)*KFS_GROUP_BLOCKS;
    if(argc==4){
        char *end=NULL;blocks=strtoul(argv[3],&end,10);
        if(!*argv[3] || *end || blocks<KFS_GROUP_META+1 || blocks>KFS_MAX_BLOCKS){
            fprintf(stderr,"invalid destination block count\n");munmap(map,(size_t)st.st_size);close(in);return 2;
        }
    }
    int out=open(argv[2],O_CREAT|O_EXCL|O_RDWR|O_NOFOLLOW,0600);
    if(out<0){perror("create destination");munmap(map,(size_t)st.st_size);close(in);return 2;}
    struct kfs_host_image host={out};
    struct kfs_device dev={&host,(uint32_t)blocks,kfs_host_read,kfs_host_write,kfs_host_flush};
    unsigned errors=0;
    int ok=ftruncate(out,(off_t)blocks*KFS_BLOCK)==0 &&
           kfs_format(&dst,dev)==0 && import_tree()==0 &&
           kfs_sync(&dst)==0 && kfs_fsck(&dst,&errors)==0 && !errors &&
           kfs_unmount(&dst)==0 && fsync(out)==0;
    close(out);munmap(map,(size_t)st.st_size);close(in);
    for(unsigned i=0;i<OLD_INODES;i++)free(paths[i]);
    if(!ok){unlink(argv[2]);fprintf(stderr,"migration failed; new image removed, source unchanged\n");return 1;}
    printf("migrated clean v2 image to v3: %s (%lu blocks)\n",argv[2],blocks);
    return 0;
}
