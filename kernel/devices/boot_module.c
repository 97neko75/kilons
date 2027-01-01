#include <kilons/boot_module.h>
#include <kilons/block.h>
#include <kilons/ram_overlay.h>
#include <kilons/install_sparse.h>
#include <kilons/limine.h>
#include "../../include/partition_uuid.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#define MAX_MODULE_BYTES (256U * 1024U * 1024U)
struct image { const uint8_t *data; uint64_t bytes; };
static struct image rootfs;
static struct ki_sparse install_sparse;
static bool sparse_sector_read(void *ctx,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]) {
    return ki_sparse_read(ctx,lba,out);
}
static bool sector_read(void *ctx,uint64_t lba,uint8_t out[BLOCK_SECTOR_SIZE]){
    const struct image *im=ctx;
    if(lba>=im->bytes/BLOCK_SECTOR_SIZE)return false;
    const uint8_t *src=im->data+(size_t)lba*BLOCK_SECTOR_SIZE;
    for(unsigned i=0;i<BLOCK_SECTOR_SIZE;i++)out[i]=src[i];
    return true;
}
static bool exact(const char *value,const char *expected) {
    if (!value) return false;
    while (*value && *expected && *value == *expected) {
        ++value;
        ++expected;
    }
    return *value == 0 && *expected == 0;
}

bool boot_module_persistent_requested(void) {
    const struct limine_module_response *response=limine_modules();
    if(!response || response->module_count>1024 || !response->modules)return false;
    for(uint64_t i=0;i<response->module_count;i++) {
        const struct limine_file *module=response->modules[i];
        if(module && exact(module->string,"rootfs-ata-rw") && module->address &&
           module->size && module->size<=MAX_MODULE_BYTES &&
           module->size%BLOCK_SECTOR_SIZE==0)return true;
    }
    return false;
}
bool boot_module_desktop_requested(void) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules)return false;
    for(uint64_t i=0;i<r->module_count;i++)
        if(r->modules[i] && exact(r->modules[i]->string,"rootfs-desktop"))return true;
    return false;
}
bool boot_module_verbose_requested(void) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules)return false;
    for(uint64_t i=0;i<r->module_count;i++)
        if(r->modules[i] && exact(r->modules[i]->string,"rootfs-verbose"))return true;
    return false;
}
bool boot_module_large_console_requested(void) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules)return false;
    for(uint64_t i=0;i<r->module_count;i++)
        if(r->modules[i] && exact(r->modules[i]->string,"rootfs-console-large"))return true;
    return false;
}
bool boot_module_test_storage_requested(void) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules)return false;
    for(uint64_t i=0;i<r->module_count;i++)
        if(r->modules[i] && exact(r->modules[i]->string,"test-storage-rw"))return true;
    return false;
}
int boot_module_register_rootfs(void) {
    const struct limine_module_response *response=limine_modules();
    if(!response || response->module_count>1024 ||
       (response->module_count && !response->modules))return -1;
    for(uint64_t i=0;i<response->module_count;i++) {
        const struct limine_file *module=response->modules[i];
        if(!module || (!exact(module->string,"rootfs") && !exact(module->string,"rootfs-desktop") &&
           !exact(module->string,"rootfs-installer") && !exact(module->string,"rootfs-verbose") &&
           !exact(module->string,"rootfs-console-large")))continue;
        if(!module->address || !module->size || module->size>MAX_MODULE_BYTES ||
           module->size%BLOCK_SECTOR_SIZE)return -1;
        rootfs.data=(const uint8_t *)module->address;
        rootfs.bytes=module->size;
        struct block_device dev={rootfs.bytes/BLOCK_SECTOR_SIZE,sector_read,0,&rootfs};
        return block_register(&dev);
    }
    return -1;
}

bool boot_module_ram_requested(void) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules)return false;
    for(uint64_t i=0;i<r->module_count;i++)
        if(r->modules[i] && exact(r->modules[i]->string,"rootfs-ram-rw"))return true;
    return false;
}
int boot_module_register_ram_root(void) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules)return -1;
    for(uint64_t i=0;i<r->module_count;i++) {
        const struct limine_file *m=r->modules[i];
        if(!m || !exact(m->string,"rootfs-ram-rw"))continue;
        if(!m->address || !m->size || m->size>MAX_MODULE_BYTES || m->size%BLOCK_SECTOR_SIZE)return -1;
        return ram_overlay_register(m->address,m->size);
    }
    return -1;
}

