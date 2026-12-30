#ifndef KILONS_INSTALL_IMAGE_H
#define KILONS_INSTALL_IMAGE_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "../../include/install_marker.h"
#include "../../include/partition_uuid.h"

/* All offsets and lengths are multiples of the 512-byte logical sector.
 * Callbacks return zero only after the complete operation succeeds. */
struct ki_io {
    void *ctx;
    int (*read)(void *,int,uint64_t,void *,size_t);
    int (*write)(void *,uint64_t,const void *,size_t);
    int (*sync)(void *);
    void (*progress)(void *,unsigned);
};
enum { KI_OK=0, KI_INVALID=-1, KI_SMALL=-2, KI_READ=-3,
       KI_WRITE=-4, KI_SYNC=-5, KI_VERIFY=-6 };
static inline uint32_t ki_u32(const unsigned char *p) {
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static inline uint64_t ki_u64(const unsigned char *p) {
    return ki_u32(p)|((uint64_t)ki_u32(p+4)<<32);
}
static inline void ki_p32(unsigned char *p,uint32_t n) {
    for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(8*i));
}
static inline void ki_p64(unsigned char *p,uint64_t n) {
    ki_p32(p,(uint32_t)n);ki_p32(p+4,(uint32_t)(n>>32));
}
static inline uint32_t ki_crc(const void *data,size_t n) {
    const unsigned char *p=data;uint32_t crc=~0U;
    while(n--) {crc^=*p++;for(unsigned b=0;b<8;b++)crc=(crc>>1)^(0xedb88320U&(0U-(crc&1U)));}
    return ~crc;
}
static inline int ki_header(unsigned char h[512],uint64_t here,uint64_t other,uint64_t table) {
    if(memcmp(h,"EFI PART",8) || ki_u32(h+8)!=0x10000 || ki_u32(h+12)!=92 ||
       ki_u32(h+20) || ki_u64(h+24)!=here || ki_u64(h+32)!=other ||
       ki_u64(h+72)!=table || ki_u32(h+80)!=128 || ki_u32(h+84)!=128)return 0;
    uint32_t saved=ki_u32(h+16);ki_p32(h+16,0);
    uint32_t actual=ki_crc(h,92);ki_p32(h+16,saved);return saved==actual;
}
static inline void ki_recrc(unsigned char h[512]) {
    ki_p32(h+16,0);ki_p32(h+16,ki_crc(h,92));
}
/* Workspace is owned by the caller and must be aligned to 4096 bytes when
 * used with a kernel block device. No disk writes occur during validation. */
