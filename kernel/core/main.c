#include <stdint.h>
#include <kilons/console.h>
#include <kilons/version.h>
#include <kilons/serial.h>
#include <kilons/memory.h>
#include <kilons/keyboard.h>
#include <kilons/interrupt.h>
#include <kilons/file_time.h>
#include <kilons/vm.h>
#include <kilons/heap.h>
#include <kilons/tss.h>
#include <kilons/scheduler.h>
#include <kilons/ring3.h>
#include <kilons/ramfs.h>
#include <kilons/vfs.h>
#include <kilons/block.h>
#include <kilons/ata_pio.h>
#include <kilons/boot_module.h>
#include <kilons/limine.h>
static void print_number(uint64_t n) {
    char buf[21]; unsigned i = sizeof(buf)-1; buf[i]=0;
    do { buf[--i]=(char)('0'+n%10); n/=10; } while (n);
    console_write(buf+i);
}
static void halt(void) { for (;;) __asm__ volatile ("cli; hlt"); }
static void worker_a(void) { for (;;) { thread_sleep(10); } }
static void worker_b(void) { for (;;) { thread_sleep(25); } }
void kernel_main(void) {
    /* Serial is available before the Limine framebuffer is initialized. */
    serial_init();
    console_write("kilons " KILONS_VERSION_STRING ": amd64 long mode entered\n");
    struct limine_boot_info boot;
    if (!limine_boot_info(&boot) ||
        !memory_init(boot.memmap, limine_modules(), boot.kernel_phys_start,
                     boot.kernel_phys_end, boot.hhdm_offset)) {
        console_write("kilons: ERROR invalid Limine memory map\n"); halt();
    }
    uint32_t before = memory_free_pages();
    console_write("kilons: usable free 4KiB frames: "); print_number(before); console_write("\n");
    if(KILONS_DIAGNOSTIC) {
        uint64_t a = page_alloc(), b = page_alloc();
        if (!a || !b || a == b || memory_free_pages() != before-2 ||
            !page_free(a) || !page_free(b) || memory_free_pages() != before || page_free(a)) {
            console_write("kilons: ERROR physical allocator self-test failed\n"); halt();
        }
        console_write("kilons: physical page allocator self-test passed\n");
    }
    if(!memory_validate()) {
        console_write("kilons: ERROR physical bitmap invariant violated\n");halt();
    }
    tss_init();
    console_write("kilons: GDT/TSS and IST initialized\n");
    if (!vm_init()) { console_write("kilons: ERROR VM init\n"); halt(); }
    console_init();
    if(KILONS_DIAGNOSTIC) {
        uint64_t frame=page_alloc();
        if (!frame || !vm_map(VM_TEST_BASE,frame,VM_WRITABLE) || vm_translate(VM_TEST_BASE)!=frame) {
            console_write("kilons: ERROR VM map test\n"); halt();
        }
        volatile uint64_t *test=(volatile uint64_t *)(uintptr_t)VM_TEST_BASE;
        *test=0x4b494c4f4e53ULL;
        if (*test!=0x4b494c4f4e53ULL || !vm_unmap(VM_TEST_BASE) || vm_translate(VM_TEST_BASE) || !page_free(frame)) {
            console_write("kilons: ERROR VM unmap test\n"); halt();
        }
        console_write("kilons: virtual mapping self-test passed\n");
    }
    if (!heap_init()) { console_write("kilons: ERROR heap init\n"); halt(); }
    if(KILONS_DIAGNOSTIC) {
        uint64_t *heap_sample=kmalloc(sizeof(uint64_t)*8);
        if (!heap_sample) { console_write("kilons: ERROR kmalloc\n"); halt(); }
        for (unsigned i=0;i<8;i++) heap_sample[i]=i+100;
        for (unsigned i=0;i<8;i++) if (heap_sample[i]!=i+100) { console_write("kilons: ERROR heap test\n"); halt(); }
        if(!kfree(heap_sample) || kfree(heap_sample) || heap_used_bytes()!=0) {
            console_write("kilons: ERROR heap reclaim test\n");halt();
        }
        console_write("kilons: bootstrap heap self-test passed\n");
    }
    interrupt_init();
    wall_clock_init();
    console_write("kilons: IDT/PIC/PIT initialized (100 Hz nominal)\n");
    if(KILONS_DIAGNOSTIC) {
        /* Exercise worker creation without switching out the boot stack. */
        scheduler_init();
        if(thread_create(worker_a)<0 || thread_create(worker_b)<0) {
            console_write("kilons: ERROR creating worker threads\n");halt();
        }
    }
    block_init();
    if(KILONS_DIAGNOSTIC) {
        if(block_register_test_ramdisk()<0 || !block_selftest()) {
            console_write("kilons: ERROR block layer self-test failed\n");halt();
        }
        console_write("kilons: block RAM device self-test passed\n");
    }
    ramfs_init();
    vfs_init();
    console_write("kilons: RAMFS initialized for /tmp\n");
    /* Limine's named module is already mapped through the HHDM. Expose it as
     * a read-only block device, never copy or write it. */
    if(boot_module_persistent_requested()) {
        int disk=ata_pio_register_writable_block();
        if(disk<0 || vfs_mkdir("/mnt/disk")<0 ||
           vfs_mount_kilofs_persistent("/mnt/disk",disk)<0) {
            console_write("kilons: ERROR explicit persistent KILOFS boot failed\n");halt();
        }
        console_write("kilons: persistent KILOFS mounted from primary ATA master\n");
    }
    int iso_rootfs=boot_module_persistent_requested()?0:boot_module_register_rootfs();
    if(iso_rootfs>=0 && !boot_module_persistent_requested()){
        if(vfs_mkdir("/mnt/disk")==0 && vfs_mount_kilofs("/mnt/disk",iso_rootfs,0)==0)
            console_write("kilons: ISO rootfs module mounted read-only at /mnt/disk\n");
        else console_write("kilons: ERROR ISO rootfs mount failed\n");
    }
    /* Optional primary-master ATA disk. Never issues a sector write.
     * Mount the first valid FAT32 MBR partition at /mnt/disk read-only. */
    int ata=iso_rootfs<0 ? ata_pio_register_block() : -1;
    if(ata>=0) {
        console_write("kilons: ATA PIO disk registered (read-only)\n");
        /* Detect an explicitly formatted whole-disk kilofs test image first.
         * No sector is written to ATA hardware on normal boot. */
        if(vfs_mkdir("/mnt/disk")==0){
            int mounted=vfs_mount_kilofs("/mnt/disk",ata,0)==0;
            if(mounted)console_write("kilons: kilofs whole disk mounted read-only at /mnt/disk\n");
            for(unsigned part=0;part<4&&!mounted;part++){
                int device=block_register_mbr_partition(ata,part);
                if(device<0)continue;
                if(vfs_mount_kilofs("/mnt/disk",device,0)==0){
                    console_write("kilons: kilofs partition mounted read-only at /mnt/disk\n");
                    mounted=1;break;
                }
                if(vfs_mount_fat32("/mnt/disk",device)==0){
                    console_write("kilons: FAT32 partition mounted read-only at /mnt/disk\n");
                    mounted=1;break;
                }
            }
            if(!mounted)(void)vfs_rmdir("/mnt/disk");
        }
    }
    if(KILONS_DIAGNOSTIC) {
        if(!vfs_selftest()) {console_write("kilons: VFS regression FAIL\n");halt();}
        console_write("kilons: VFS regression PASS\n");
        if(!ramfs_selftest()) {console_write("kilons: RAMFS regression FAIL\n");halt();}
        console_write("kilons: RAMFS regression PASS\n");
    }
    if(vfs_use_boot_root()<0){console_write("kilons: rootfs requires executable /sbin/init\n");halt();}
    ring3_boot();
}
