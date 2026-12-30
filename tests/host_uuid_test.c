#define _POSIX_C_SOURCE 200809L
#include "../include/partition_uuid.h"
#include <kilons/block.h>
#include <kilons/boot_module.h>
#include <kilons/limine.h>
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static struct limine_module_response *response;
const struct limine_module_response *limine_modules(void) {return response;}
int ram_overlay_register(const void *p,uint64_t n) {(void)p;(void)n;return -1;}
int ki_test_fd;
static bool read_sector(void *ctx,uint64_t lba,uint8_t out[512]) {
    (void)ctx;return pread(ki_test_fd,out,512,(off_t)(lba*512))==512;
}
static bool write_sector(void *ctx,uint64_t lba,const uint8_t in[512]) {
    (void)ctx;(void)lba;(void)in;return false;
}
int main(int argc,char **argv) {
    const char *standard="00112233-4455-4677-8899-aabbccddeeff";
    const char *compact="00112233445546778899aabbccddeeff";
    const char *raw="33221100554477468899aabbccddeeff";
    const uint8_t expected[16]={0x33,0x22,0x11,0,0x55,0x44,0x77,0x46,
                                0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    uint8_t id[16],other[16];char text[37];
    assert(ku_parse(standard,36,id) && !memcmp(id,expected,16));
    assert(ku_parse(compact,32,other) && !memcmp(id,other,16));
    assert(ku_parse_raw(raw,32,other) && !memcmp(id,other,16));
    assert(ku_format(id,text,1)==36 && !strcmp(text,standard));
    assert(ku_format(id,text,0)==32 && !strcmp(text,raw));
    memset(other,0x55,16);
    assert(!ku_parse("00112233-4455-4677-8899-aabbccddeefg",36,other));
    assert(!ku_parse("00112233_4455-4677-8899-aabbccddeeff",36,other));
    for(unsigned i=0;i<16;i++)assert(other[i]==0x55);
    if(argc==1){puts("UUID text/GPT byte order and invalid inputs PASS");return 0;}
    /* Read the installed ESP's actual Limine configuration, then use the
     * production boot parser and GPT scanner to resolve its root partition. */
    assert(argc==3);
    ki_test_fd=open(argv[1],O_RDONLY);assert(ki_test_fd>=0);
    uint64_t sectors=0;assert(sscanf(argv[2],"%lu",&sectors)==1);
    uint8_t sector[512];assert(read_sector(NULL,4096,sector));
    uint32_t fat=(uint32_t)sector[36]|(uint32_t)sector[37]<<8|
                 (uint32_t)sector[38]<<16|(uint32_t)sector[39]<<24;
    assert(read_sector(NULL,4096+32+2*fat+6,sector));
    char *prefix=strstr((char *)sector,"rootfs-uuid-");assert(prefix);
    char *end=strchr(prefix,'\n');assert(end);*end=0;
    struct limine_file module={.address=sector,.size=512,.string=prefix};
    struct limine_file *files[]={&module};
    struct limine_module_response modules={.module_count=1,.modules=files};
    response=&modules;
    assert(boot_module_root_uuid(id)==1);
    block_init();
    struct block_device disk={sectors,read_sector,write_sector,NULL};
    int d=block_register(&disk);assert(d>=0 && block_scan_partitions(d)==3);
    int root=block_find_partition_uuid(id);struct block_identity identity;
    assert(root>=0 && block_identity(root,&identity) && identity.number==3 &&
           !memcmp(identity.partition_uuid,id,16));
    puts("Installed GPT UUID resolved from Limine config PASS");
    close(ki_test_fd);return 0;
}