struct ki_workspace {
    unsigned char data[4096], check[4096], primary[512], backup[512], mbr[512];
    unsigned char entries[16384], other_entries[16384];
    unsigned char config[512];
    uint64_t config_lba;
    unsigned config_uuid_offset;
    unsigned config_uuid_length;
};
static inline int ki_validate(struct ki_io *io,struct ki_workspace *w,uint64_t src,uint64_t dst) {
    static const unsigned char bios[16]="Hah!IdontNeedEFI";
    static const unsigned char esp[16]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0,0xa0,0xc9,0x3e,0xc9,0x3b};
    static const unsigned char root[16]={0xaf,0x3d,0xc6,0x0f,0x83,0x84,0x72,0x47,0x8e,0x79,0x3d,0x69,0xd8,0x47,0x7d,0xe4};
    if(!io || !io->read || !io->write || !io->sync || src<135220 || src>UINT64_MAX/512 ||
       dst>UINT64_MAX/512 || dst<src)return KI_SMALL;
    if(io->read(io->ctx,0,0,w->mbr,512) ||
       io->read(io->ctx,0,512,w->primary,512) ||
       io->read(io->ctx,0,(src-1)*512,w->backup,512) ||
       io->read(io->ctx,0,1024,w->entries,16384) ||
       io->read(io->ctx,0,(src-33)*512,w->other_entries,16384))return KI_READ;
    if(w->mbr[510]!=0x55 || w->mbr[511]!=0xaa || w->mbr[450]!=0xee ||
       !ki_header(w->primary,1,src-1,2) || !ki_header(w->backup,src-1,1,src-33) ||
       ki_u64(w->primary+40)!=34 || ki_u64(w->primary+48)!=src-34 ||
       ki_u64(w->backup+40)!=34 || ki_u64(w->backup+48)!=src-34 ||
       memcmp(w->primary+56,w->backup+56,16) ||
       memcmp(w->entries,w->other_entries,16384) ||
       ki_crc(w->entries,16384)!=ki_u32(w->primary+88) ||
       ki_u32(w->primary+88)!=ki_u32(w->backup+88))return KI_INVALID;
    if(memcmp(w->entries,bios,16) || memcmp(w->entries+128,esp,16) ||
       memcmp(w->entries+256,root,16) ||
       ki_u64(w->entries+32)!=2048 || ki_u64(w->entries+40)!=4095 ||
       ki_u64(w->entries+160)!=4096 || ki_u64(w->entries+168)!=135167 ||
       ki_u64(w->entries+288)!=135168) return KI_INVALID;
    /* All four GPT identifiers must exist and be distinct. */
    const unsigned char *ids[]={w->primary+56,w->entries+16,
                                w->entries+144,w->entries+272};
    for(unsigned i=0;i<4;i++) {
        if(!ku_nonzero(ids[i]))return KI_INVALID;
        for(unsigned j=0;j<i;j++)if(!memcmp(ids[i],ids[j],16))return KI_INVALID;
    }
    uint64_t last=ki_u64(w->entries+296);
    if(last<135168 || last>src-34 || (last-135168+1)%8) return KI_INVALID;
    for(unsigned i=384;i<16384;i++)if(w->entries[i])return KI_INVALID;
    if(io->read(io->ctx,0,135168ULL*512,w->data,512))return KI_READ;
    if(memcmp(w->data,"KFS1",4) || ki_u32(w->data+8)!=4096 ||
       (uint64_t)ki_u32(w->data+12)*8!=last-135168+1)return KI_INVALID;
    /* The image builder places limine.conf in cluster 8 of the FAT32 ESP.
     * Check its location and the old UUID before replacing it. */
    if(io->read(io->ctx,0,4096ULL*512,w->data,512))return KI_READ;
    unsigned reserved=w->data[14]|(unsigned)w->data[15]<<8;
    uint32_t fat=ki_u32(w->data+36);
    if(w->data[510]!=0x55 || w->data[511]!=0xaa || w->data[13]!=1 ||
       w->data[16]!=2 || reserved!=32 || !fat || fat>1024 ||
       ki_u32(w->data+44)!=2)return KI_INVALID;
    w->config_lba=4096+reserved+2*(uint64_t)fat+6;
    if(io->read(io->ctx,0,w->config_lba*512,w->config,512))return KI_READ;
    static const char prefix[]="rootfs-uuid-";
    unsigned matches=0;
    for(unsigned i=0;i+sizeof(prefix)-1+32+3<=512;i++) {
        if(memcmp(w->config+i,prefix,sizeof(prefix)-1))continue;
        unsigned at=i+sizeof(prefix)-1;
        unsigned length=0;
        if(at+32+3<=512 && !memcmp(w->config+at+32,"-rw",3))length=32;
        else if(at+36+3<=512 && !memcmp(w->config+at+36,"-rw",3))length=36;
        if(!length)return KI_INVALID;
        unsigned end=at+length+3;
        if(end<512 && w->config[end]!='\n' && w->config[end]!='\r' && w->config[end]!=0)
            return KI_INVALID;
        uint8_t parsed[16];
        int valid=length==32?ku_parse_raw((const char *)w->config+at,32,parsed):
                             ku_parse((const char *)w->config+at,36,parsed);
        if(!valid || !ku_nonzero(parsed) || memcmp(parsed,w->entries+272,16))return KI_INVALID;
        w->config_uuid_offset=at;w->config_uuid_length=length;matches++;
    }
    return matches==1?KI_OK:KI_INVALID;
}
static inline int ki_write_verify(struct ki_io *io,struct ki_workspace *w,
                                  uint64_t offset,const void *p,size_t n) {
    if(io->write(io->ctx,offset,p,n))return KI_WRITE;
    if(io->read(io->ctx,1,offset,w->check,n))return KI_READ;
    return memcmp(p,w->check,n)?KI_VERIFY:KI_OK;
}
static inline int ki_start(struct ki_io *io,struct ki_workspace *w,uint64_t dst) {
    memset(w->data,0,512);
    memcpy(w->data,KILONS_INSTALL_MARKER_MAGIC,8);
    ki_p64(w->data+8,dst);ki_p64(w->data+16,~dst);
    int rc=ki_write_verify(io,w,KILONS_INSTALL_MARKER_LBA*512ULL,w->data,512);
    if(rc)return rc;
    return io->sync(io->ctx)?KI_SYNC:KI_OK;
}
/* Clear only the partition metadata written by the installer. Payload data
 * remains on disk. This is not a secure erase. */