/* Optional -pN selects a 1-based GPT/MBR table entry on the first disk. */
static enum boot_disk_kind disk_request(const char *s,unsigned *number,bool *writable) {
    const char *prefixes[]={"rootfs-ahci","rootfs-nvme"};
    for(unsigned k=0;k<2;k++) {
        const char *p=prefixes[k],*v=s;
        while(*p && *v==*p){p++;v++;}
        if(*p)continue;
        unsigned n=0;
        if(*v=='-' && v[1]=='p') {
            v+=2;
            if(*v<'1' || *v>'9')continue;
            do {n=n*10+(unsigned)(*v++-'0');if(n>128)break;}while(*v>='0' && *v<='9');
            if(n>128)continue;
        }
        if(exact(v,"-rw") || exact(v,"-ro")){
            *number=n;*writable=exact(v,"-rw");return k?BOOT_DISK_NVME:BOOT_DISK_AHCI;
        }
    }
    return BOOT_DISK_NONE;
}
static enum boot_disk_kind requested_disk(unsigned *number,bool *writable) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules)return BOOT_DISK_NONE;
    for(uint64_t i=0;i<r->module_count;i++) {
        const struct limine_file *m=r->modules[i];
        if(!m || !m->string)continue;
        enum boot_disk_kind kind=disk_request(m->string,number,writable);
        if(kind!=BOOT_DISK_NONE)return kind;
    }
    return BOOT_DISK_NONE;
}
enum boot_disk_kind boot_module_disk_kind(void) {
    unsigned number=0;bool writable=false;return requested_disk(&number,&writable);
}
unsigned boot_module_disk_partition(void) {
    unsigned number=0;bool writable=false;(void)requested_disk(&number,&writable);return number;
}

bool boot_module_disk_writable(void) {
    unsigned number=0;bool writable=false;
    return requested_disk(&number,&writable)!=BOOT_DISK_NONE && writable;
}

bool boot_module_installer_requested(void) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules)return false;
    for(uint64_t i=0;i<r->module_count;i++)
        if(r->modules[i] && exact(r->modules[i]->string,"rootfs-installer"))return true;
    return false;
}
int boot_module_register_install_source(void) {
    const struct limine_module_response *r=limine_modules();
    if(!r || r->module_count>1024 || !r->modules || !boot_module_installer_requested())return -1;
    const struct limine_file *found=0;
    for(uint64_t i=0;i<r->module_count;i++) {
        const struct limine_file *m=r->modules[i];
        if(!m || !exact(m->string,"install-payload"))continue;
        if(found)return -1;
        found=m;
    }
    if(!found || !found->address || !found->size || found->size>MAX_MODULE_BYTES ||
       found->size%BLOCK_SECTOR_SIZE)return -1;
    if(!ki_sparse_open(&install_sparse,found->address,found->size))return -1;
    struct block_device dev={install_sparse.image_bytes/BLOCK_SECTOR_SIZE+1,
                             sparse_sector_read,0,&install_sparse};
    int id=block_register(&dev);
    return id>=0 && block_mark_install_source(id)?id:-1;
}
int boot_module_root_uuid(uint8_t out[16]) {
    const struct limine_module_response *r=limine_modules();
    if(!out || !r || r->module_count>1024 || !r->modules)return 0;
    int found=0;
    const char prefix[]="rootfs-uuid-";
    for(uint64_t i=0;i<r->module_count;i++) {
        const struct limine_file *m=r->modules[i];
        if(!m || !m->string)continue;
        const char *s=m->string;unsigned j=0;
        while(prefix[j] && s[j]==prefix[j])j++;
        if(prefix[j])continue;
        if(found++)return -1;
        s+=j;
        /* Accept legacy raw GPT bytes and standard, hyphenated UUID text. */
        for(j=0;j<40 && s[j];j++) {}
        if(j<3 || !exact(s+j-3,"-rw"))return -1;
        unsigned length=j-3;
        if(length==32) {
            if(!ku_parse_raw(s,32,out))return -1;
        } else if(length==36) {
            if(!ku_parse(s,36,out))return -1;
        } else return -1;
        if(!ku_nonzero(out) || !m->address || !m->size || m->size>MAX_MODULE_BYTES ||
           m->size%BLOCK_SECTOR_SIZE)return -1;
    }
    return found;
}
