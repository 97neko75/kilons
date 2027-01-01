#include <kilons/block.h>
#include <kilons/exfat_vfs.h>
#include <kilons/fat32_vfs.h>
#include <kilons/iso9660_vfs.h>
#include <kilons/vfs.h>
#include <kilons/ramfs.h>
#include <kilons/kerrno.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct media {uint8_t *data;size_t sectors;};
static bool rd(void *arg,uint64_t lba,uint8_t out[512]) {
    struct media *m=arg;if(lba>=m->sectors)return false;
    memcpy(out,m->data+lba*512,512);return true;
}
static int register_media(struct media *m) {
    block_init();int id=block_register(&(struct block_device){m->sectors,rd,0,m});assert(id==0);return id;
}
/* Exercise the actual mount routing and descriptor lifetime, not just the
 * individual filesystem readers. */
static void check_mount(int id,int (*mount_fn)(const char *,int),
                        const char *path,const char *expected,size_t size,size_t file_size) {
    ramfs_init();vfs_init();
    assert(!vfs_mkdir("/mnt/media"));
    assert(!mount_fn("/mnt/media",id));
    struct vfs_info info;
    assert(!vfs_stat(path,&info) && !info.is_dir && info.size==file_size);
    assert(vfs_open(path,VFS_WRITE,0)<0);
    assert(vfs_unlink(path)<0);
    int fd=vfs_open(path,VFS_READ,0);assert(fd>=3);
    assert(vfs_umount("/mnt/media")<0 && vfs_errno()==K_EBUSY);
    char data[16]={0};
    assert(vfs_read(fd,data,size)==(int)size && !memcmp(data,expected,size));
    assert(!vfs_close(fd) && !vfs_umount("/mnt/media"));
    assert(vfs_stat(path,&info)<0);
    assert(!mount_fn("/mnt/media",id) && !vfs_umount("/mnt/media"));
}
static void p16(uint8_t *p,unsigned v){p[0]=v;p[1]=v>>8;}
static void p32(uint8_t *p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=v>>(8*i);}
static void p64(uint8_t *p,uint64_t v){p32(p,v);p32(p+4,v>>32);}
static void dual16(uint8_t *p,unsigned v){p16(p,v);p[2]=v>>8;p[3]=v;}
static void dual32(uint8_t *p,uint32_t v){p32(p,v);for(unsigned i=0;i<4;i++)p[4+i]=v>>(8*(3-i));}
static uint16_t r16(uint16_t a,uint8_t b){return (uint16_t)(((a>>1)|(a<<15))+b);}
static uint32_t r32(uint32_t a,uint8_t b){return ((a>>1)|(a<<31))+b;}
static uint8_t *at(struct media *m,unsigned sector){assert(sector<m->sectors);return m->data+sector*512;}
static void ex_boot_checksum(uint8_t *p) {
    uint32_t sum=0;
    for(unsigned i=0;i<11*512;i++)if(i!=106 && i!=107 && i!=112)sum=r32(sum,p[i]);
    for(unsigned i=11*512;i<12*512;i+=4)p32(p+i,sum);
}
static void ex_file_set(uint8_t *p) {
    const char *name="Report.txt";p[0]=0x85;p[1]=2;p16(p+4,0x20);
    p[32]=0xc0;p[33]=3;p[35]=(uint8_t)strlen(name);
    uint16_t hash=0;
    for(unsigned i=0;i<strlen(name);i++) {
        unsigned c=(unsigned char)name[i];if(c>='a' && c<='z')c-=32;
        hash=r16(r16(hash,c),0);
    }
    p16(p+36,hash);p64(p+40,520);p32(p+52,5);p64(p+56,700);
    p[64]=0xc1;
    for(unsigned i=0;i<strlen(name);i++)p16(p+66+2*i,(unsigned char)name[i]);
    uint16_t sum=0;for(unsigned i=0;i<96;i++)if(i!=2 && i!=3)sum=r16(sum,p[i]);
    p16(p+2,sum);
}
static void make_exfat(struct media *m) {
    memset(m->data,0,m->sectors*512);
    uint8_t *b=at(m,0);b[0]=0xeb;b[1]=0x76;b[2]=0x90;memcpy(b+3,"EXFAT   ",8);
    p64(b+72,128);p32(b+80,24);p32(b+84,1);p32(b+88,25);p32(b+92,100);
    p32(b+96,2);p16(b+104,0x100);b[108]=9;b[110]=1;b[510]=0x55;b[511]=0xaa;
    ex_boot_checksum(b);memcpy(at(m,12),b,12*512);
    uint8_t *fat=at(m,24);for(unsigned i=0;i<=4;i++)p32(fat+4*i,0xffffffff);
    uint8_t *root=at(m,25),*bitmap=at(m,26),*up=at(m,27);
    bitmap[0]=0x1f; /* clusters 2 through 6 */
    root[0]=0x81;p32(root+20,3);p64(root+24,13);
    root[32]=0x82;p32(root+52,4);p64(root+56,260);
    for(unsigned i=0;i<128;i++)p16(up+2*i,(i>='a' && i<='z')?i-32:i);
    p16(up+256,0xffff);p16(up+258,65536-128);
    uint32_t sum=0;for(unsigned i=0;i<260;i++)sum=r32(sum,up[i]);p32(root+36,sum);
    ex_file_set(root+64);
    for(unsigned i=0;i<700;i++)at(m,28)[i]=(uint8_t)(i*7+3);
}
static void test_exfat(void) {
    struct media m={calloc(128,512),128};assert(m.data);make_exfat(&m);
    int id=register_media(&m);assert(exfat_vfs_attach(id)==0);
    struct ramfs_dirent d;struct ramfs_info info;
    assert(exfat_vfs_readdir("",0,&d)==1 && !strcmp(d.name,"Report.txt"));
    assert(exfat_vfs_readdir("",1,&d)==0);
    assert(exfat_vfs_stat("report.TXT",&info)==0 && info.size==700);
    assert(exfat_vfs_open("Report.txt",2,0)<0);
    int fd=exfat_vfs_open("report.txt",1,0);assert(fd>=0);
    uint8_t buf[700];assert(exfat_vfs_read(fd,buf,sizeof buf)==700);
    for(unsigned i=0;i<700;i++)assert(buf[i]==(i<520?(uint8_t)(i*7+3):0));
    assert(!exfat_vfs_seek(fd,510) && exfat_vfs_read(fd,buf,20)==20 && buf[0]==(uint8_t)(510*7+3));
    assert(!exfat_vfs_close(fd));exfat_vfs_detach();
    const char first[]={3,10,17};
    check_mount(id,vfs_mount_exfat,"/mnt/media/Report.txt",first,sizeof first,700);
    at(&m,0)[100]^=1;assert(!exfat_vfs_attach(id));exfat_vfs_detach();
    at(&m,12)[100]^=1;assert(exfat_vfs_attach(id)<0);
    make_exfat(&m);at(&m,25)[64+2]^=1;assert(!exfat_vfs_attach(id));
    assert(exfat_vfs_stat("Report.txt",&info)<0);exfat_vfs_detach();
    make_exfat(&m);at(&m,26)[0]&=~1u;assert(exfat_vfs_attach(id)<0);
    free(m.data);
}
#define ISO_N 32
static unsigned iso_record(uint8_t *p,unsigned block,unsigned size,unsigned flags,const uint8_t *name,unsigned n) {
    unsigned len=(33+n+1)&~1u;memset(p,0,len);p[0]=len;
    dual32(p+2,block);dual32(p+10,size);p[25]=flags;dual16(p+28,1);p[32]=n;memcpy(p+33,name,n);return len;
}
static uint8_t *iso_at(struct media *m,unsigned block){return at(m,block*4);}
static void iso_descriptor(uint8_t *p,unsigned type,unsigned root) {
    p[0]=type;memcpy(p+1,"CD001",5);p[6]=1;
    if(type==255)return;
    dual32(p+80,ISO_N);dual16(p+120,1);dual16(p+124,1);dual16(p+128,2048);
    if(type==2)memcpy(p+88,"%/E",3);
    uint8_t dot=0;iso_record(p+156,root,2048,2,&dot,1);
}
static void iso_root(uint8_t *p,unsigned block,int joliet) {
    uint8_t dot=0,up=1;unsigned off=iso_record(p,block,2048,2,&dot,1);
    off+=iso_record(p+off,block,2048,2,&up,1);
    const char *name="HELLO.TXT;1";uint8_t encoded[64];unsigned n=0;
    for(unsigned i=0;name[i];i++){if(joliet)encoded[n++]=0;encoded[n++]=(uint8_t)name[i];}
    iso_record(p+off,23,5,0,encoded,n);
}
static void test_iso(void) {
    struct media m={calloc(ISO_N*4,512),ISO_N*4};assert(m.data);
    iso_descriptor(iso_at(&m,16),1,20);iso_descriptor(iso_at(&m,17),2,21);
    iso_descriptor(iso_at(&m,18),255,0);
    iso_root(iso_at(&m,20),20,0);iso_root(iso_at(&m,21),21,1);
    memcpy(iso_at(&m,23),"hello",5);
    int id=register_media(&m);assert(!iso9660_vfs_attach(id));
    struct ramfs_dirent d;assert(iso9660_vfs_readdir("",0,&d)==1 && !strcmp(d.name,"HELLO.TXT"));
    int fd=iso9660_vfs_open("HELLO.TXT",1,0);assert(fd>=0);
    char buf[8]={0};assert(iso9660_vfs_read(fd,buf,8)==5 && !strcmp(buf,"hello"));
    assert(!iso9660_vfs_close(fd) && iso9660_vfs_open("HELLO.TXT",2,0)<0);
    iso9660_vfs_detach();
    check_mount(id,vfs_mount_iso9660,"/mnt/media/HELLO.TXT","hello",5,5);
    iso_at(&m,16)[84]^=1;assert(iso9660_vfs_attach(id)<0);
    free(m.data);
}
static uint8_t alias_sum(const uint8_t *p) {
    uint8_t sum=0;for(unsigned i=0;i<11;i++)sum=(uint8_t)(((sum>>1)|(sum<<7))+p[i]);return sum;
}
static void lfn(uint8_t *p,unsigned seq,const char *name,uint8_t sum) {
    static const unsigned off[]={1,3,5,7,9,14,16,18,20,22,24,28,30};
    memset(p,0,32);p[0]=seq;p[11]=15;p[13]=sum;
    unsigned base=((seq&31)-1)*13,len=(unsigned)strlen(name);
    for(unsigned i=0;i<13;i++) {
        unsigned pos=base+i;p16(p+off[i],pos<len?(uint8_t)name[pos]:pos==len?0:0xffff);
    }
}
static void test_fat(void) {
    enum { FAT_SECTORS=32+512+65525 };
    struct media m={calloc(FAT_SECTORS,512),FAT_SECTORS};assert(m.data);
    uint8_t *b=at(&m,0);p16(b+11,512);b[13]=1;p16(b+14,32);b[16]=1;
    p32(b+32,FAT_SECTORS);p32(b+36,512);p32(b+44,2);b[510]=0x55;b[511]=0xaa;
    uint8_t *fat=at(&m,32);for(unsigned i=0;i<4;i++)p32(fat+i*4,0x0fffffff);
    uint8_t *root=at(&m,544),*alias=root+64;
    memcpy(alias,"LONGRE~1TXT",11);alias[11]=0x20;p16(alias+26,3);p32(alias+28,4);
    uint8_t sum=alias_sum(alias);lfn(root,0x42,"Long report.txt",sum);lfn(root+32,1,"Long report.txt",sum);
    memcpy(at(&m,545),"data",4);
    int id=register_media(&m);assert(!fat32_vfs_attach(id));
    struct ramfs_dirent d;assert(fat32_vfs_readdir("",0,&d)==1 && !strcmp(d.name,"Long report.txt"));
    int fd=fat32_vfs_open("long REPORT.txt",1,0);assert(fd>=0);char buf[5]={0};
    assert(fat32_vfs_read(fd,buf,4)==4 && !strcmp(buf,"data") && !fat32_vfs_close(fd));
    fd=fat32_vfs_open("LONGRE~1.TXT",1,0);assert(fd>=0 && !fat32_vfs_close(fd));
    check_mount(id,vfs_mount_fat32,"/mnt/media/Long report.txt","data",4,4);
    assert(!fat32_vfs_attach(id));
    root[13]^=1;assert(fat32_vfs_readdir("",0,&d)==1 && !strcmp(d.name,"LONGRE~1.TXT"));
    free(m.data);
}
static unsigned writes,flushes;static int fail_write=-1,fail_flush=-1;
static bool wr(void *arg,uint64_t lba,const uint8_t in[512]) {
    struct media *m=arg;if(lba>=m->sectors || (fail_write>=0 && writes==(unsigned)fail_write))return false;
    memcpy(m->data+lba*512,in,512);writes++;return true;
}
static bool sync_media(void *arg){(void)arg;if(fail_flush>=0 && flushes==(unsigned)fail_flush)return false;flushes++;return true;}
static int register_rw(struct media *m) {
    block_init();int id=block_register(&(struct block_device){m->sectors,rd,wr,m});
    assert(id==0 && block_set_flush(id,sync_media,m));writes=flushes=0;fail_write=fail_flush=-1;return id;
}
static void rw_cycle(int (*mount_fn)(const char *,int),int id,const char *original) {
    ramfs_init();vfs_init();assert(!vfs_mkdir("/mnt/media") && !mount_fn("/mnt/media",id));
    const char *path="/mnt/media/New long file.txt",*renamed="/mnt/media/Other name.txt";
    int fd=vfs_open(path,VFS_READ|VFS_WRITE,1);assert(fd>=3);
    unsigned char input[1400],out[2000];for(unsigned i=0;i<sizeof input;i++)input[i]=(unsigned char)(i*13+7);
    assert(vfs_write(fd,input,sizeof input)==sizeof input);
    assert(!vfs_seek(fd,1800));assert(vfs_write(fd,"end",3)==3);
    assert(!vfs_seek(fd,0));memset(out,0xff,sizeof out);
    assert(vfs_read(fd,out,1803)==1803 && !memcmp(out,input,sizeof input));
    for(unsigned i=1400;i<1800;i++)assert(!out[i]);
    assert(!memcmp(out+1800,"end",3));
    assert(!vfs_ftruncate(fd,31) && !vfs_ftruncate(fd,1000));
    assert(!vfs_seek(fd,0));memset(out,0xff,sizeof out);
    assert(vfs_read(fd,out,1000)==1000 && !memcmp(out,input,31));
    for(unsigned i=31;i<1000;i++)assert(!out[i]);
    assert(!vfs_fsync(fd) && !vfs_close(fd));
    assert(!vfs_rename(path,renamed));
    assert(vfs_stat(path,&(struct vfs_info){0})<0);
    assert(!vfs_mkdir("/mnt/media/dir"));
    fd=vfs_open("/mnt/media/dir/item",VFS_WRITE,1);assert(fd>=3 && !vfs_close(fd));
    assert(vfs_rmdir("/mnt/media/dir")<0);
    assert(!vfs_unlink("/mnt/media/dir/item") && !vfs_rmdir("/mnt/media/dir"));
    assert(!vfs_umount("/mnt/media") && !mount_fn("/mnt/media",id));
    fd=vfs_open(renamed,VFS_READ,0);assert(fd>=3 && vfs_read(fd,out,31)==31 && !memcmp(out,input,31));
    assert(!vfs_close(fd) && !vfs_unlink(renamed));
    fd=vfs_open(original,VFS_READ,0);assert(fd>=3 && !vfs_close(fd));
    assert(!vfs_umount("/mnt/media") && writes && flushes);
}
static void test_writable(void) {
    struct media ex={calloc(128,512),128};assert(ex.data);make_exfat(&ex);
    int id=register_rw(&ex);rw_cycle(vfs_mount_exfat,id,"/mnt/media/Report.txt");
    /* Failed writes must prevent a later writable mount from reporting clean. */
    assert(!exfat_vfs_attach(id));int fd=exfat_vfs_open("Report.txt",3,0);assert(fd>=0);
    fail_write=(int)writes;assert(exfat_vfs_write(fd,"X",1)<0);
    assert(exfat_vfs_sync()<0 && exfat_vfs_detach()<0);free(ex.data);
    enum { N=32+1024+65525 };
    struct media fat={calloc(N,512),N};assert(fat.data);
    uint8_t *b=at(&fat,0);p16(b+11,512);b[13]=1;p16(b+14,32);b[16]=2;
    p32(b+32,N);p32(b+36,512);p32(b+44,2);b[510]=0x55;b[511]=0xaa;
    p16(b+48,1);p16(b+50,6);
    for(unsigned i=0;i<2;i++) {
        uint8_t *info=at(&fat,i?7:1);
        p32(info,0x41615252);p32(info+484,0x61417272);
        p32(info+488,65523);p32(info+492,4);p32(info+508,0xaa550000);
    }
    uint8_t *f=at(&fat,32);for(unsigned i=0;i<4;i++)p32(f+i*4,0x0fffffff);
    memcpy(at(&fat,544),f,512*512);
    uint8_t *root=at(&fat,1056);memcpy(root,"REPORT  TXT",11);root[11]=0x20;p16(root+26,3);p32(root+28,4);
    memcpy(at(&fat,1057),"data",4);
    id=register_rw(&fat);rw_cycle(vfs_mount_fat32,id,"/mnt/media/REPORT.TXT");
    assert(!memcmp(f,at(&fat,544),512*512));
    assert(!memcmp(at(&fat,1)+488,"\xff\xff\xff\xff\xff\xff\xff\xff",8));
    assert(!memcmp(at(&fat,7)+488,at(&fat,1)+488,8));
    /* A failed flush must not produce a clean volume or a successful unmount. */
    assert(!fat32_vfs_attach(id));fd=fat32_vfs_open("REPORT.TXT",3,0);assert(fd>=0);
    assert(fat32_vfs_write(fd,"X",1)==1 && !fat32_vfs_close(fd));
    fail_flush=(int)flushes;assert(fat32_vfs_detach()<0);
    fail_flush=-1;assert(!fat32_vfs_attach(id) && !fat32_vfs_writable());
    assert(!fat32_vfs_detach());free(fat.data);
}
int main(void) {
    test_exfat();test_iso();test_fat();test_writable();
    puts("exFAT boot/bitmap/upcase/VDL / ISO9660 Joliet / FAT32 VFAT names PASS");
}