static inline int ki_abort(struct ki_io *io,struct ki_workspace *w,uint64_t dst) {
    if(dst<2048 || dst>UINT64_MAX/512)return KI_INVALID;
    memset(w->data,0,sizeof w->data);
    for(unsigned i=0;i<4;i++) {
        int rc=ki_write_verify(io,w,(uint64_t)i*4096,w->data,4096);
        if(rc)return rc;
    }
    int rc=ki_write_verify(io,w,32*512ULL,w->data,1024);
    if(rc)return rc;
    for(unsigned i=0;i<4;i++) {
        size_t n=i==3?512:4096;
        rc=ki_write_verify(io,w,(dst-33)*512+(uint64_t)i*4096,w->data,n);
        if(rc)return rc;
    }
    if(io->sync(io->ctx))return KI_SYNC;
    rc=ki_write_verify(io,w,KILONS_INSTALL_MARKER_LBA*512ULL,w->data,512);
    if(rc)return rc;
    return io->sync(io->ctx)?KI_SYNC:KI_OK;
}
/* Copy data first. Publish the backup GPT, primary GPT and protective MBR
 * in that order. A failed installation remains incomplete and must be
 * discarded or recovered offline. Existing disks must be rejected by caller. */
static inline int ki_install(struct ki_io *io,struct ki_workspace *w,uint64_t src,uint64_t dst,
                             const unsigned char uuid[16]) {
    int rc=ki_validate(io,w,src,dst);
    if(rc)return rc;
    if(!uuid || !ku_nonzero(uuid) || !memcmp(uuid,w->entries+272,16))return KI_INVALID;
    /* Derive all identifiers before writing the installation marker. */
    unsigned char disk_id[16],bios_id[16],esp_id[16];
    memcpy(disk_id,uuid,16);disk_id[15]^=1;
    memcpy(bios_id,uuid,16);bios_id[15]^=2;
    memcpy(esp_id,uuid,16);esp_id[15]^=3;
    if(!ku_nonzero(disk_id) || !ku_nonzero(bios_id) || !ku_nonzero(esp_id))
        return KI_INVALID;
    char uuid_string[37];
    unsigned length=ku_format(uuid,uuid_string,w->config_uuid_length==36);
    if(length!=w->config_uuid_length)return KI_INVALID;
    memcpy(w->config+w->config_uuid_offset,uuid_string,length);
    rc=ki_start(io,w,dst);
    if(rc)return rc;
    /* Give each installed disk and partition a distinct identity. */
    memcpy(w->entries+272,uuid,16);
    memcpy(w->primary+56,disk_id,16);
    memcpy(w->backup+56,w->primary+56,16);
    memcpy(w->entries+16,bios_id,16);
    memcpy(w->entries+144,esp_id,16);
    uint64_t end=(src-33)*512,off=2048ULL*512;
    unsigned percent=0;
    while(off<end) {
        size_t n=end-off>4096?4096:(size_t)(end-off);
        if(io->read(io->ctx,0,off,w->data,n))return KI_READ;
        uint64_t config_off=w->config_lba*512;
        if(config_off>=off && config_off-off<n)
            memcpy(w->data+(size_t)(config_off-off),w->config,512);
        rc=ki_write_verify(io,w,off,w->data,n);if(rc)return rc;
        off+=n;
        unsigned p=(unsigned)((off-2048ULL*512)*100/(end-2048ULL*512));
        if(p!=percent){percent=p;if(io->progress)io->progress(io->ctx,p);}
    }
    if(io->sync(io->ctx))return KI_SYNC;
    ki_p64(w->backup+24,dst-1);ki_p64(w->backup+48,dst-34);
    ki_p64(w->backup+72,dst-33);ki_recrc(w->backup);
    uint32_t entries_crc=ki_crc(w->entries,16384);
    ki_p32(w->primary+88,entries_crc);ki_p32(w->backup+88,entries_crc);
    ki_recrc(w->backup);
    ki_p64(w->primary+32,dst-1);ki_p64(w->primary+48,dst-34);ki_recrc(w->primary);
    ki_p32(w->mbr+458,dst-1>0xffffffffULL?0xffffffffU:(uint32_t)(dst-1));
    /* Use at most one page per callback, including for the GPT entries. */
    for(unsigned i=0;i<4;i++) {
        rc=ki_write_verify(io,w,(dst-33)*512+(uint64_t)i*4096,w->entries+i*4096,4096);
        if(rc)return rc;
    }
    rc=ki_write_verify(io,w,(dst-1)*512,w->backup,512);if(rc)return rc;
    if(io->sync(io->ctx))return KI_SYNC;
    for(unsigned i=0;i<4;i++) {
        rc=ki_write_verify(io,w,1024+(uint64_t)i*4096,w->entries+i*4096,4096);
        if(rc)return rc;
    }
    rc=ki_write_verify(io,w,512,w->primary,512);if(rc)return rc;
    rc=ki_write_verify(io,w,0,w->mbr,512);if(rc)return rc;
    if(io->sync(io->ctx))return KI_SYNC;
    memset(w->data,0,512);
    rc=ki_write_verify(io,w,KILONS_INSTALL_MARKER_LBA*512ULL,w->data,512);
    if(rc)return rc;
    return io->sync(io->ctx)?KI_SYNC:KI_OK;
}
#endif
