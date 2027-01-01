#ifndef KILONS_INSTALL_SPARSE_H
#define KILONS_INSTALL_SPARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* KILSPRS1: one 512-byte header, a sector-padded array of 12-byte
 * (image LBA, length in sectors, packed-data LBA) entries, then packed data.
 * All integers are little-endian. The virtual device exposes the KILINST1
 * header at LBA 0 followed by the original disk. No allocation is needed.
 */
#define KI_SPARSE_SECTOR 512U
#define KI_SPARSE_LIMIT (128ULL * 1024 * 1024)
/* The expanded disk includes the ESP, root and GPT. Its size may exceed
 * the in-memory module limit even when its packed representation fits. */
#define KI_SPARSE_IMAGE_LIMIT (1024ULL * 1024 * 1024)
#define KI_SPARSE_ENTRY 12U
struct ki_sparse {
    const uint8_t *module, *table, *data;
    uint64_t image_bytes, data_sectors;
    uint32_t image_crc, entries;
};
static inline uint32_t ki_sparse_u32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static inline uint64_t ki_sparse_u64(const uint8_t *p) {
    return ki_sparse_u32(p) | (uint64_t)ki_sparse_u32(p+4)<<32;
}
static inline void ki_sparse_p32(uint8_t *p,uint32_t v) {
    for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));
}
static inline uint32_t ki_sparse_crc(const uint8_t *p,size_t n) {
    uint32_t crc=~0U;
    while(n--) {
        crc^=*p++;
        for(unsigned i=0;i<8;i++)crc=(crc>>1)^(0xedb88320U&(0U-(crc&1U)));
    }
    return ~crc;
}
static inline bool ki_sparse_open(struct ki_sparse *out,const void *address,uint64_t size) {
    const uint8_t *p=address;
    static const uint8_t magic[8]={'K','I','L','S','P','R','S','1'};
    if(!out || !p || size<512 || size>KI_SPARSE_LIMIT || size%512)return false;
    for(unsigned i=0;i<8;i++)if(p[i]!=magic[i])return false;
    uint64_t bytes=ki_sparse_u64(p+8);
    uint32_t count=ki_sparse_u32(p+20);
    if(!bytes || bytes%512 || bytes>KI_SPARSE_IMAGE_LIMIT ||
       count>bytes/512 || (uint64_t)count*KI_SPARSE_ENTRY>size-512)return false;
    uint64_t table_size=((uint64_t)count*KI_SPARSE_ENTRY+511)/512*512;
    if(table_size>size-512 || ki_sparse_crc(p+512,(size_t)count*KI_SPARSE_ENTRY)!=ki_sparse_u32(p+24))
        return false;
    uint64_t data_sectors=(size-512-table_size)/512, end=0, packed=0;
    for(uint32_t i=0;i<count;i++) {
        const uint8_t *e=p+512+(size_t)i*KI_SPARSE_ENTRY;
        uint64_t first=ki_sparse_u32(e), length=ki_sparse_u32(e+4), offset=ki_sparse_u32(e+8);
        if(!length || first<end || first>=bytes/512 || length>bytes/512-first ||
           offset!=packed || length>data_sectors-packed)return false;
        end=first+length;packed+=length;
    }
    if(packed!=data_sectors)return false;
    *out=(struct ki_sparse){p,p+512,p+512+(size_t)table_size,bytes,data_sectors,
                            ki_sparse_u32(p+16),count};
    return true;
}
static inline bool ki_sparse_read(const struct ki_sparse *s,uint64_t lba,uint8_t out[512]) {
    if(!s || !s->module || !out || lba>s->image_bytes/512)return false;
    if(lba==0) {
        static const uint8_t magic[8]={'K','I','L','I','N','S','T','1'};
        for(unsigned i=0;i<512;i++)out[i]=0;
        for(unsigned i=0;i<8;i++){out[i]=magic[i];out[8+i]=(uint8_t)(s->image_bytes>>(8*i));}
        ki_sparse_p32(out+16,s->image_crc);
        return true;
    }
    uint64_t sector=lba-1;
    uint32_t lo=0,hi=s->entries;
    while(lo<hi) {
        uint32_t mid=lo+(hi-lo)/2;
        const uint8_t *e=s->table+(size_t)mid*KI_SPARSE_ENTRY;
        uint64_t first=ki_sparse_u32(e), length=ki_sparse_u32(e+4);
        if(sector<first)hi=mid;
        else if(sector-first>=length)lo=mid+1;
        else {
            uint64_t offset=ki_sparse_u32(e+8)+sector-first;
            const uint8_t *src=s->data+(size_t)offset*512;
            for(unsigned i=0;i<512;i++)out[i]=src[i];
            return true;
        }
    }
    for(unsigned i=0;i<512;i++)out[i]=0;
    return true;
}
#endif
