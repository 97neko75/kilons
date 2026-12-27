#include <kilons/boot_module.h>
#include <kilons/block.h>
#include <kilons/limine.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct limine_module_response *response;
static struct block_device registered;
static int registrations;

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
    file.size=513;
    assert(boot_module_register_rootfs()<0 && registrations==2);
    file.size=sizeof image;file.address=NULL;
    assert(boot_module_register_rootfs()<0);
    file.address=image;file.string="rootfs-ata-rw";
    assert(boot_module_persistent_requested() && !boot_module_desktop_requested());
    assert(boot_module_register_rootfs()<0);
    modules.module_count=1025;
    assert(!boot_module_persistent_requested() && boot_module_register_rootfs()<0);
    modules.module_count=1;modules.modules=NULL;
    assert(!boot_module_desktop_requested() && boot_module_register_rootfs()<0);
    puts("Boot module desktop selection, bounds and read-only mapping PASS");
}
