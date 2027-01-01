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
#include <kilons/pci.h>
#include <kilons/ac97.h>
#include <kilons/virtio_gpu.h>
#include <kilons/virgl.h>
#include <kilons/ahci.h>
#include <kilons/nvme.h>
#include <kilons/net.h>
#include <kilons/ata_pio.h>
#include <kilons/boot_module.h>
#include <kilons/limine.h>
#include <kilons/smp_topology.h>
#include <kilons/smp.h>
#include <kilons/amd64_smp.h>
#include <kilons/usb_host.h>
#include "../../include/partition_uuid.h"
static void print_number(uint64_t n) {
    char buf[21]; unsigned i = sizeof(buf)-1; buf[i]=0;
    do { buf[--i]=(char)('0'+n%10); n/=10; } while (n);
    console_write(buf+i);
}
static void halt(void) { console_boot_abort(); for (;;) __asm__ volatile ("cli; hlt"); }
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
    struct memory_stats physical;
    memory_get_stats(&physical);
    uint64_t before=physical.free_pages;
    console_write("kilons: usable free 4KiB frames: "); print_number(before); console_write("\n");
    if(KILONS_DIAGNOSTIC) {
        uint64_t a = page_alloc(), b = page_alloc();
        struct memory_stats current;
        memory_get_stats(&current);
        if (!a || !b || a == b || current.free_pages != before-2 ||
            !page_free(a) || !page_free(b) || page_free(a)) {
            console_write("kilons: ERROR physical allocator self-test failed\n"); halt();
        }
        memory_get_stats(&current);
        if(current.free_pages!=before) {console_write("kilons: ERROR physical allocator count\n");halt();}
        console_write("kilons: physical page allocator self-test passed\n");
    }
    if(!memory_validate()) {
        console_write("kilons: ERROR physical bitmap invariant violated\n");halt();
    }
    smp_local_init_bsp();
    tss_init();
    console_write("kilons: GDT/TSS and IST initialized\n");
    if (!vm_init()) { console_write("kilons: ERROR VM init\n"); halt(); }
    console_set_scale(boot_module_large_console_requested()?2:0);
    console_init();
    console_boot_begin(KILONS_DIAGNOSTIC || boot_module_verbose_requested());
    console_boot_stage("Memory and virtual mappings");
    enum smp_acpi_result smp_result = smp_topology_probe(boot.memmap);
    if (smp_result == SMP_ACPI_OK) {
        const struct smp_topology *topology = smp_topology_get();
        console_write("kilons: ACPI MADT CPUs "); print_number(topology->cpu_count);
        console_write(", enabled "); print_number(topology->enabled_count);
        console_write(", I/O APICs "); print_number(topology->ioapic_count);
        if (topology->bsp_id_valid) {
            console_write(", boot APIC ID "); print_number(topology->bsp_apic_id);
        }
        console_write("\n");
    } else {
        console_write(smp_result == SMP_ACPI_NOT_FOUND ? "kilons: ACPI MADT not found\n" :
                      smp_result == SMP_ACPI_LIMIT ? "kilons: ACPI MADT exceeds topology limits\n" :
                      "kilons: ACPI MADT unavailable or invalid\n");
    }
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
    console_boot_stage("Kernel heap");
    interrupt_init();
    /* Start auxiliary CPUs before enabling user dispatch. */
    smp_start();
    console_write("kilons: online kernel worker CPUs: ");
    print_number(smp_online_cpus()); console_write("\n");
    if(KILONS_DIAGNOSTIC) {
        if(!smp_worker_selftest()) {
            console_write("kilons: ERROR SMP worker self-test\n");halt();
        }
        console_write("kilons: SMP worker ranges self-test PASS\n");
    }

    wall_clock_init();
    console_write("kilons: IDT/PIC/PIT initialized (100 Hz nominal)\n");
    console_boot_stage("Interrupts and system clock");
    if(KILONS_DIAGNOSTIC) {
        /* Exercise worker creation without switching out the boot stack. */
        scheduler_init();
        if(thread_create(worker_a)<0 || thread_create(worker_b)<0) {
            console_write("kilons: ERROR creating worker threads\n");halt();
        }
    }
    pci_scan();
    console_write("kilons: PCI functions: "); print_number(pci_device_count());
    console_write(pci_scan_truncated()?" (table full)\n":"\n");
    if(virtio_gpu_init()) {
        console_write("kilons: virtio GPU 2D ready\n");
        if(virtio_gpu_3d_available())console_write("kilons: virtio GPU virgl available\n");
    }
    if(ac97_init())console_write("kilons: AC97 PCM output initialized\n");
    usb_host_init();
    int intel=e1000_init(interrupt_ticks());
    int amd=pcnet_init(interrupt_ticks());
    if(intel>=0)console_write("kilons: e1000 initialized, DHCP started\n");
    if(amd>=0)console_write("kilons: PCnet initialized, DHCP started\n");
    if(intel<0 && amd<0) {
        net_init_loopback(interrupt_ticks());
        console_write("kilons: Ethernet unavailable; loopback enabled\n");
    }
    block_init();
    console_boot_stage("Hardware discovery");
    /* Only an explicit boot entry can grant write access to a controller.
     * All ordinary boots discover hardware read-only. */
    enum boot_disk_kind disk_kind=boot_module_disk_kind();
    bool disk_writable=boot_module_disk_writable();
    uint8_t root_uuid[16];
    int uuid_request=boot_module_root_uuid(root_uuid);
    bool installer=boot_module_installer_requested();
    bool other_root=boot_module_ram_requested() || boot_module_persistent_requested() ||
                    disk_kind!=BOOT_DISK_NONE;
    if(uuid_request<0 || ((installer || uuid_request==1) && other_root) ||
       (installer && uuid_request)) {
        console_write("kilons: ERROR invalid or conflicting boot request\n");halt();
    }
    int selected_disk=-1;
    /* Only the diagnostic kernel accepts the disposable media test entry.
     * Production boots never grant this write access. */
    bool test_storage=KILONS_DIAGNOSTIC && boot_module_test_storage_requested();
    for(size_t i=0;i<pci_device_count();i++) {
        const struct pci_device *d=pci_device_at(i);
        if(d->class_code!=PCI_CLASS_STORAGE)continue;
        if(d->subclass==6 && d->interface==1) {
            unsigned found=0;
            for(unsigned port=0;port<32;port++) {
                int id;
                if(disk_kind==BOOT_DISK_AHCI && selected_disk<0) {
                    if(disk_writable)id=ahci_register_writable_block(d,port);
                    else id=ahci_register_block(d,port);
                    if(id>=0)selected_disk=id;
                    else if(disk_writable)id=ahci_register_block(d,port);
                } else if(installer || uuid_request==1 || test_storage) {
                    id=ahci_register_writable_block(d,port);
                    if(id<0)id=ahci_register_block(d,port);
                } else id=ahci_register_block(d,port);
                if(id>=0){
                    if(installer)(void)block_mark_installable(id);
                    found++;(void)block_scan_partitions(id);
                }
            }
            if(found){console_write("kilons: AHCI disks: ");print_number(found);console_write("\n");}
        } else if(d->subclass==8 && d->interface==2) {
            bool select=disk_kind==BOOT_DISK_NVME && selected_disk<0;
            int id=nvme_register(d,1,(select && disk_writable) || installer || uuid_request==1);
            if(id<0 && (installer || uuid_request==1) && !select)id=nvme_register(d,1,false);
            if(id>=0) {
                if(installer)(void)block_mark_installable(id);
                if(select)selected_disk=id;
                (void)block_scan_partitions(id);
                console_write("kilons: NVMe namespace registered\n");
            }
        }
    }
    int install_ata=-1;
    if(installer || uuid_request==1) {
        install_ata=ata_pio_register_writable_block();
        if(install_ata<0)install_ata=ata_pio_register_block();
        if(install_ata>=0) {
            if(installer)(void)block_mark_installable(install_ata);
            (void)block_scan_partitions(install_ata);
        }
    }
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
    if(uuid_request==1) {
        int part=block_find_partition_uuid(root_uuid);
        char uuid_text[37];ku_format(root_uuid,uuid_text,1);
        if(part<0) {
            console_write("kilons: ERROR installed root UUID ");
            console_write(uuid_text);
            console_write(part==-2?": duplicate partitions\n":
                          part==-3?": degraded GPT\n":": partition not found\n");
            halt();
        }
        int recovered=0;
        if(vfs_mkdir("/mnt/disk")<0 || vfs_mount_kilofs_boot("/mnt/disk",part,&recovered)<0) {
            console_write("kilons: ERROR cannot mount installed KILOFS root UUID ");
            console_write(uuid_text);
            console_write(" (errno ");print_number((unsigned)vfs_errno());
            console_write("); check disk with offline fsck.kilofs\n");halt();
        }
        if(recovered==1)console_write("kilons: dirty installed KILOFS checked and recovered\n");
        if(recovered==2)console_write("kilons: installed KILOFS checked and mounted read-only; writes disabled\n");
        console_write("kilons: installed KILOFS root mounted by UUID\n");
    } else if(boot_module_ram_requested()) {
        int disk=boot_module_register_ram_root();
        if(disk<0 || vfs_mkdir("/mnt/disk")<0 || vfs_mount_kilofs_persistent("/mnt/disk",disk)<0) {
            console_write("kilons: ERROR writable RAM root failed\n");halt();
        }
        console_write("kilons: writable volatile KILOFS root mounted from RAM overlay\n");
    } else if(disk_kind!=BOOT_DISK_NONE) {
        unsigned partition=boot_module_disk_partition();
        if(selected_disk>=0 && partition)selected_disk=block_partition_id(selected_disk,partition);
        if(selected_disk<0 || vfs_mkdir("/mnt/disk")<0 ||
           (disk_writable?vfs_mount_kilofs_persistent("/mnt/disk",selected_disk):
                          vfs_mount_kilofs("/mnt/disk",selected_disk,0))<0) {
            console_write("kilons: ERROR explicit AHCI/NVMe root failed\n");halt();
        }
        console_write(disk_writable?"kilons: persistent KILOFS root mounted from selected controller\n":
                                    "kilons: read-only KILOFS root mounted from selected controller\n");
    } else if(boot_module_persistent_requested()) {
        int disk=ata_pio_register_writable_block();
        if(disk<0 || vfs_mkdir("/mnt/disk")<0 ||
           vfs_mount_kilofs_persistent("/mnt/disk",disk)<0) {
            console_write("kilons: ERROR explicit persistent KILOFS boot failed\n");halt();
        }
        console_write("kilons: persistent KILOFS mounted from primary ATA master\n");
    }
    int boot_rootfs=(uuid_request==1 || boot_module_persistent_requested() || boot_module_ram_requested() || disk_kind!=BOOT_DISK_NONE)?0:boot_module_register_rootfs();
    if(installer && (boot_rootfs<0 || boot_module_register_install_source()<0)) {
        console_write("kilons: ERROR installer payload unavailable\n");halt();
    }
    if(boot_rootfs>=0 && uuid_request!=1 && !boot_module_persistent_requested() && !boot_module_ram_requested() && disk_kind==BOOT_DISK_NONE){
        if(vfs_mkdir("/mnt/disk")==0 && vfs_mount_kilofs("/mnt/disk",boot_rootfs,0)==0)
            console_write("kilons: boot KILOFS module mounted read-only at /mnt/disk\n");
        else { console_write("kilons: ERROR boot KILOFS module mount failed errno=");
            print_number(vfs_errno()); console_write("\n"); }
    }
    /* Discover the primary-master ATA disk even when booting from ISO.
     * Do not re-register an explicitly writable ATA root. */
    int ata=(boot_module_persistent_requested() || install_ata>=0) ? -1 : ata_pio_register_block();
    if(ata>=0) {
        console_write("kilons: ATA PIO disk registered (read-only)\n");
        if(boot_rootfs>=0 || boot_module_ram_requested() || disk_kind!=BOOT_DISK_NONE) {
            (void)block_scan_partitions(ata);
        }
        /* Detect an explicitly formatted whole-disk kilofs test image first.
         * Mount only when no boot module already occupies /mnt/disk. */
        if(boot_rootfs<0 && !boot_module_ram_requested() && disk_kind==BOOT_DISK_NONE &&
           vfs_mkdir("/mnt/disk")==0){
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
    console_boot_stage("Root filesystem");
    ring3_boot();
}
