#include <kilons/boot_module.h>
#include <kilons/block.h>
#include <kilons/limine.h>
#include <kilons/install_sparse.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct limine_module_response *response;
static struct block_device registered;
static int registrations;
bool block_mark_install_source(int id) {return id==7;}

int ram_overlay_register(const void *p,uint64_t n) {(void)p;(void)n;return 8;}
const struct limine_module_response *limine_modules(void) { return response; }
int block_register(const struct block_device *dev) {
    registered=*dev;
    registrations++;
    return 7;
}

int main(void) {
    unsigned char image[1024],sector[512];
    for(unsigned i=0;i<sizeof image;i++)image[i]=(unsigned char)i;
    struct limine_file file={.address=image,.size=sizeof image,.string="rootfs-desktop"};
    struct limine_file *files[]={NULL,&file};
    struct limine_module_response modules={.module_count=2,.modules=files};
    assert(!boot_module_desktop_requested() && boot_module_register_rootfs()<0);
    response=&modules;
    assert(boot_module_desktop_requested() && !boot_module_persistent_requested());
    assert(boot_module_register_rootfs()==7 && registrations==1);
    assert(registered.sectors==2 && !registered.write);
    assert(registered.read(registered.ctx,1,sector));
    assert(!memcmp(sector,image+512,sizeof sector));
    assert(!registered.read(registered.ctx,2,sector));
    file.string="rootfs";
    assert(!boot_module_desktop_requested() && boot_module_register_rootfs()==7);
    file.string="rootfs-ram-rw";
    assert(boot_module_ram_requested() && boot_module_register_ram_root()==8);
    file.string="rootfs";
    file.size=513;
    assert(boot_module_register_rootfs()<0 && registrations==2);
    file.size=sizeof image;file.address=NULL;
    assert(boot_module_register_rootfs()<0);
    file.address=image;file.size=sizeof image;file.string="rootfs-installer";
    assert(boot_module_installer_requested() && boot_module_register_rootfs()==7);
    file.string="rootfs-verbose";
    assert(boot_module_verbose_requested() && !boot_module_desktop_requested());
    assert(boot_module_register_rootfs()==7);
    file.string="rootfs-installer";
    unsigned char packed[1536]={0};
    memcpy(packed,"KILSPRS1",8);
    packed[8]=0;packed[9]=4; /* 1024-byte virtual image */
    packed[20]=1;             /* one extent */
    packed[512+4]=1;          /* one sector at image LBA 0 */
    ki_sparse_p32(packed+24,ki_sparse_crc(packed+512,12));
    memcpy(packed+1024,image,512);
    struct limine_file payload={.address=packed,.size=sizeof packed,.string="install-payload"};
    files[0]=&payload;
    assert(boot_module_register_install_source()==7);
    assert(registered.sectors==3 && !registered.write);
    assert(registered.read(registered.ctx,0,sector) && !memcmp(sector,"KILINST1",8));
    assert(registered.read(registered.ctx,1,sector) && !memcmp(sector,image,512));
    assert(registered.read(registered.ctx,2,sector));
    for(unsigned i=0;i<512;i++)assert(!sector[i]);
    assert(!registered.read(registered.ctx,3,sector));
    packed[512+4]^=1;
    assert(boot_module_register_install_source()<0);
    files[0]=NULL;
    unsigned char uuid[16];
    file.string="rootfs-uuid-00112233445566778899aabbccddeeff-rw";
    assert(boot_module_root_uuid(uuid)==1 && uuid[0]==0 && uuid[15]==255);
    file.string="rootfs-uuid-00112233-4455-6677-8899-aabbccddeeff-rw";
    assert(boot_module_root_uuid(uuid)==1 && uuid[0]==0x33 && uuid[3]==0 &&
           uuid[4]==0x55 && uuid[6]==0x77 && uuid[15]==0xff);
    file.string="rootfs-uuid-00112233-4455-6677-8899-aabbccddeeff-rwX";
    assert(boot_module_root_uuid(uuid)<0);
    file.string="rootfs-uuid-00000000000000000000000000000000-rw";
    assert(boot_module_root_uuid(uuid)<0);
    file.string="rootfs-uuid-0011-rw";
    assert(boot_module_root_uuid(uuid)<0);
    file.string="rootfs-uuid-00112233445566778899aabbccddeeff-rw";
    payload.string=file.string;files[0]=&payload;
    assert(boot_module_root_uuid(uuid)<0);
    files[0]=NULL;
    file.address=image;file.string="rootfs-ata-rw";
    assert(boot_module_persistent_requested() && !boot_module_desktop_requested());
    assert(boot_module_register_rootfs()<0);
    file.string="rootfs-ahci-p1-ro";
    assert(boot_module_disk_kind()==BOOT_DISK_AHCI &&
           boot_module_disk_partition()==1 && !boot_module_disk_writable());
    file.string="rootfs-nvme-p128-rw";
    assert(boot_module_disk_kind()==BOOT_DISK_NVME &&
           boot_module_disk_partition()==128 && boot_module_disk_writable());
    file.string="rootfs-ahci-p129-rw";
    assert(boot_module_disk_kind()==BOOT_DISK_NONE);
    file.string="rootfs-ahci-p0-ro";
    assert(boot_module_disk_kind()==BOOT_DISK_NONE);
    modules.module_count=1025;
    assert(!boot_module_persistent_requested() && boot_module_register_rootfs()<0);
    modules.module_count=1;modules.modules=NULL;
    assert(!boot_module_desktop_requested() && boot_module_register_rootfs()<0);
    puts("Boot module desktop selection, bounds and read-only mapping PASS");
}
