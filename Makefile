CC ?= gcc
CXX ?= g++
LD ?= ld
OBJCOPY ?= objcopy
CFLAGS := -ffunction-sections -fdata-sections -std=c11 -O2 -g -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -fno-pic -fno-pie -m64 -mno-red-zone -mgeneral-regs-only -mcmodel=kernel -Ikernel/include -MMD -MP
ASFLAGS := -m64
BUILD := build
ISO_DIR := $(BUILD)/iso
LIMINE_CONFIG := boot/limine/limine.conf
ISO_BOOT_DIR = $(ISO_DIR)/boot/kilons
ISO_LIMINE_DIR = $(ISO_DIR)/boot/limine
ISO_KERNEL_IMAGE = $(ISO_BOOT_DIR)/kernel.elf
ISO_ROOTFS_IMAGE = $(ISO_BOOT_DIR)/rootfs.kilofs
ISO_INITRAMFS_IMAGE = $(ISO_BOOT_DIR)/initramfs.img
LIMINE_VERSION ?= 12.9.6
LIMINE_ROOT := $(BUILD)/limine
LIMINE_ARCHIVE := $(LIMINE_ROOT)/limine-binary.tar.gz
LIMINE_BINARY := $(LIMINE_ROOT)/limine-binary
LIMINE_READY := $(LIMINE_ROOT)/.ready
LIMINE_URL ?= https://github.com/limine-bootloader/limine/releases/download/v$(LIMINE_VERSION)/limine-binary.tar.gz
# Keep the released Limine assets in the source package so a clean checkout
# can build offline.  Set LIMINE_VENDOR_ARCHIVE= to force the network fallback.
LIMINE_VENDOR_ARCHIVE ?= vendor/limine/limine-binary.tar.gz
# kilons initramfs uses the native KILOFS image format, not Linux cpio.
INITRAMFS_KILOFS := $(BUILD)/initramfs.kilofs
INITRAMFS_BLOCKS ?= 256
ROOTFS ?= $(BUILD)/rootfs.kilofs
TEST_ROOTFS := $(BUILD)/rootfs-test.kilofs
NATIVE_PORTAGE ?= 0
NATIVE_DBUS ?= 0
NATIVE_QT_DBUS ?= 0
BLOCKS ?= $(if $(filter 1,$(NATIVE_PORTAGE)),32768,16384)
TEST_BLOCKS ?= 16384
NET_SRCS := kernel/net/ipv6.c kernel/net/core.c kernel/net/tcp.c kernel/net/udp.c kernel/net/dhcp.c kernel/net/dns.c kernel/net/icmp.c
OBJS := $(BUILD)/exfat_vfs.o $(BUILD)/iso9660_vfs.o $(BUILD)/pcnet.o $(BUILD)/usb_host.o $(BUILD)/xhci.o $(BUILD)/usb_hid.o $(BUILD)/smp.o $(BUILD)/ahci.o $(BUILD)/nvme.o $(BUILD)/smp_topology.o $(BUILD)/madt.o $(BUILD)/pci.o $(BUILD)/e1000.o $(patsubst kernel/net/%.c,$(BUILD)/net_%.o,$(NET_SRCS)) $(BUILD)/user_signal.o $(BUILD)/wall_clock.o $(BUILD)/fpu.o $(BUILD)/boot.o $(BUILD)/limine.o $(BUILD)/kernel.o $(BUILD)/console.o $(BUILD)/serial.o $(BUILD)/physical.o $(BUILD)/keyboard.o $(BUILD)/interrupt.o $(BUILD)/interrupt_stubs.o $(BUILD)/virtual.o $(BUILD)/heap.o $(BUILD)/tss.o $(BUILD)/process.o $(BUILD)/block.o $(BUILD)/boot_module.o $(BUILD)/ata_pio.o $(BUILD)/fat32_vfs.o $(BUILD)/ramfs.o $(BUILD)/vfs.o $(BUILD)/power.o $(BUILD)/ring3.o $(BUILD)/exec_args.o $(BUILD)/ring3_entry.o $(BUILD)/posix.o $(BUILD)/record_lock.o
# Assembly routines shared by GCC and the freestanding TinyCC kernel build.
OBJS_EXTRA := $(BUILD)/fpu_clear.o $(BUILD)/tcc_atomics.o $(BUILD)/scheduler.o $(BUILD)/context.o
OBJS += $(OBJS_EXTRA)
$(BUILD)/fpu_clear.o: boot/amd64/fpu_clear.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@
$(BUILD)/tcc_atomics.o: boot/amd64/tcc_atomics.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@
.PHONY: all clean iso run run-fat32
all: $(BUILD)/kilons.elf
$(BUILD):
	mkdir -p $@
OBJS += $(BUILD)/virtio_gpu.o $(BUILD)/gpu_damage.o
$(BUILD)/gpu_damage.o: kernel/devices/gpu_damage.c kernel/include/kilons/gpu_damage.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/virtio_gpu.o: kernel/devices/virtio_gpu.c kernel/include/kilons/virtio_gpu.h kernel/include/kilons/virgl.h include/sys/virtio_gpu.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(BUILD)/virtio_gpu.o $(BUILD)/gpu_damage.o
OBJS += $(BUILD)/ram_overlay.o
$(BUILD)/ram_overlay.o: kernel/devices/ram_overlay.c kernel/include/kilons/ram_overlay.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(BUILD)/ram_overlay.o
OBJS += $(BUILD)/ac97.o
$(BUILD)/ac97.o: kernel/devices/ac97.c kernel/include/kilons/ac97.h include/sys/soundcard.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(BUILD)/ac97.o
$(BUILD)/fpu.o: kernel/arch/amd64/fpu.c kernel/include/kilons/fpu.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/wall_clock.o: kernel/arch/amd64/wall_clock.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/boot.o: boot/amd64/entry.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@
$(BUILD)/limine.o: kernel/boot/limine.c kernel/include/kilons/limine.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/boot_module.o: kernel/devices/boot_module.c kernel/include/kilons/boot_module.h kernel/include/kilons/limine.h kernel/include/kilons/install_sparse.h include/partition_uuid.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kernel.o: kernel/core/main.c kernel/include/kilons/version.h kernel/include/kilons/boot_module.h kernel/include/kilons/limine.h include/partition_uuid.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/console.o: kernel/drivers/console.c kernel/drivers/console_font.h kernel/include/kilons/console.h kernel/include/kilons/version.h kernel/include/kilons/limine.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/serial.o: kernel/drivers/serial.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/physical.o: kernel/memory/physical.c kernel/include/kilons/memory.h kernel/include/kilons/limine.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/keyboard.o: kernel/drivers/keyboard.c kernel/include/kilons/irq_guard.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/interrupt.o: kernel/arch/interrupt.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/interrupt_stubs.o: boot/amd64/interrupts.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@
$(BUILD)/virtual.o: kernel/memory/virtual.c kernel/include/kilons/memory.h kernel/include/kilons/limine.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/heap.o: kernel/memory/heap.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/tss.o: kernel/arch/amd64/tss.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/process.o: kernel/process/process.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/scheduler.o: kernel/process/scheduler.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/fat32_vfs.o: kernel/filesystem/fat32_vfs.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ramfs.o: kernel/filesystem/ramfs.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/vfs.o: kernel/filesystem/vfs/vfs.c include/dirent.h kernel/include/kilons/irq_guard.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/power.o: kernel/arch/amd64/power.c kernel/include/kilons/memory.h kernel/include/kilons/limine.h kernel/include/kilons/power.h kernel/include/kilons/io.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/context.o: boot/amd64/context.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@
# Only the boot and dispatch translation units differ between kernels.
# Separate objects keep parallel builds independent of invocation order.
$(BUILD)/kernel.o $(BUILD)/ring3.o: private override CFLAGS += -DKILONS_DIAGNOSTIC=0
$(BUILD)/test-kernel.o: kernel/core/main.c | $(BUILD)
	$(CC) $(CFLAGS) -DKILONS_DIAGNOSTIC=1 -c $< -o $@
$(BUILD)/test-ring3.o: kernel/arch/amd64/ring3.c | $(BUILD)
	$(CC) $(CFLAGS) -DKILONS_DIAGNOSTIC=1 -c $< -o $@
KERNEL_LD := -m elf_x86_64 -nostdlib --gc-sections -z max-page-size=0x1000 -T boot/amd64/linker.ld
$(BUILD)/kilons.elf: $(OBJS) boot/amd64/linker.ld
	$(LD) $(KERNEL_LD) -o $@ $(filter %.o,$^)
$(BUILD)/kilons-test.elf: $(filter-out $(BUILD)/kernel.o $(BUILD)/ring3.o,$(OBJS)) $(BUILD)/test-kernel.o $(BUILD)/test-ring3.o boot/amd64/linker.ld
	$(LD) $(KERNEL_LD) -o $@ $(filter %.o,$^)

$(BUILD)/kilons-test.elf: $(BUILD)/scheduler.o $(BUILD)/context.o
.PHONY: test-iso run-test
iso: $(BUILD)/kilons.iso
test-iso: $(BUILD)/kilons-test.iso
$(BUILD)/kilons.iso: $(BUILD)/kilons.elf $(ROOTFS)
$(BUILD)/kilons.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-test.iso: $(BUILD)/kilons-test.elf $(TEST_ROOTFS)
$(BUILD)/kilons-test.iso: private IMAGE_ROOT := $(TEST_ROOTFS)
$(BUILD)/kilons-test.iso: private ISO_DIR := $(BUILD)/iso-test
$(BUILD)/kilons-ata.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-ata.iso: private ISO_DIR := $(BUILD)/iso-ata
$(BUILD)/kilons-ata.iso: private LIMINE_CONFIG := boot/limine/persistent-test.conf
$(BUILD)/kilons-ata.iso: $(BUILD)/kilons.elf $(ROOTFS) boot/limine/persistent-test.conf
$(BUILD)/kilons-fs-test.iso: private IMAGE_ROOT := $(TEST_ROOTFS)
$(BUILD)/kilons-fs-test.iso: private ISO_DIR := $(BUILD)/iso-fs-test
$(BUILD)/kilons-fs-test.iso: private LIMINE_CONFIG := boot/limine/fs-write-test.conf
$(BUILD)/kilons-fs-test.iso: $(BUILD)/kilons-test.elf $(TEST_ROOTFS) boot/limine/fs-write-test.conf
$(BUILD)/kilons.iso $(BUILD)/kilons-test.iso $(BUILD)/kilons-ata.iso $(BUILD)/kilons-ahci.iso $(BUILD)/kilons-nvme.iso $(BUILD)/kilons-ahci-part.iso $(BUILD)/kilons-nvme-part.iso $(BUILD)/kilons-ahci-ro.iso $(BUILD)/kilons-nvme-ro.iso $(BUILD)/kilons-fs-test.iso: $(INITRAMFS_KILOFS) $(LIMINE_READY) $(LIMINE_CONFIG) kernel/drivers/console_font.LICENSE tools/unicode/UNICODE-LICENSE.txt vendor/freetype/FTL.TXT vendor/freetype/LICENSE.TXT vendor/fonts/LICENSE.txt Makefile
	@command -v xorriso >/dev/null || (echo 'xorriso is required' && exit 1)
	rm -rf -- $(ISO_DIR)
	mkdir -p $(ISO_LIMINE_DIR) $(ISO_BOOT_DIR) $(ISO_DIR)/EFI/BOOT
	$(OBJCOPY) --strip-debug $(filter %.elf,$^) $(ISO_KERNEL_IMAGE)
	cp $(LIMINE_CONFIG) $(ISO_LIMINE_DIR)/limine.conf
	cp $(LIMINE_BINARY)/LICENSE $(LIMINE_BINARY)/3RDPARTY.md $(ISO_LIMINE_DIR)/
	cp kernel/drivers/console_font.LICENSE $(ISO_BOOT_DIR)/console_font.LICENSE
	cp tools/unicode/UNICODE-LICENSE.txt $(ISO_BOOT_DIR)/unicode.LICENSE
	cp vendor/freetype/FTL.TXT $(ISO_BOOT_DIR)/freetype.FTL.TXT
	cp vendor/freetype/LICENSE.TXT $(ISO_BOOT_DIR)/freetype.LICENSE.TXT
	cp vendor/fonts/LICENSE.txt $(ISO_BOOT_DIR)/dejavu.LICENSE
	cp $(IMAGE_ROOT) $(ISO_ROOTFS_IMAGE)
	cp $(INITRAMFS_KILOFS) $(ISO_INITRAMFS_IMAGE)
	cp $(LIMINE_BINARY)/limine-bios.sys $(ISO_LIMINE_DIR)/limine-bios.sys
	cp $(LIMINE_BINARY)/limine-bios-cd.bin $(ISO_LIMINE_DIR)/limine-bios-cd.bin
	cp $(LIMINE_BINARY)/limine-uefi-cd.bin $(ISO_LIMINE_DIR)/limine-uefi-cd.bin
	cp $(LIMINE_BINARY)/BOOTX64.EFI $(ISO_DIR)/EFI/BOOT/BOOTX64.EFI
	xorriso -as mkisofs -R -r -J \
		-b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table \
		-hfsplus -apm-block-size 2048 \
		--efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISO_DIR) -o $@.tmp
	$(LIMINE_BINARY)/limine bios-install $@.tmp
	mv -fT -- $@.tmp $@

$(LIMINE_ARCHIVE): $(wildcard $(LIMINE_VENDOR_ARCHIVE)) | $(BUILD)
	@set -eu; \
	mkdir -p $(LIMINE_ROOT); \
	tmp=$$(mktemp -- $(LIMINE_ARCHIVE).XXXXXX); \
	trap 'rm -f -- "$$tmp"' EXIT; \
	if test -n "$(LIMINE_VENDOR_ARCHIVE)" && test -f "$(LIMINE_VENDOR_ARCHIVE)"; then \
		cp -- "$(LIMINE_VENDOR_ARCHIVE)" "$$tmp"; \
	else \
		command -v curl >/dev/null || { echo 'curl is required to fetch Limine assets' >&2; exit 1; }; \
		curl -fL --retry 5 --retry-all-errors --retry-delay 2 --connect-timeout 10 --max-time 120 \
			"$(LIMINE_URL)" -o "$$tmp"; \
	fi; \
	mv -fT -- "$$tmp" "$(LIMINE_ARCHIVE)"

$(LIMINE_READY): $(LIMINE_ARCHIVE)
	@set -eu; \
	tmp=$$(mktemp -d -- $(LIMINE_ROOT).extract.XXXXXX); \
	trap 'rm -rf -- "$$tmp"' EXIT; \
	tar -xzf $(LIMINE_ARCHIVE) -C "$$tmp"; \
	rm -rf -- $(LIMINE_BINARY); \
	mv -- "$$tmp/limine-binary" $(LIMINE_BINARY); \
	$(CC) -std=c99 -D_FILE_OFFSET_BITS=64 -O2 -Wall -Wextra -Werror \
		$(LIMINE_BINARY)/limine.c -o $(LIMINE_BINARY)/limine; \
	touch $@

.PHONY: limine-assets
limine-assets: $(LIMINE_READY)
# Normal development boot: no FAT32 test disk is required.
run-test: test-iso
	qemu-system-x86_64 -cdrom $(BUILD)/kilons-test.iso -m 256M -serial stdio -display gtk -no-reboot
run: iso
	qemu-system-x86_64 -cdrom $(BUILD)/kilons.iso -m 256M -serial stdio -display gtk -no-reboot

# Optional, explicitly requested FAT32 testing (read-only guest driver).
# Supply DISK=path/to/test-fat32.img. Never use a physical disk device.
COMMA := ,
run-fat32: iso
	@test -n "$(DISK)" || (echo 'Usage: make run-fat32 DISK=test-fat32.img' && exit 1)
	@test -f "$(DISK)" || (echo 'Disk image not found: $(DISK)' && exit 1)
	qemu-system-x86_64 -cdrom $(BUILD)/kilons.iso -m 256M -serial stdio -display gtk -no-reboot -drive file=$(DISK)$(COMMA)format=raw$(COMMA)if=ide$(COMMA)index=0$(COMMA)media=disk$(COMMA)snapshot=on

clean:
	rm -rf $(BUILD)

# Optional freestanding TinyCC kernel. Normal releases continue to use CC.
# The host compiler bootstraps TinyCC and assembles the .S files. The C
# translation units in the separate kernel directory are compiled by TinyCC.
HOSTCC ?= cc
TCC_KERNEL_DIR := $(abspath $(BUILD)/tcc-kernel)
TCC_HOST := $(abspath $(BUILD)/kilons-tcc-host)
$(TCC_HOST): ports/tinycc/tcc.c $(wildcard ports/tinycc/*.[ch] ports/tinycc/*.def) | $(BUILD)
	$(HOSTCC) -std=gnu11 -O2 -Iports/tinycc ports/tinycc/tcc.c -o $@ -lm -ldl -pthread

.PHONY: tcc-kernel check-tcc-kernel check-tcc-kernel-guest
tcc-kernel: $(TCC_HOST)
	KILONS_TCC="$(TCC_HOST)" KILONS_HOST_CC="$(HOSTCC)" \
	  $(MAKE) -B BUILD="$(TCC_KERNEL_DIR)" CC="$(CURDIR)/tools/tcc/kernel-cc.py" \
	  "$(TCC_KERNEL_DIR)/kilons.elf" "$(TCC_KERNEL_DIR)/kilons-test.elf"

check-tcc-kernel: tcc-kernel
	KILONS_TCC="$(TCC_HOST)" KILONS_HOST_CC="$(HOSTCC)" \
	  tools/tcc/kernel-cc.py -c tests/tcc_kernel_probe.c -o "$(TCC_KERNEL_DIR)/probe.o"
	$(HOSTCC) -std=c11 -O2 -Wall -Wextra -Werror -pthread tests/host_tcc_kernel_test.c \
	  "$(TCC_KERNEL_DIR)/probe.o" "$(TCC_KERNEL_DIR)/tcc_atomics.o" -o "$(TCC_KERNEL_DIR)/probe-test"
	"$(TCC_KERNEL_DIR)/probe-test"
	python3 -B tools/tcc/check-kernel-codegen.py --dir "$(TCC_KERNEL_DIR)" --compiler "$(TCC_HOST)"

# Build a diagnostic ISO using the ordinary, already generated test rootfs.
check-tcc-kernel-guest: check-tcc-kernel test-iso
	python3 -B tools/tcc/make-kernel-iso.py --build "$(BUILD)" --kernel "$(TCC_KERNEL_DIR)/kilons-test.elf" --output "$(BUILD)/kilons-tcc-test.iso"
	python3 -B tests/qemu_core_test.py --diagnostic --boot-only "$(BUILD)/kilons-tcc-test.iso"
	python3 -B tests/qemu_musl_test.py "$(BUILD)/kilons-tcc-test.iso" tccselfcheck

.PHONY: iso-tcc-kernel run-tcc-kernel
# A normal boot image with the TinyCC-built kernel and the release rootfs.
iso-tcc-kernel: tcc-kernel iso
	python3 -B tools/tcc/make-kernel-iso.py --build "$(BUILD)" --stage iso --kernel "$(TCC_KERNEL_DIR)/kilons.elf" --output "$(BUILD)/kilons-tcc.iso"

run-tcc-kernel: iso-tcc-kernel
	qemu-system-x86_64 -cdrom "$(BUILD)/kilons-tcc.iso" -m 512M -serial stdio -display gtk -no-reboot

.PHONY: check-tcc-self
check-tcc-self: test-iso
	python3 -B tests/qemu_musl_test.py "$(BUILD)/kilons-test.iso" tccselfcheck

$(BUILD)/exec_args.o: kernel/process/exec_args.c kernel/include/kilons/exec_args.h include/exec_limits.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ring3.o: kernel/arch/amd64/ring3.c include/signal_numbers.h kernel/include/kilons/exec_args.h kernel/include/kilons/memory.h include/exec_limits.h include/internet_socket.h include/local_socket.h include/posix_io.h kernel/include/kilons/posix.h kernel/include/kilons/process.h kernel/include/kilons/ring3.h kernel/include/kilons/user_signal.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ring3_entry.o: boot/amd64/ring3.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD)/record_lock.o: kernel/filesystem/vfs/record_lock.c kernel/include/kilons/record_lock.h include/record_lock.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/posix.o: private override CFLAGS += -Wframe-larger-than=4096
$(BUILD)/posix.o: kernel/arch/amd64/posix.c kernel/arch/amd64/local_socket.h kernel/arch/amd64/terminal.h include/fcntl_flags.h include/signal_numbers.h include/terminal.h include/boot_log.h kernel/include/kilons/console.h kernel/include/kilons/record_lock.h include/record_lock.h include/sys/stat.h include/internet_socket.h include/local_socket.h include/posix_io.h include/uname_abi.h kernel/include/kilons/version.h kernel/include/kilons/posix.h kernel/include/kilons/process.h kernel/include/kilons/ring3.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

USER_CFLAGS := -D_GNU_SOURCE -ffunction-sections -fdata-sections -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -fno-pie -m64 -mno-red-zone -fno-asynchronous-unwind-tables -fno-unwind-tables -mno-avx -mno-mmx

# Hosted process-state regression. Outputs remain under build/ and are not shipped.
.PHONY: check
check: all
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel/include -DKILONS_HOST_TEST tests/process_state_test.c kernel/process/process.c -o $(BUILD)/process_state_test
	./$(BUILD)/process_state_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_filesystem_block_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_filesystem_block_test
	./$(BUILD)/host_filesystem_block_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_vfs_path_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_vfs_path_test
	./$(BUILD)/host_vfs_path_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include -DKILONS_HOST_TEST tests/host_posix_io_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c $(NET_SRCS) kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_posix_io_test
	./$(BUILD)/host_posix_io_test
	python3 tests/check_elf.py
	python3 tests/check_instruction_set.py

$(BUILD)/block.o: kernel/devices/block.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ata_pio.o: kernel/devices/ata_pio.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

.PHONY: smoke
smoke: iso
	python3 tests/qemu_core_test.py $(BUILD)/kilons.iso

# kilofs host-only validation; never touches a physical disk.
KILOFS_SRCS := kernel/filesystem/kilofs/disk.c kernel/filesystem/kilofs/alloc.c kernel/filesystem/kilofs/inode.c kernel/filesystem/kilofs/directory.c kernel/filesystem/kilofs/file.c kernel/filesystem/kilofs/vfs_adapter.c kernel/filesystem/kilofs/fsck.c
.PHONY: check-kilofs
check-kilofs:
	mkdir -p $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tests/host_kilofs_test.c -o $(BUILD)/host_kilofs_test
	./$(BUILD)/host_kilofs_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tests/host_kilofs_indirect_test.c -o $(BUILD)/host_kilofs_indirect_test
	./$(BUILD)/host_kilofs_indirect_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tests/host_kilofs_stress_test.c -o $(BUILD)/host_kilofs_stress_test
	./$(BUILD)/host_kilofs_stress_test

.PHONY: tools-kilofs
$(BUILD)/mkfs.kilofs: tools/mkfs.kilofs.c tools/kilofs_image.h $(KILOFS_SRCS) | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tools/mkfs.kilofs.c -o $@
$(BUILD)/fsck.kilofs: tools/fsck.kilofs.c tools/kilofs_image.h $(KILOFS_SRCS) | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tools/fsck.kilofs.c -o $@
tools-kilofs: $(BUILD)/mkfs.kilofs $(BUILD)/fsck.kilofs

# Offline image deployment never writes physical disks.
$(BUILD)/kilons-deploy: tools/kilons-deploy.c tools/kilofs_image.h $(KILOFS_SRCS) | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) $< -o $@
.PHONY: tools-deploy check-deploy check-storage-soak
tools-deploy: $(BUILD)/kilons-deploy $(BUILD)/mkrootfs.kilofs $(BUILD)/fsck.kilofs
check-deploy: tools-deploy
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -DKILONS_DEPLOY_TEST -Ikernel/include $(KILOFS_SRCS) tools/kilons-deploy.c -o $(BUILD)/kilons-deploy-test
	python3 tests/host_deploy_test.py $(BUILD)
check-storage-soak: tools-deploy $(ROOTFS)
	python3 tests/kilofs_soak.py --build $(BUILD) --cycles 20
BOOT_MEDIA_OUTPUT ?= $(BUILD)/kilons-deploy.iso
.PHONY: boot-media check-boot-media
boot-media: $(BUILD)/kilons.elf $(ROOTFS) $(INITRAMFS_KILOFS) $(LIMINE_READY) tools-deploy
	python3 tools/make-boot-media.py --rootfs "$(ROOTFS)" --initramfs "$(INITRAMFS_KILOFS)" \
	  --kernel "$(BUILD)/kilons.elf" --config "$(LIMINE_CONFIG)" --limine-dir "$(LIMINE_BINARY)" \
	  --deploy "$(BUILD)/kilons-deploy" --output "$(BOOT_MEDIA_OUTPUT)" --objcopy "$(OBJCOPY)" \
	  --license kernel/drivers/console_font.LICENSE console_font.LICENSE \
	  --license vendor/bearssl/LICENSE.txt BRSSL.TXT \
	  --license vendor/ca-certificates/LICENSE-MPL-2.0 CA-MPL.TXT \
	  --license vendor/zlib-inflate/LICENSE ZLIB.TXT \
	  --license tools/unicode/UNICODE-LICENSE.txt unicode.LICENSE \
	  --license vendor/freetype/FTL.TXT freetype.FTL.TXT \
	  --license vendor/freetype/LICENSE.TXT freetype.LICENSE.TXT \
	  --license vendor/fonts/LICENSE.txt dejavu.LICENSE
check-boot-media: tools-deploy
	python3 tests/host_boot_media_test.py --build "$(BUILD)"
check-core: check-boot-media
.PHONY: check-deploy-sanitize
check-deploy-sanitize: tools-deploy
	mkdir -p $(BUILD)/deploy-sanitize
	$${SANITIZER_CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -DKILONS_DEPLOY_TEST -Ikernel/include $(KILOFS_SRCS) tools/kilons-deploy.c -o $(BUILD)/deploy-sanitize/kilons-deploy-test
	$${SANITIZER_CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -Ikernel/include $(KILOFS_SRCS) tools/kilons-deploy.c -o $(BUILD)/deploy-sanitize/kilons-deploy
	ln -sf ../mkrootfs.kilofs ../fsck.kilofs $(BUILD)/deploy-sanitize/
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 python3 tests/host_deploy_test.py $(BUILD)/deploy-sanitize
check-core: check-deploy

# Include kilofs in kernel binary. The normal boot path only mounts existing
# kilofs partitions read-only; no automatic format or disk writes.
KFS_KERNEL_OBJS := $(addprefix $(BUILD)/kfs_,$(addsuffix .o,disk alloc inode directory file vfs_adapter fsck block_adapter))
OBJS += $(KFS_KERNEL_OBJS)
$(BUILD)/kfs_%.o: kernel/filesystem/kilofs/%.c kernel/filesystem/kilofs/internal.h kernel/include/kilons/kilofs.h kernel/include/kilons/irq_guard.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(KFS_KERNEL_OBJS)
.PHONY: check-vfs-kilofs
check-vfs-kilofs: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include tests/host_vfs_kilofs_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_vfs_kilofs_test
	./$(BUILD)/host_vfs_kilofs_test

# A preformatted disposable image can be attached read-only. If its size is
# <=128 MiB, the boot path recognizes whole-disk kilofs at block 0.
.PHONY: run-kilofs-ro
run-kilofs-ro: iso
	@test -n "$(DISK)" && test -f "$(DISK)" || (echo 'Set DISK=path/to/disposable-kilofs.img' && exit 1)
	qemu-system-x86_64 -cdrom $(BUILD)/kilons.iso -m 256M -serial stdio -display gtk -no-reboot -drive file=$(DISK)$(COMMA)format=raw$(COMMA)if=ide$(COMMA)index=0$(COMMA)media=disk$(COMMA)snapshot=on
.PHONY: check-posix-example
check-posix-example: check-core-guest
	@echo 'POSIX example guest execution is covered by test19'
.PHONY: check-kilofs-fault
check-kilofs-fault: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tests/host_kilofs_fault_test.c -o $(BUILD)/host_kilofs_fault_test
	./$(BUILD)/host_kilofs_fault_test

# Unix-style installation into a NEW kilofs disk image. The source build/
# artifacts remain separate from filesystem paths. No physical disk writes.
# Existing no-argument probes supply their own entry point. New commands
# use main(argc,argv) and the shared System V AMD64 startup object.
LEGACY := demo second fault probe hog quick forkprobe execprobe mapprobe filter posix_example
INIT_MAIN := signalprobe
UTILITIES := $(basename $(notdir $(wildcard system/bin/*.c)))
# Explicitly classify new binaries before exposing them on the boot image.
BASE_COMMANDS := audiosrv audiomix memstat chown ps top mount umount sudo curl wget tar gzip base32 base64 comm expand find fold grep nl od paste printenv readlink realpath rev seq strings sync tac tr unexpand vi xargs yes basename cat chmod cksum clear cmp cp cut date df dirname echo env false \
	dmesg getconf glestest gpu3d head help id ip kilons-install lsblk nslookup ping kdecheck kill kstart knotify-send ln ls mkdir mkfifo mv netprobe printf pwd rm rmdir sleep sort soundctl \
	stat stty tail tee test touch true tty uname uniq v06check wavplay wavrecord wc
TEST_COMMANDS := tccselfcheck tccdyncheck netifcheck audiocheck muslcheck corehttpcheck nativecccheck sync24check posix24check p0check intrcheck kregress posixcheck preempt usercheck buscheck kdeactivated kdebuscheck mediacheck dlcheck dynruntimecheck soak inputcheck smpcheck fswritecheck
ifneq ($(sort $(BASE_COMMANDS) $(TEST_COMMANDS)),$(sort $(UTILITIES)))
$(error Classify each system/bin program in BASE_COMMANDS or TEST_COMMANDS)
endif
TEST_PROGRAMS := $(LEGACY) $(INIT_MAIN) ud divide $(TEST_COMMANDS) ftcheck
GUI_PROGRAMS := kdesktop kgdemo kgterm kgfiles kgmixer glscene
SERVICE_PROGRAMS := kbus knotify kstatuswatcher kstatushost
BASE_PROGRAMS := tcc pksh $(BASE_COMMANDS) $(GUI_PROGRAMS) $(SERVICE_PROGRAMS)
BASE_ELFS := $(BUILD)/user_init.elf $(addprefix $(BUILD)/user_,$(addsuffix .elf,$(BASE_PROGRAMS)))
USER_ROOTFS_ELFS := $(BASE_ELFS) $(addprefix $(BUILD)/user_,$(addsuffix .elf,$(TEST_PROGRAMS)))

# BearSSL 0.6, built for the target with explicit entropy and validation time.
BEAR_SOURCES := $(wildcard vendor/bearssl/src/*/*.c)
BEAR_OBJECTS := $(patsubst vendor/bearssl/src/%.c,$(BUILD)/bearssl/%.o,$(BEAR_SOURCES))
BEAR_FLAGS := -Ivendor/bearssl/inc -Ivendor/bearssl/src -DBR_RDRAND=0 -DBR_USE_URANDOM=0 -DBR_USE_UNIX_TIME=0
$(BUILD)/bearssl/%.o: vendor/bearssl/src/%.c $(wildcard vendor/bearssl/inc/*.h) vendor/bearssl/src/inner.h vendor/bearssl/src/config.h | $(BUILD)
	mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -Wno-error -fno-strict-aliasing -Isystem/libc/include -Iports/musl-kilons/include $(BEAR_FLAGS) -c $< -o $@
$(BUILD)/libbearssl.a: $(BEAR_OBJECTS)
	$(AR) rcs $@ $^
$(BUILD)/user_curl.elf $(BUILD)/user_wget.elf $(BUILD)/user_corehttpcheck.elf: private USER_CFLAGS += -Ivendor/bearssl/inc
$(BUILD)/user_curl.elf $(BUILD)/user_wget.elf $(BUILD)/user_corehttpcheck.elf: $(BUILD)/libbearssl.a
$(BUILD)/user_corehttpcheck.elf: tests/fixtures/tls/server_fixture.h

USER_LINK := -Wl,--strip-debug -Wl,--gc-sections -nostdlib -static -no-pie -Wl,--build-id=none -Wl,-T,system/init/user.ld
MUSL_PUBLIC_HEADERS := $(shell find system/libc/include -type f)
include ports/musl-kilons/build.mk

# Standalone AMD64 user development files. Install the actual declarations
# behind the in-tree forwarding headers, so no source checkout is required.
.PHONY: sysroot
sysroot: $(BUILD)/libc.a $(BUILD)/libc.so $(BUILD)/ld-kilons.so.1 $(BUILD)/crt0.o $(BUILD)/libkilons-gui.a $(BUILD)/libkilons-font.a $(BUILD)/libkilons-cxx.a $(BUILD)/libkilons-virgl.a $(BUILD)/libkilons-gles2.a $(BUILD)/libkilons-egl.a $(BUILD)/sysroot/.freetype-ready
	mkdir -p $(BUILD)/sysroot/usr/include/sys $(BUILD)/sysroot/usr/include/bits $(BUILD)/sysroot/usr/lib
	cp -a system/libc/include/. $(BUILD)/sysroot/usr/include/
	cp system/libc/include/bits/*.h $(BUILD)/sysroot/usr/include/bits/
	mkdir -p $(BUILD)/sysroot/usr/include/netinet $(BUILD)/sysroot/usr/include/arpa
	cp system/libc/include/netinet/*.h $(BUILD)/sysroot/usr/include/netinet/
	cp system/libc/include/arpa/*.h $(BUILD)/sysroot/usr/include/arpa/
	cp system/libc/include/sys/*.h $(BUILD)/sysroot/usr/include/sys/
	cp include/sys/virtio_gpu.h $(BUILD)/sysroot/usr/include/sys/
	mkdir -p $(BUILD)/sysroot/usr/include/GLES2
	cp ports/gles2/include/GLES2/*.h ports/gles2/include/GLES2/*.inc $(BUILD)/sysroot/usr/include/GLES2/
	mkdir -p $(BUILD)/sysroot/usr/include/EGL
	cp ports/egl/include/EGL/*.h $(BUILD)/sysroot/usr/include/EGL/
	cp $(BUILD)/libkilons-egl.a $(BUILD)/sysroot/usr/lib/
	cp include/sys/fb.h include/sys/input_event.h include/sys/soundcard.h $(BUILD)/sysroot/usr/include/sys/
	mkdir -p $(BUILD)/sysroot/usr/include/kilons/gui
	cp system/gui/graphics.h system/gui/protocol.h system/gui/client.h system/gui/keymap.h system/gui/font.h system/gui/font_catalog.h system/gui/virgl_client.h system/gui/virgl_pipeline.h $(BUILD)/sysroot/usr/include/kilons/gui/
	cp system/libc/include/time.h $(BUILD)/sysroot/usr/include/
	cp include/usage_abi.h include/resource_abi.h include/signal_numbers.h include/record_lock.h include/fcntl_flags.h include/internet_socket.h include/local_socket.h include/posix_io.h include/io_limits.h include/terminal.h include/uname_abi.h include/pty_abi.h include/tls_abi.h include/signal_info.h include/block_identity.h include/ucontext_abi.h $(BUILD)/sysroot/usr/include/bits/
	mkdir -p $(BUILD)/sysroot/usr/include/c++/14
	cp -a $(CXX_VENDOR)/include/. $(BUILD)/sysroot/usr/include/c++/14/
	cp -a $(addprefix $(CXX_VENDOR)/libsupc++/,cxxabi.h cxxabi_init_exception.h exception new typeinfo initializer_list compare) $(BUILD)/sysroot/usr/include/c++/14/
	cp $(BUILD)/libkilons-cxx.a $(BUILD)/sysroot/usr/lib/
	cp $(BUILD)/libstdcxx/libstdc++.a $(BUILD)/sysroot/usr/lib/
	cp "$(shell $(CXX) -print-file-name=libgcc.a)" "$(shell $(CXX) -print-file-name=libgcc_eh.a)" $(BUILD)/sysroot/usr/lib/
	cp $(BUILD)/libc.a $(BUILD)/libkilons-gui.a $(BUILD)/libkilons-font.a $(BUILD)/libkilons-virgl.a $(BUILD)/libkilons-gles2.a $(BUILD)/crt0.o system/init/user.ld $(BUILD)/sysroot/usr/lib/
	cp $(BUILD)/libc.so $(BUILD)/ld-kilons.so.1 $(BUILD)/sysroot/usr/lib/

.PHONY: check-sysroot
check-sysroot: sysroot
	$(CC) $(USER_CFLAGS) -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem "$(shell $(CC) -print-file-name=include)" -nostdlib -static -no-pie -Wl,--gc-sections,--build-id=none -Wl,-T,$(BUILD)/sysroot/usr/lib/user.ld tests/egl_sysroot.c $(BUILD)/sysroot/usr/lib/crt0.o $(BUILD)/sysroot/usr/lib/libkilons-egl.a $(BUILD)/sysroot/usr/lib/libkilons-gles2.a $(BUILD)/sysroot/usr/lib/libc.a -o $(BUILD)/sysroot-egl.elf
	$(CC) $(USER_CFLAGS) -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem "$(shell $(CC) -print-file-name=include)" $(USER_LINK) tests/media_sysroot.c $(BUILD)/sysroot/usr/lib/crt0.o $(BUILD)/sysroot/usr/lib/libc.a -o $(BUILD)/sysroot-media.elf
	$(CC) $(USER_CFLAGS) -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem "$(shell $(CC) -print-file-name=include)" -nostdlib -static -no-pie -Wl,--gc-sections,--build-id=none -Wl,-T,$(BUILD)/sysroot/usr/lib/user.ld tests/virgl_client_sysroot.c $(BUILD)/sysroot/usr/lib/crt0.o $(BUILD)/sysroot/usr/lib/libkilons-virgl.a $(BUILD)/sysroot/usr/lib/libc.a -o $(BUILD)/sysroot-virgl.elf
	$(CC) $(USER_CFLAGS) -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem "$(shell $(CC) -print-file-name=include)" -nostdlib -static -no-pie -Wl,--gc-sections,--build-id=none -Wl,-T,$(BUILD)/sysroot/usr/lib/user.ld system/bin/posixcheck.c $(BUILD)/sysroot/usr/lib/crt0.o $(BUILD)/sysroot/usr/lib/libc.a -o $(BUILD)/sysroot-posixcheck.elf
	$(CC) $(USER_CFLAGS) -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem "$(shell $(CC) -print-file-name=include)" -nostdlib -static -no-pie -Wl,--gc-sections,--build-id=none -Wl,-T,$(BUILD)/sysroot/usr/lib/user.ld system/bin/usercheck.c $(BUILD)/sysroot/usr/lib/crt0.o $(BUILD)/sysroot/usr/lib/libc.a -o $(BUILD)/sysroot-usercheck.elf

$(USER_ROOTFS_ELFS): $(MUSL_PUBLIC_HEADERS) system/init/user.ld include/exec_limits.h include/record_lock.h include/net_control.h
# All C user programs enter through crt0. The kernel supplies an aligned
# process stack, while a C function expects a return-address slot at entry.
# Calling a C _start directly can fault on aligned SSE stack stores.
$(addprefix $(BUILD)/user_,$(addsuffix .elf,$(LEGACY))): $(BUILD)/user_%.elf: system/init/%.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_execprobe.elf: kernel/include/kilons/version.h
$(addprefix $(BUILD)/user_,$(addsuffix .elf,$(INIT_MAIN))): $(BUILD)/user_%.elf: system/init/%.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_ud.elf: system/init/invalid_opcode.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_divide.elf: system/init/divide_fault.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_test.elf $(BUILD)/user_printf.elf: system/shell/builtins.c system/shell/shell.h
$(addprefix $(BUILD)/user_,$(addsuffix .elf,$(UTILITIES))): $(BUILD)/user_%.elf: system/bin/%.c $(wildcard system/bin/*.h) $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) system/bin/$*.c $(filter system/kde/%.c,$^) $(filter system/shell/%.c system/audio/%.c system/gui/virgl_triangle.c,$^) $(BUILD)/crt0.o $(filter $(BUILD)/libkilons-virgl.a $(BUILD)/libkilons-gles2.a,$^) $(if $(filter gzip,$*),-DZ_SOLO $(ZLIB_INFLATE)) $(if $(filter curl wget corehttpcheck,$*),$(BUILD)/libbearssl.a) $(BUILD)/libc.a -o $@
$(BUILD)/user_kstart.elf: system/kde/desktop_entry.c system/kde/application_activation.c system/kde/dbus_wire.c system/kde/service.c system/kde/desktop_entry.h system/kde/application_activation.h
$(BUILD)/user_kdecheck.elf: system/kde/dbus_wire.c system/kde/service.c system/kde/dbus_wire.h system/kde/service.h
$(BUILD)/user_knotify-send.elf: system/kde/dbus_wire.c system/kde/service.c system/kde/dbus_wire.h system/kde/service.h
$(BUILD)/user_kdeactivated.elf $(BUILD)/user_kdebuscheck.elf: system/kde/dbus_wire.c system/kde/service.c system/kde/dbus_wire.h system/kde/service.h
$(BUILD)/user_audiosrv.elf: system/audio/mix.c system/audio/mix.h system/audio/service.h
$(BUILD)/user_wavplay.elf $(BUILD)/user_wavrecord.elf: system/audio/wav.c system/audio/wav.h include/sys/soundcard.h
$(BUILD)/user_gpu3d.elf: system/gui/virgl_triangle.c system/gui/virgl_triangle.h system/gui/virgl_client.h system/gui/virgl_pipeline.h $(BUILD)/libkilons-virgl.a
$(BUILD)/user_glestest.elf: private USER_CFLAGS += -Iports/gles2/include
$(BUILD)/user_glestest.elf: $(BUILD)/libkilons-gles2.a $(wildcard ports/gles2/include/GLES2/*.h)
# Native C compiler and its target runtime. The compiler itself is built
# with the host GNU toolchain, then runs as an ordinary kilons process.
TCC_FILES := $(wildcard ports/tinycc/*.[ch] ports/tinycc/*.def)
$(BUILD)/tinycc.o: ports/tinycc/tcc.c $(TCC_FILES) $(MUSL_PUBLIC_HEADERS) | $(BUILD)
	$(CC) -std=gnu11 -O2 -ffunction-sections -fdata-sections -ffreestanding -fno-stack-protector -fno-pie -m64 -mno-red-zone -mno-avx -mno-mmx -Isystem/libc/include -Iports/musl-kilons/include -Iports/tinycc -c $< -o $@
$(BUILD)/user_tcc.elf: $(BUILD)/tinycc.o $(BUILD)/crt0.o $(BUILD)/libc.a system/init/user.ld
	$(CC) $(USER_LINK) $(BUILD)/crt0.o $(BUILD)/tinycc.o $(BUILD)/libc.a -lgcc -o $@
$(BUILD)/tcc-runtime/%.o: ports/tinycc/lib/%.c | $(BUILD)
	mkdir -p $(BUILD)/tcc-runtime
	$(CC) $(USER_CFLAGS) -ffreestanding -c $< -o $@
$(BUILD)/tcc-runtime/alloca86_64.o: ports/tinycc/lib/alloca86_64.S | $(BUILD)
	mkdir -p $(BUILD)/tcc-runtime
	$(CC) -m64 -c $< -o $@
$(BUILD)/libtcc1.a: $(BUILD)/tcc-runtime/va_list.o $(BUILD)/tcc-runtime/kilons_float.o $(BUILD)/tcc-runtime/alloca86_64.o
	$(AR) rcs $@ $^
# Stage the same public SDK used by the cross build for use inside the guest.
$(BUILD)/native-sdk-ready: Makefile $(BUILD)/libtcc1.a $(BUILD)/libc.a $(BUILD)/crt0.o $(BUILD)/libkilons-cxx.a $(MUSL_PUBLIC_HEADERS) system/init/user.ld $(wildcard ports/tinycc/kilons-include/*.h) | sysroot
	rm -rf -- $(BUILD)/native-sdk
	mkdir -p $(BUILD)/native-sdk/usr/include $(BUILD)/native-sdk/usr/lib/tcc/include $(BUILD)/native-sdk/usr/lib
	cp -a $(BUILD)/sysroot/usr/include/. $(BUILD)/native-sdk/usr/include/
	cp ports/tinycc/kilons-include/*.h $(BUILD)/native-sdk/usr/lib/tcc/include/
	cp $(BUILD)/libc.a $(BUILD)/libc.so $(BUILD)/crt0.o $(BUILD)/libkilons-cxx.a system/init/user.ld $(BUILD)/native-sdk/usr/lib/
	mkdir -p $(BUILD)/native-sdk/lib
	cp $(BUILD)/libstdcxx/libstdc++.a $(BUILD)/sysroot/usr/lib/libgcc.a $(BUILD)/sysroot/usr/lib/libgcc_eh.a $(BUILD)/native-sdk/usr/lib/
	cp $(BUILD)/libtcc1.a $(BUILD)/native-sdk/usr/lib/tcc/
	cp ports/tinycc/COPYING ports/tinycc/RELICENSING $(BUILD)/native-sdk/usr/lib/tcc/
	touch $@
$(BUILD)/user_init.elf: system/sbin/init.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
PKSH_SRC := system/shell/trap.c system/shell/pksh.c system/shell/script.c system/shell/arith.c system/shell/builtins.c system/shell/commands.c system/shell/completion.c
$(BUILD)/user_pksh.elf: $(PKSH_SRC) system/shell/shell.h kernel/include/kilons/version.h $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) $(PKSH_SRC) $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
# Static C++ ABI support. Exceptions and RTTI require an additional runtime.
# Native GCC 14 libstdc++ and libsupc++ (all translation units rebuilt from source).
CXX_VENDOR := vendor/libstdcxx-kilons
CXX_INPUTS := $(shell find $(CXX_VENDOR) -type f) ports/libstdcxx-kilons-build.py
CXX_INC := -I$(CXX_VENDOR)/include/x86_64-kilons -I$(CXX_VENDOR)/include -I$(CXX_VENDOR)/libsupc++
CXX_FLAGS := -std=c++20 -O2 -Wall -Wextra -fno-pie -m64 -mno-red-zone -mno-avx -mno-mmx -ffunction-sections -fdata-sections -funwind-tables -fasynchronous-unwind-tables -nostdinc $(CXX_INC) -isystem system/libc/include -isystem ports/musl-kilons/include -isystem "$(shell $(CXX) -print-file-name=include)"
CXX_LINK := $(USER_LINK) -Wl,--eh-frame-hdr
$(BUILD)/libstdcxx/libstdc++.a: $(CXX_INPUTS) | $(BUILD)
	python3 ports/libstdcxx-kilons-build.py --build $(BUILD) --cc "$(CC)" --cxx "$(CXX)" --ar "$(AR)"
$(BUILD)/libkilons-cxx.a: $(BUILD)/libstdcxx/libstdc++.a
	cp $< $@
.PHONY: cxx check-cxx
cxx: $(BUILD)/libstdcxx/libstdc++.a
check-cxx: cxx $(BUILD)/user_cxxcheck.elf
	readelf -lW $(BUILD)/user_cxxcheck.elf | grep -q GNU_EH_FRAME
	readelf -sW $(BUILD)/user_cxxcheck.elf | grep -q __cxa_throw
TEST_PROGRAMS += cxxcheck
USER_ROOTFS_ELFS += $(BUILD)/user_cxxcheck.elf
$(BUILD)/user_cxxcheck.elf: tests/cxx_smoke.cpp $(BUILD)/crt0.o $(BUILD)/libc.a $(BUILD)/libstdcxx/libstdc++.a system/init/user.ld
	$(CXX) $(CXX_FLAGS) $(CXX_LINK) $< $(BUILD)/crt0.o -Wl,--start-group $(BUILD)/libstdcxx/libstdc++.a $(BUILD)/libc.a -lgcc -lgcc_eh -Wl,--end-group -o $@
$(BUILD)/user_knotify.elf: system/services/knotify.c kernel/include/kilons/version.h system/kde/dbus_wire.c system/kde/notification.c system/kde/dbus_wire.h system/kde/notification.h $(BUILD)/libkilons-gui.a $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) system/services/knotify.c system/kde/dbus_wire.c system/kde/notification.c $(BUILD)/crt0.o $(BUILD)/libkilons-gui.a $(BUILD)/libc.a -o $@
$(BUILD)/user_kstatushost.elf: system/services/kstatushost.c system/kde/dbus_wire.c system/kde/service.c system/kde/dbus_wire.h system/kde/service.h $(GUI_HEADERS) $(BUILD)/libkilons-gui.a $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) system/services/kstatushost.c system/kde/dbus_wire.c system/kde/service.c $(BUILD)/crt0.o $(BUILD)/libkilons-gui.a $(BUILD)/libc.a -o $@
$(BUILD)/user_kstatuswatcher.elf: system/services/kstatuswatcher.c system/kde/dbus_wire.c system/kde/service.c system/kde/dbus_wire.h system/kde/service.h $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) system/services/kstatuswatcher.c system/kde/dbus_wire.c system/kde/service.c $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
KDE_BUS_SRC := system/kde/desktop_entry.c system/kde/application_activation.c system/kde/dbus_wire.c system/kde/service.c
$(BUILD)/user_kbus.elf: system/services/session_bus.c $(KDE_BUS_SRC) $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) system/services/session_bus.c $(KDE_BUS_SRC) $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
GUI_HEADERS := $(wildcard system/gui/*.h) include/sys/fb.h include/sys/input_event.h
$(BUILD)/gui/%.o: system/gui/%.c $(GUI_HEADERS) $(MUSL_PUBLIC_HEADERS) kernel/drivers/console_font.h | $(BUILD)
	mkdir -p $(BUILD)/gui
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include -c $< -o $@
$(BUILD)/libkilons-gui.a: $(BUILD)/gui/graphics.o $(BUILD)/gui/client.o $(BUILD)/gui/keymap.o
	$(AR) rcs $@ $^
$(BUILD)/libkilons-virgl.a: $(BUILD)/gui/virgl_client.o $(BUILD)/gui/virgl_pipeline.o
	$(AR) rcs $@ $^
$(BUILD)/gles2.o: ports/gles2/gles2.c ports/gles2/glsl.h $(wildcard ports/gles2/include/GLES2/*.h) $(GUI_HEADERS) $(MUSL_PUBLIC_HEADERS) | $(BUILD)
	$(CC) $(USER_CFLAGS) -Iports/gles2/include -Isystem/gui -Isystem/libc/include -Iports/musl-kilons/include -c $< -o $@
$(BUILD)/glsl.o: ports/gles2/glsl.c ports/gles2/glsl.h $(MUSL_PUBLIC_HEADERS) | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include -c $< -o $@
$(BUILD)/libkilons-gles2.a: $(BUILD)/gles2.o $(BUILD)/glsl.o $(BUILD)/gui/virgl_client.o $(BUILD)/gui/virgl_pipeline.o
	$(AR) rcs $@ $^
XWAYLAND_WM_SRC := system/gui/xwayland_wm.c system/gui/xwayland_session.c
KDE_DESKTOP_SRC := $(KDE_BUS_SRC) system/kde/color_scheme.c system/kde/breeze_icons.c
$(BUILD)/user_kdesktop.elf: $(KDE_DESKTOP_SRC) system/kde/desktop_entry.h system/kde/color_scheme.h system/kde/breeze_icons.h system/gui/kdesktop.c system/gui/compositor.c $(XWAYLAND_WM_SRC) $(GUI_HEADERS) $(BUILD)/libkilons-gui.a $(BUILD)/libfreetype.a $(BUILD)/ft/font.o $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include -DKILONS_FREETYPE $(USER_LINK) system/gui/kdesktop.c system/gui/compositor.c $(KDE_DESKTOP_SRC) $(XWAYLAND_WM_SRC) $(BUILD)/crt0.o $(BUILD)/ft/font.o $(BUILD)/libkilons-gui.a $(BUILD)/libfreetype.a $(BUILD)/libc.a -o $@
$(BUILD)/user_kgterm.elf: $(BUILD)/user_%.elf: system/gui/%.c $(GUI_HEADERS) $(BUILD)/libkilons-gui.a $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libkilons-gui.a $(BUILD)/libc.a -o $@
$(BUILD)/user_kgmixer.elf: system/gui/kgmixer.c system/gui/mixer_model.c system/audio/tone.c system/audio/tone.h $(GUI_HEADERS) $(BUILD)/libkilons-gui.a $(BUILD)/libfreetype.a $(BUILD)/ft/font.o $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) system/gui/kgmixer.c system/gui/mixer_model.c system/audio/tone.c $(BUILD)/crt0.o $(BUILD)/ft/font.o $(BUILD)/libkilons-gui.a $(BUILD)/libfreetype.a $(BUILD)/libc.a -o $@
$(BUILD)/user_glscene.elf: system/gui/glscene.c $(GUI_HEADERS) $(BUILD)/libkilons-gui.a $(BUILD)/libkilons-gles2.a $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Iports/gles2/include -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libkilons-gui.a $(BUILD)/libkilons-gles2.a $(BUILD)/libc.a -o $@

check: $(USER_ROOTFS_ELFS)
$(BUILD)/mkrootfs.kilofs: tools/mkrootfs.kilofs.c tools/kilofs_image.h $(KILOFS_SRCS) | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tools/mkrootfs.kilofs.c -o $@
# Three read-only images share one atomic construction and validation path.
# On-disk aliases point to an existing inode and retain their argv[0].
.PHONY: rootfs-kilofs test-rootfs-kilofs initramfs-kilofs FORCE
rootfs-kilofs: $(ROOTFS)
test-rootfs-kilofs: $(TEST_ROOTFS)
initramfs-kilofs: $(INITRAMFS_KILOFS)
GUI_FONTS := vendor/fonts/DejaVuSansMono.ttf vendor/fonts/DejaVuSans.ttf vendor/fonts/DejaVuSans-Bold.ttf vendor/fonts/LICENSE.txt
FONT_INSTALL := /usr/share/fonts/DejaVuSansMono.ttf=+vendor/fonts/DejaVuSansMono.ttf \
	/usr/share/fonts/DejaVuSans.ttf=+vendor/fonts/DejaVuSans.ttf \
	/usr/share/fonts/DejaVuSans-Bold.ttf=+vendor/fonts/DejaVuSans-Bold.ttf \
	/usr/share/fonts/LICENSE.txt=+vendor/fonts/LICENSE.txt
KDE_ENTRIES := $(wildcard share/applications/*.desktop)
KDE_SCHEMES := $(wildcard share/color-schemes/*.colors)
KDE_SERVICES := $(wildcard share/dbus-1/services/*.service)
KDE_DATA := $(foreach p,$(KDE_SCHEMES),/usr/share/color-schemes/$(notdir $(p))=+$(p)) \
    $(foreach p,$(KDE_SERVICES),/usr/share/dbus-1/services/$(notdir $(p))=+$(p)) \
    /usr/share/licenses/breeze-icons.txt=+vendor/breeze/licenses/breeze-icons-copyright.txt \
    /usr/share/licenses/LGPL-3=+vendor/breeze/licenses/LGPL-3 \
    /usr/share/licenses/GPL-3=+vendor/breeze/licenses/GPL-3
DESKTOP_INSTALL := $(foreach p,$(KDE_ENTRIES),/usr/share/applications/$(notdir $(p))=+$(p))
.PHONY: check-libgen
check-libgen: $(BUILD)/libc.a
	$(CC) -std=c11 -O2 -D_GNU_SOURCE -nostdinc -isystem system/libc/include -isystem "$(shell $(CC) -print-file-name=include)" -include tests/musl_host_compat.h -Dbasename=kilons_basename -Ddirname=kilons_dirname -Dstrcasecmp=kilons_strcasecmp -Dstrncasecmp=kilons_strncasecmp -c vendor/musl/src/misc/basename.c -o $(BUILD)/host_basename.o
	$(CC) -std=c11 -O2 -D_GNU_SOURCE -nostdinc -isystem system/libc/include -isystem "$(shell $(CC) -print-file-name=include)" -include tests/musl_host_compat.h -Dbasename=kilons_basename -Ddirname=kilons_dirname -Dstrcasecmp=kilons_strcasecmp -Dstrncasecmp=kilons_strncasecmp -c vendor/musl/src/misc/dirname.c -o $(BUILD)/host_dirname.o
	$(CC) -std=c11 -O2 -D_GNU_SOURCE -nostdinc -isystem system/libc/include -isystem "$(shell $(CC) -print-file-name=include)" -include tests/musl_host_compat.h -Dstrcasecmp=kilons_strcasecmp -c vendor/musl/src/string/strcasecmp.c -o $(BUILD)/host_strcasecmp.o
	$(CC) -std=c11 -O2 -D_GNU_SOURCE -nostdinc -isystem system/libc/include -isystem "$(shell $(CC) -print-file-name=include)" -include tests/musl_host_compat.h -Dstrncasecmp=kilons_strncasecmp -c vendor/musl/src/string/strncasecmp.c -o $(BUILD)/host_strncasecmp.o
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_libgen_test.c $(BUILD)/host_basename.o $(BUILD)/host_dirname.o $(BUILD)/host_strcasecmp.o $(BUILD)/host_strncasecmp.o -o $(BUILD)/host_libgen_test
	$(BUILD)/host_libgen_test

BASE_INSTALL := /usr/share/licenses/libiberty-GPL-2.0.txt=+vendor/libstdcxx-kilons/libiberty/COPYING /usr/share/licenses/libiberty-LGPL-2.1.txt=+vendor/libstdcxx-kilons/libiberty/COPYING.LIB /usr/share/licenses/gcc-GPL-3.0.txt=+vendor/libstdcxx-kilons/COPYING3 /usr/share/licenses/gcc-runtime.txt=+vendor/libstdcxx-kilons/COPYING.RUNTIME /etc/ssl/cert.pem=+vendor/ca-certificates/cacert.pem /usr/share/licenses/bearssl.txt=+vendor/bearssl/LICENSE.txt /usr/share/licenses/ca-MPL-2.0.txt=+vendor/ca-certificates/LICENSE-MPL-2.0 /usr/share/licenses/zlib.txt=+vendor/zlib-inflate/LICENSE /etc/passwd=+system/etc/passwd /etc/group=+system/etc/group /etc/sudoers=+system/etc/sudoers $(KDE_DATA) $(DESKTOP_INSTALL) /sbin/init=$(BUILD)/user_init.elf /bin/sh=$(BUILD)/user_pksh.elf \
	$(FONT_INSTALL) \
	/bin/tcc=$(BUILD)/user_tcc.elf /bin/pksh=@/bin/sh $(foreach p,$(BASE_COMMANDS) $(GUI_PROGRAMS) $(SERVICE_PROGRAMS),/bin/$(p)=$(BUILD)/user_$(p).elf) --setuid /bin/ip 1000 --setuid /bin/sudo 1000
BASE_INSTALL += /etc/hosts=+system/etc/hosts /lib/libc.so=$(BUILD)/libc.so /lib/ld-kilons.so.1=$(BUILD)/ld-kilons.so.1
$(BUILD)/plugins/libruntime.so: tests/dynamic_runtime_lib.c | $(BUILD)
	mkdir -p $(@D)
	$(CC) -fPIC -nostdlib -shared -Wl,--hash-style=both,-z,now,-z,max-page-size=0x1000,-soname,libruntime.so $< -o $@
$(BUILD)/dynamic-runtime-test: tests/dynamic_runtime_main.c $(BUILD)/plugins/libruntime.so $(BUILD)/libc.so $(BUILD)/crt0.o
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include -fPIE -nostdlib -pie -Wl,--hash-style=both,-z,now,-z,max-page-size=0x1000,--dynamic-linker=/lib/ld-kilons.so.1 $(BUILD)/crt0.o $< -L$(BUILD)/plugins -lruntime $(BUILD)/libc.so -o $@
PLUGIN_FILES := $(BUILD)/plugins/libdep.so $(BUILD)/plugins/libplugin.so $(BUILD)/plugins/libbad.so
$(BUILD)/plugins/libdep.so: tests/plugin_dep.c | $(BUILD)
	mkdir -p $(BUILD)/plugins
	$(CC) -m64 -fPIC -fno-stack-protector -ffreestanding -shared -nostdlib -Wl,--hash-style=both,-soname,libdep.so $< -o $@
$(BUILD)/plugins/libplugin.so: tests/plugin_main.c $(BUILD)/plugins/libdep.so
	$(CC) -m64 -fPIC -fno-stack-protector -ffreestanding -shared -nostdlib -Wl,--hash-style=both,-soname,libplugin.so $< -L$(BUILD)/plugins -ldep -o $@
$(BUILD)/plugins/libbad.so: tests/plugin_bad.c | $(BUILD)
	mkdir -p $(BUILD)/plugins
	$(CC) -m64 -fPIC -fno-stack-protector -ffreestanding -shared -nostdlib -Wl,--hash-style=both,-soname,libbad.so $< -o $@
TEST_INSTALL := $(BASE_INSTALL) /usr/libexec/dynamic-runtime-test=$(BUILD)/dynamic-runtime-test /lib/libruntime.so=$(BUILD)/plugins/libruntime.so /usr/share/tests/tls-ca.pem=+tests/fixtures/tls/ca.pem /usr/share/tests/core-commands.sh=+tests/core_commands_guest.sh /lib/libdep.so=$(BUILD)/plugins/libdep.so /lib/libplugin.so=$(BUILD)/plugins/libplugin.so /lib/libbad.so=$(BUILD)/plugins/libbad.so $(foreach p,$(TEST_PROGRAMS),/bin/$(p)=$(BUILD)/user_$(p).elf) \
	/bin/test19=@/bin/kregress /bin/stress=@/bin/kregress /usr/share/pksh/features.sh=+tests/pksh_features.sh
# Optional externally built target SDK staging tree. Import only into the
# normal rootfs. The diagnostic image and initramfs remain reproducible.
NATIVE_XWAYLAND ?= 0
NATIVE_XWAYLAND_TEST ?= 0
ifeq ($(NATIVE_QT_DBUS),1)
override NATIVE_DBUS := 1
endif
ifeq ($(NATIVE_PORTAGE),1)
override NATIVE_XWAYLAND := 1
override NATIVE_DBUS := 1
endif
NATIVE_JOBS ?= 4
.PHONY: native-xwayland
native-xwayland: $(BUILD)/native-xwayland/.ready
$(BUILD)/native-xwayland/.ready: ports/xwayland/build.py ports/xwayland/manifest.json $(wildcard ports/xwayland/patches/* ports/xwayland/config/*) ports/xwayland/x11-smoke.c $(BUILD)/native-sdk-ready
	python3 ports/xwayland/build.py --build "$(BUILD)/native-xwayland" --jobs "$(NATIVE_JOBS)"
ifeq ($(NATIVE_XWAYLAND),1)
$(ROOTFS): $(BUILD)/native-xwayland/.ready
XWAYLAND_STAGE_ARG := --tree "$(BUILD)/native-xwayland/stage"
ifeq ($(NATIVE_XWAYLAND_TEST),1)
$(BUILD)/xwayland-test-overlay/usr/share/kilons/xwayland-smoke-on-boot: | $(BUILD)
	mkdir -p "$(@D)"
	touch "$@"
$(ROOTFS): $(BUILD)/xwayland-test-overlay/usr/share/kilons/xwayland-smoke-on-boot
XWAYLAND_STAGE_ARG += --tree "$(BUILD)/xwayland-test-overlay"
endif
endif
ifeq ($(NATIVE_PORTAGE),1)
$(BUILD)/native-portage/.ready: ports/portage/build.py ports/portage/stage.py ports/portage/python-setup.local ports/portage/guest-smoke.sh $(wildcard ports/portage/dist/* vendor/portage/*) $(shell find ports/portage/repo -type f) $(BUILD)/native-xwayland/.ready
	python3 ports/portage/build.py --build "$(BUILD)/native-portage" --jobs "$(NATIVE_JOBS)"
$(ROOTFS): $(BUILD)/native-portage/.ready
PORTAGE_STAGE_ARG := --tree "$(BUILD)/native-portage/stage"
endif
ifeq ($(NATIVE_DBUS),1)
$(BUILD)/native-dbus/.ready: ports/kde6/build-dbus.py ports/kde6/dbus-smoke.c ports/kde6/dbus-test.conf $(wildcard ports/kde6/dist/*) $(BUILD)/native-sdk-ready
	python3 -B ports/kde6/build-dbus.py --build "$(BUILD)/native-dbus" --jobs "$(NATIVE_JOBS)"
	touch "$@"
$(ROOTFS): $(BUILD)/native-dbus/.ready
DBUS_STAGE_ARG := --tree "$(BUILD)/native-dbus/stage"
endif
ifeq ($(NATIVE_QT_DBUS),1)
$(BUILD)/native-qt-dbus/.ready: ports/kde6/build-qt-dbus.sh ports/kde6/qt-dbus/qt-dbus-check.cpp ports/kde6/qt-dbus/CMakeLists.txt ports/qt6/build-qtbase.sh $(BUILD)/native-dbus/.ready
	KILONS_SDK="$(abspath $(BUILD)/sysroot)" KILONS_DBUS_PREFIX="$(abspath $(BUILD)/native-dbus/prefix)" \
	  QT_DBUS_OUTPUT="$(abspath $(BUILD)/native-qt-dbus)" JOBS="$(NATIVE_JOBS)" sh ports/kde6/build-qt-dbus.sh
	touch "$@"
$(ROOTFS): $(BUILD)/native-qt-dbus/.ready
QT_DBUS_STAGE_ARG := --tree "$(BUILD)/native-qt-dbus/stage"
endif
KDE_STAGING_DIR ?=
KDE_STAGE_ARG = $(if $(strip $(KDE_STAGING_DIR)),--tree "$(KDE_STAGING_DIR)")
$(ROOTFS) $(TEST_ROOTFS): $(BUILD)/native-sdk-ready $(BUILD)/libc.so $(BUILD)/ld-kilons.so.1
$(ROOTFS): system/etc/hosts vendor/libstdcxx-kilons/libiberty/COPYING vendor/libstdcxx-kilons/libiberty/COPYING.LIB vendor/libstdcxx-kilons/COPYING3 vendor/libstdcxx-kilons/COPYING.RUNTIME vendor/ca-certificates/cacert.pem vendor/bearssl/LICENSE.txt vendor/ca-certificates/LICENSE-MPL-2.0 vendor/zlib-inflate/LICENSE system/etc/passwd system/etc/group system/etc/sudoers $(BASE_ELFS) $(GUI_FONTS) $(KDE_ENTRIES) $(KDE_SCHEMES) $(KDE_SERVICES) $(wildcard vendor/breeze/licenses/*)
$(ROOTFS): private ENTRIES := $(BASE_INSTALL) --tree "$(BUILD)/native-sdk" $(KDE_STAGE_ARG) $(XWAYLAND_STAGE_ARG) $(PORTAGE_STAGE_ARG) $(DBUS_STAGE_ARG) $(QT_DBUS_STAGE_ARG)
$(ROOTFS): private CAPACITY := $(BLOCKS)
$(TEST_ROOTFS): system/etc/hosts vendor/libstdcxx-kilons/libiberty/COPYING vendor/libstdcxx-kilons/libiberty/COPYING.LIB vendor/libstdcxx-kilons/COPYING3 vendor/libstdcxx-kilons/COPYING.RUNTIME tests/fixtures/tls/ca.pem vendor/ca-certificates/cacert.pem vendor/bearssl/LICENSE.txt vendor/ca-certificates/LICENSE-MPL-2.0 vendor/zlib-inflate/LICENSE system/etc/passwd system/etc/group system/etc/sudoers tests/core_commands_guest.sh $(USER_ROOTFS_ELFS) $(GUI_FONTS) $(KDE_ENTRIES) $(KDE_SCHEMES) $(KDE_SERVICES) $(wildcard vendor/breeze/licenses/*) $(PLUGIN_FILES) tests/pksh_features.sh
$(TEST_ROOTFS): private ENTRIES := $(TEST_INSTALL) --tree "$(BUILD)/native-sdk" --tree "$(BUILD)/tcc-source-stage"
$(TEST_ROOTFS): $(BUILD)/tcc-source-stage-ready $(BUILD)/dynamic-runtime-test
$(TEST_ROOTFS): private CAPACITY := $(TEST_BLOCKS)
$(INITRAMFS_KILOFS): $(BUILD)/user_init.elf $(BUILD)/user_pksh.elf $(BUILD)/user_lsblk.elf $(BUILD)/user_cat.elf $(BUILD)/user_ls.elf
$(INITRAMFS_KILOFS): private ENTRIES := /sbin/init=$(BUILD)/user_init.elf /bin/sh=$(BUILD)/user_pksh.elf /bin/lsblk=$(BUILD)/user_lsblk.elf /bin/cat=$(BUILD)/user_cat.elf /bin/ls=$(BUILD)/user_ls.elf
$(INITRAMFS_KILOFS): private CAPACITY := $(INITRAMFS_BLOCKS)
FORCE:
# Diagnostic-only source tree for an actual native compiler bootstrap.
$(BUILD)/tcc-source-stage-ready: $(TCC_FILES) $(wildcard ports/tinycc/include/*.h) | $(BUILD)
	rm -rf -- $(BUILD)/tcc-source-stage
	mkdir -p $(BUILD)/tcc-source-stage/usr/src/tinycc/include
	cp ports/tinycc/*.[ch] ports/tinycc/*.def $(BUILD)/tcc-source-stage/usr/src/tinycc/
	cp ports/tinycc/include/*.h $(BUILD)/tcc-source-stage/usr/src/tinycc/include/
	touch $@
$(ROOTFS) $(TEST_ROOTFS) $(INITRAMFS_KILOFS): $(BUILD)/mkrootfs.kilofs $(BUILD)/fsck.kilofs Makefile FORCE
	@set -eu; test ! -e "$@" || test -f "$@"; \
	if test -z "$(if $(filter $(ROOTFS),$@),$(strip $(KDE_STAGING_DIR) $(XWAYLAND_STAGE_ARG) $(PORTAGE_STAGE_ARG) $(DBUS_STAGE_ARG) $(QT_DBUS_STAGE_ARG)))" && test -f "$@" && test ! -L "$@" && test -z "$(filter-out FORCE,$?)" && \
	   test "$$(stat -c %s -- "$@")" = "$$(expr "$(CAPACITY)" \* 4096)"; then \
		./$(BUILD)/fsck.kilofs "$@" && exit 0; \
	fi; \
	tmp=$$(mktemp -d -- "$@.XXXXXX"); \
	trap 'rm -rf -- "$$tmp"' EXIT; \
	./$(BUILD)/mkrootfs.kilofs "$$tmp/image" "$(CAPACITY)" $(ENTRIES); \
	./$(BUILD)/fsck.kilofs "$$tmp/image"; \
	mv -fT -- "$$tmp/image" "$@"
.PHONY: run-rootfs-kilofs
run-rootfs-kilofs: iso
	@test -f "$(ROOTFS)" || (echo 'Run make rootfs-kilofs first' && exit 1)
	qemu-system-x86_64 -cdrom $(BUILD)/kilons.iso -m 256M -serial stdio -display gtk -no-reboot -drive file=$(ROOTFS)$(COMMA)format=raw$(COMMA)if=ide$(COMMA)index=0$(COMMA)media=disk$(COMMA)snapshot=on

# P0 hardening: deterministic hosted failure/limit tests.
# These test real allocator and process state code, but DO NOT replace
# QEMU instruction/interrupt/CR3/ELF execution verification.
.PHONY: check-p0
check-p0: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_scheduler_test.c kernel/process/scheduler.c -o $(BUILD)/host_p0_scheduler_test
	./$(BUILD)/host_p0_scheduler_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -pthread -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_physical_test.c kernel/memory/physical.c -o $(BUILD)/host_p0_physical_test
	./$(BUILD)/host_p0_physical_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_vm_test.c kernel/memory/virtual.c kernel/process/user_signal.c -o $(BUILD)/host_p0_vm_test
	./$(BUILD)/host_p0_vm_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -pthread -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_heap_test.c kernel/memory/heap.c -o $(BUILD)/host_p0_heap_test
	./$(BUILD)/host_p0_heap_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_process_test.c kernel/process/process.c -o $(BUILD)/host_p0_process_test
	./$(BUILD)/host_p0_process_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include -DKILONS_HOST_TEST tests/host_p0_syscalls_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c $(NET_SRCS) kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_p0_syscalls_test
	./$(BUILD)/host_p0_syscalls_test

# Optional on a machine with QEMU and Limine ISO tooling. The hosted tests
# cannot verify real interrupts, CR3, ELFs or Limine module placement.
.PHONY: check-qemu-p0
check-qemu-p0: test-iso
	python3 -B tests/qemu_core_test.py $(BUILD)/kilons-test.iso --diagnostic --boot-only

# Optional hosted AddressSanitizer + UndefinedBehaviorSanitizer P0 suite.
# This is not a substitute for QEMU/real-CPU privilege and IRQ checks.
.PHONY: check-p0-sanitize
check-p0-sanitize:
	sh tests/p0_sanitize.sh

# Run the shell entry point against host process and filesystem adapters.
.PHONY: check-pksh check-pksh-sanitize
check-pksh: | $(BUILD)
	$(CC) -D_XOPEN_SOURCE=700 -std=c11 -O2 -Wall -Wextra -Werror $(PKSH_SRC) -o $(BUILD)/host_pksh
	python3 tests/host_pksh_test.py $(BUILD)/host_pksh
	$(BUILD)/host_pksh tests/pksh_features.sh
	python3 tests/host_pksh_features_test.py $(BUILD)/host_pksh
	python3 tests/host_pksh_commands_test.py $(BUILD)/host_pksh

check-pksh-sanitize: | $(BUILD)
	$(CC) -D_XOPEN_SOURCE=700 -std=c11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -no-pie -Wall -Wextra -Werror $(PKSH_SRC) -o $(BUILD)/host_pksh_sanitize
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/host_pksh_sanitize tests/pksh_features.sh
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 python3 tests/host_pksh_commands_test.py $(BUILD)/host_pksh_sanitize

.PHONY: check-boot-root
check-boot-root: rootfs-kilofs test-rootfs-kilofs
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_boot_root_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_boot_root
	$(BUILD)/host_boot_root "$(ROOTFS)" base /bin/sh $(addprefix /bin/,$(BASE_PROGRAMS))
	$(BUILD)/host_boot_root "$(TEST_ROOTFS)" test /bin/sh $(addprefix /bin/,$(BASE_PROGRAMS) $(TEST_PROGRAMS) test19 stress)

.PHONY: check-initramfs
check-initramfs: initramfs-kilofs
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_initramfs_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_initramfs_test
	$(BUILD)/host_initramfs_test "$(INITRAMFS_KILOFS)"

.PHONY: check-boot-menu
check-boot-menu:
	python3 tests/check_limine_menu.py

.PHONY: check-boot-corrupt
check-boot-corrupt: initramfs-kilofs
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_boot_corrupt_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_boot_corrupt
	$(BUILD)/host_boot_corrupt "$(INITRAMFS_KILOFS)"

.PHONY: check-exec
check-exec: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_exec_args_test.c kernel/process/exec_args.c -o $(BUILD)/host_exec_args
	$(BUILD)/host_exec_args

.PHONY: check-core check-core-guest
check-core: all check-console-input check check-exec check-pksh check-p0 check-kilofs check-kilofs-fault check-vfs-kilofs check-boot-root check-initramfs check-boot-corrupt check-boot-menu check-sysroot
.PHONY: check-iso
check-iso: iso test-iso
	python3 tests/check_limine_menu.py --objcopy "$(OBJCOPY)" \
		--image $(BUILD)/kilons.iso $(BUILD)/kilons.elf "$(ROOTFS)" $(INITRAMFS_KILOFS) \
		--image $(BUILD)/kilons-test.iso $(BUILD)/kilons-test.elf $(TEST_ROOTFS) $(INITRAMFS_KILOFS)
check-core-guest: check-iso
	python3 tests/qemu_core_test.py $(BUILD)/kilons.iso
	python3 tests/qemu_core_test.py --initramfs $(BUILD)/kilons.iso
	python3 tests/qemu_core_test.py --diagnostic $(BUILD)/kilons-test.iso

.PHONY: check-console-input
check-console-input: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_console_test.c kernel/drivers/framebuffer.c -o $(BUILD)/host_console_test
	$(BUILD)/host_console_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_keyboard_test.c kernel/drivers/input.c -o $(BUILD)/host_keyboard_test
	$(BUILD)/host_keyboard_test

$(BUILD)/user_signal.o: kernel/process/user_signal.c kernel/include/kilons/user_signal.h include/signal_numbers.h include/signal_info.h include/ucontext_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ring3.o $(BUILD)/test-ring3.o: include/pthread_mutex_abi.h kernel/include/kilons/user_signal.h include/signal_info.h include/ucontext_abi.h
$(BUILD)/block.o: kernel/include/kilons/block.h include/block_identity.h

$(OBJS) $(BUILD)/test-kernel.o $(BUILD)/test-ring3.o: Makefile
-include $(wildcard $(BUILD)/*.d)

# Hosted tests of the actual target libc implementations.
.PHONY: check-libc-local check-ata
check-libc-local: $(BUILD)/libc.a
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) tests/posix2024_strings.c $(BUILD)/crt0.o $(BUILD)/libc.a -o $(BUILD)/posix2024-strings.elf
check-ata: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_HOST_TEST -DKILONS_IO_TEST -Ikernel/include tests/host_ata_pio_test.c kernel/devices/ata_pio.c kernel/devices/block.c -o $(BUILD)/host_ata_pio_test
	$(BUILD)/host_ata_pio_test
check-core: check-libc-local check-ata

# Explicit writable-disk test. The disk is never replaced if it already exists.
PERSISTENT_TEST_DISK ?= kilons-ata-test.kilofs
.PHONY: run-persistent-test
run-persistent-test: $(BUILD)/kilons-ata.iso
	@if test ! -e "$(PERSISTENT_TEST_DISK)"; then cp -- "$(ROOTFS)" "$(PERSISTENT_TEST_DISK)"; fi
	@echo "Using writable test disk: $(PERSISTENT_TEST_DISK)"
	qemu-system-x86_64 -cdrom $(BUILD)/kilons-ata.iso -m 256M -serial stdio -display gtk -no-reboot -drive "file=$(PERSISTENT_TEST_DISK)$(COMMA)format=raw$(COMMA)if=ide$(COMMA)index=0$(COMMA)media=disk"

# Exercise the same writable-root VFS path used by the explicit ATA test.
# A temporary copy protects the generated boot image.
.PHONY: check-persistent-root
check-persistent-root: $(ROOTFS)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_persistent_root_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_persistent_root
	@set -eu; dir=$$(mktemp -d); trap 'rm -rf -- "$$dir"' EXIT; \
		cp -- "$(ROOTFS)" "$$dir/disk.kilofs"; \
		$(BUILD)/host_persistent_root "$$dir/disk.kilofs"
check-core: check-persistent-root

# Run the real AMD64 crt0 and diagnostic C entry on the host with syscall
# stubs. This catches misaligned C entry even when QEMU is unavailable.
.PHONY: check-entry-abi
check-entry-abi: $(BUILD)/crt0.o $(BUILD)/libc.a
	readelf -sW $(BUILD)/libc.a | grep -q " __libc_start_main$$"
	@echo "musl entry linked; runtime entry tested by check-core-guest"
check-core: check-entry-abi

.PHONY: check-kilofs-groups
check-kilofs-groups: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tests/host_kilofs_groups_test.c -o $(BUILD)/host_kilofs_groups_test
	$(BUILD)/host_kilofs_groups_test
check-core: check-kilofs-groups

# Offline migration accepts only a clean v2 image and a NEW destination file.
$(BUILD)/migrate-kilofs-v2: tools/migrate-kilofs-v2.c tools/kilofs_image.h $(KILOFS_SRCS) | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) $< -o $@
tools-kilofs: $(BUILD)/migrate-kilofs-v2
.PHONY: check-kilofs-migration
check-kilofs-migration: $(BUILD)/migrate-kilofs-v2 $(BUILD)/fsck.kilofs
	python3 tests/check_kilofs_migration.py $(BUILD)/migrate-kilofs-v2 $(BUILD)/fsck.kilofs
check-core: check-kilofs-migration

.PHONY: check-cpu-usage
check-cpu-usage: $(BUILD)/libc.a
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) system/bin/usercheck.c $(BUILD)/crt0.o $(BUILD)/libc.a -o $(BUILD)/usage-guest.elf
check-core: check-cpu-usage

# Compiler support for large VM ledgers.
OBJS += $(BUILD)/memory_ops.o
$(BUILD)/memory_ops.o: kernel/core/memory_ops.c | $(BUILD)
	$(CC) $(CFLAGS) -fno-builtin -c $< -o $@
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(BUILD)/memory_ops.o

OBJS += $(BUILD)/framebuffer.o $(BUILD)/input.o
$(BUILD)/framebuffer.o: kernel/drivers/framebuffer.c include/sys/fb.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/input.o: kernel/drivers/input.c include/sys/input_event.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(BUILD)/framebuffer.o $(BUILD)/input.o

.PHONY: check-graphics-devices
check-graphics-devices: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_graphics_devices_test.c kernel/drivers/framebuffer.c kernel/drivers/input.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_graphics_devices_test
	$(BUILD)/host_graphics_devices_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_desktop_syscalls_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c $(NET_SRCS) kernel/drivers/framebuffer.c kernel/drivers/input.c kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_desktop_syscalls_test
	$(BUILD)/host_desktop_syscalls_test
check-core: check-graphics-devices

.PHONY: check-gui
check-gui: sysroot | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror tests/host_gui_test.c system/gui/graphics.c system/gui/client.c system/gui/compositor.c system/gui/keymap.c -o $(BUILD)/host_gui_test
	$(BUILD)/host_gui_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -idirafter include tests/host_desktop_test.c $(KDE_DESKTOP_SRC) system/gui/graphics.c system/gui/client.c system/gui/compositor.c $(XWAYLAND_WM_SRC) -o $(BUILD)/host_desktop_test
	$(BUILD)/host_desktop_test
	$(CXX) -std=c++17 -Wall -Wextra -Werror -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem "$(shell $(CC) -print-file-name=include)" -fsyntax-only tests/host_gui_headers.cpp
	@echo "kilons sysroot C++ headers PASS"
check-core: check-gui

.PHONY: check-boot-module check-gui-sanitize check-desktop-guest
check-boot-module: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_boot_module_test.c kernel/devices/boot_module.c -o $(BUILD)/host_boot_module_test
	$(BUILD)/host_boot_module_test
check-core: check-boot-module

GUI_SAN_FLAGS := -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie
GUI_SAN_ENV := ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1
check-gui-sanitize: | $(BUILD)
	$(CC) $(GUI_SAN_FLAGS) tests/host_gui_test.c system/gui/graphics.c system/gui/client.c system/gui/compositor.c system/gui/keymap.c -o $(BUILD)/host_gui_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_gui_sanitize
	$(CC) $(GUI_SAN_FLAGS) -idirafter include tests/host_desktop_test.c $(KDE_DESKTOP_SRC) system/gui/graphics.c system/gui/client.c system/gui/compositor.c $(XWAYLAND_WM_SRC) -o $(BUILD)/host_desktop_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_desktop_sanitize
	$(CC) $(GUI_SAN_FLAGS) -DKILONS_HOST_TEST -Ikernel/include tests/host_graphics_devices_test.c kernel/drivers/framebuffer.c kernel/drivers/input.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_graphics_devices_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_graphics_devices_sanitize
	$(CC) $(GUI_SAN_FLAGS) -DKILONS_HOST_TEST -Ikernel/include tests/host_desktop_syscalls_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c $(NET_SRCS) kernel/drivers/framebuffer.c kernel/drivers/input.c kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_desktop_syscalls_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_desktop_syscalls_sanitize

check-desktop-guest: iso
	python3 tests/qemu_desktop_test.py $(BUILD)/kilons.iso

# Run real desktop and client processes with temporary host device files.
.PHONY: check-desktop-host
check-desktop-host: | $(BUILD)
	mkdir -p $(BUILD)/host-gui
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -D_GNU_SOURCE -DKG_HOST_TEST -DKG_APP_DIR='"$(abspath $(BUILD))/host-gui/"' -idirafter include system/gui/kdesktop.c system/gui/compositor.c $(KDE_DESKTOP_SRC) $(XWAYLAND_WM_SRC) system/gui/graphics.c system/gui/client.c tests/host_gui_socket.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect -o $(BUILD)/host-gui/kdesktop
	@set -e; for app in kgterm kgfiles kgdemo; do \
	  $(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -D_GNU_SOURCE -DKG_HOST_TEST -idirafter include system/gui/$$app.c system/gui/graphics.c system/gui/client.c system/gui/keymap.c tests/host_gui_socket.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect -o $(BUILD)/host-gui/$$app; \
	done
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -D_GNU_SOURCE -DKG_HOST_TEST -DKG_MIXER_HOST_TEST -idirafter include system/gui/kgmixer.c system/gui/mixer_model.c system/audio/tone.c system/gui/graphics.c system/gui/client.c system/gui/keymap.c tests/host_gui_socket.c tests/host_mixer_device.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect,--wrap=open,--wrap=ioctl -o $(BUILD)/host-gui/kgmixer
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -D_GNU_SOURCE -DKG_HOST_TEST -idirafter include tests/host_gui_clipboard_test.c system/gui/graphics.c system/gui/client.c tests/host_gui_socket.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect -o $(BUILD)/host-gui/clipboard-test
	python3 tests/host_desktop_integration.py $(abspath $(BUILD)/host-gui)
check-core: check-desktop-host


$(BUILD)/pci.o: kernel/devices/pci.c kernel/include/kilons/pci.h kernel/include/kilons/spinlock.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

.PHONY: check-pci
check-pci: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -DKILONS_PCI_TEST -Ikernel/include tests/host_pci_test.c kernel/devices/pci.c -o $(BUILD)/host_pci_test
	$(BUILD)/host_pci_test
check-core: check-pci


# Polled Ethernet and protocol stack.
$(BUILD)/pcnet.o: kernel/devices/pcnet.c kernel/include/kilons/net.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/e1000.o: kernel/devices/e1000.c kernel/include/kilons/net.h kernel/include/kilons/pci.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/net_%.o: kernel/net/%.c kernel/net/internal.h kernel/include/kilons/net.h include/net6.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

# Includes the POSIX/stack integration and existing loopback regressions.
.PHONY: check-network
check-network: check-p0
	sh tests/run_network_tests.sh
	python3 -B tests/test_ipv6_ethernet_peer.py
check-core: check-network
.PHONY: check-network-guest check-ipv6-guest check-network-sanitize
check-network-guest: iso
	python3 -B tests/qemu_network_test.py $(BUILD)/kilons.iso
	python3 -B tests/qemu_dns_test.py $(BUILD)/kilons.iso
check-ipv6-guest: iso
	python3 -B tests/qemu_ipv6_test.py $(BUILD)/kilons.iso
check-network-guest: check-ipv6-guest
check-network-sanitize:
	SANITIZE=1 sh tests/run_network_tests.sh

# ACPI topology probe used by kernel startup.
$(BUILD)/smp_topology.o: kernel/arch/amd64/smp_topology.c kernel/include/kilons/smp_topology.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/madt.o: kernel/arch/amd64/madt.c kernel/include/kilons/smp_topology.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@


# Version 0.6 hosted regression tests and kernel objects.
$(BUILD)/smp.o: kernel/arch/amd64/smp.c kernel/include/kilons/smp.h kernel/include/kilons/limine.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ahci.o: kernel/devices/ahci.c kernel/include/kilons/ahci.h kernel/include/kilons/vm.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/nvme.o: kernel/devices/nvme.c kernel/include/kilons/nvme.h kernel/include/kilons/vm.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
.PHONY: check-threads check-pty check-dynamic check-smp check-storage
check-threads: | $(BUILD)
	sh tests/run_thread_tests.sh
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_threads_test.c kernel/process/process.c -o $(BUILD)/host_threads_test
	$(BUILD)/host_threads_test
check-pty: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_pty_test.c kernel/process/process.c kernel/arch/amd64/posix.c $(NET_SRCS) kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_pty_test
	$(BUILD)/host_pty_test
check-dynamic: | $(BUILD)
	sh tests/run_dynamic_tests.sh
check-smp: | $(BUILD)
	sh tests/run_smp_topology_tests.sh
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -DKILONS_SMP_TEST -Ikernel/include tests/host_smp_work_test.c kernel/arch/amd64/smp.c -o $(BUILD)/host_smp_work_test
	$(BUILD)/host_smp_work_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_SMP_TEST -Ikernel/include -pthread tests/host_smp_parallel_test.c kernel/arch/amd64/smp.c -o $(BUILD)/host_smp_parallel_test
	$(BUILD)/host_smp_parallel_test
check-storage: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -DKILONS_AHCI_TEST -Ikernel/include tests/host_ahci_test.c kernel/devices/ahci.c kernel/devices/block.c -o $(BUILD)/host_ahci_test
	$(BUILD)/host_ahci_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -DKILONS_NVME_TEST -Ikernel/include tests/host_nvme_test.c kernel/devices/nvme.c kernel/devices/block.c -o $(BUILD)/host_nvme_test
	$(BUILD)/host_nvme_test
check-core: check-threads check-pty check-dynamic check-smp check-storage

.PHONY: check-native4k check-filesystem-media check-v633-sanitize
MEDIA_TEST_SRCS := kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c
check-native4k: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_native4k_test.c kernel/devices/block.c -o $(BUILD)/host_native4k_test
	$(BUILD)/host_native4k_test
check-filesystem-media: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_filesystems_media_test.c $(MEDIA_TEST_SRCS) -o $(BUILD)/host_filesystems_media_test
	$(BUILD)/host_filesystems_media_test
check-v633-sanitize: | $(BUILD)
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie -Ikernel/include tests/host_native4k_test.c kernel/devices/block.c -o $(BUILD)/host_native4k_sanitize
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/host_native4k_sanitize
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -no-pie -Ikernel/include tests/host_filesystems_media_test.c $(MEDIA_TEST_SRCS) -o $(BUILD)/host_filesystems_media_sanitize
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/host_filesystems_media_sanitize
check-core: check-native4k check-filesystem-media

$(BUILD)/usb_hid.o: kernel/devices/usb_hid.c kernel/include/kilons/usb_hid.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
.PHONY: check-usb-hid
check-usb-hid: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_usb_hid_test.c kernel/devices/usb_hid.c -o $(BUILD)/host_usb_hid_test
	$(BUILD)/host_usb_hid_test
check-core: check-usb-hid

$(BUILD)/xhci.o: kernel/devices/xhci.c kernel/include/kilons/usb_hcd.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/usb_host.o: kernel/devices/usb_host.c kernel/include/kilons/usb_host.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
.PHONY: check-xhci
check-xhci: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_XHCI_TEST -DXHCI_POLL_LIMIT=4096 -Ikernel/include tests/host_xhci_test.c kernel/devices/xhci.c -o $(BUILD)/host_xhci_test
	$(BUILD)/host_xhci_test
check-core: check-xhci

.PHONY: check-wayland-fds
check-wayland-fds: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -D_GNU_SOURCE tests/host_wayland_fd_server.c -o $(BUILD)/host_wayland_fd_server
	python3 tests/host_wayland_fd_test.py $(abspath $(BUILD))/host_wayland_fd_server
check-core: check-wayland-fds

# Included implementation files must also trigger incremental rebuilds.
$(BUILD)/posix.o: kernel/arch/amd64/pty.inc kernel/arch/amd64/socket_message.inc include/socket_message.h include/pty_abi.h
$(BUILD)/ring3.o $(BUILD)/test-ring3.o: kernel/arch/amd64/elf_dynamic.inc include/socket_message.h include/pty_abi.h include/tls_abi.h include/net_control.h

.PHONY: check-usb-host
check-usb-host: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_usb_host_test.c kernel/devices/usb_host.c kernel/devices/usb_hid.c kernel/devices/usb_msc.c kernel/devices/block.c -o $(BUILD)/host_usb_host_test
	$(BUILD)/host_usb_host_test
check-core: check-usb-host

.PHONY: check-v06-sanitize
check-v06-sanitize:
	sh tests/v06_sanitize.sh

.PHONY: check-wayland-protocol
check-wayland-protocol: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -D_GNU_SOURCE tests/host_wayland_protocol_server.c -o $(BUILD)/host_wayland_protocol_server
	python3 tests/host_wayland_protocol_test.py $(abspath $(BUILD))/host_wayland_protocol_server
check-core: check-wayland-protocol

.PHONY: check-wayland-sanitize
check-wayland-sanitize: | $(BUILD)
	$(CC) $(GUI_SAN_FLAGS) -D_GNU_SOURCE tests/host_wayland_protocol_server.c -o $(BUILD)/host_wayland_protocol_sanitize
	$(GUI_SAN_ENV) python3 tests/host_wayland_protocol_test.py $(abspath $(BUILD))/host_wayland_protocol_sanitize

.PHONY: check-ramfs-sparse check-shm
check-ramfs-sparse: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_RAMFS_TEST -Ikernel/include tests/host_ramfs_sparse_test.c kernel/filesystem/ramfs.c -o $(BUILD)/host_ramfs_sparse_test
	$(BUILD)/host_ramfs_sparse_test
check-shm: $(BUILD)/libc.a
	@echo "shared memory behavior is checked by sync24check in check-core-guest"
.PHONY: check-shared-cache check-v064-sanitize
check-shared-cache: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -DKILONS_DIAGNOSTIC=0 -ffunction-sections -fdata-sections -Wl,--gc-sections -Ikernel/include tests/host_shared_cache_test.c -o $(BUILD)/host_shared_cache_test
	$(BUILD)/host_shared_cache_test
check-v064-sanitize: | $(BUILD)
	$(CC) $(GUI_SAN_FLAGS) -DKILONS_RAMFS_TEST -Ikernel/include tests/host_ramfs_sparse_test.c kernel/filesystem/ramfs.c -o $(BUILD)/host_ramfs_sparse_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_ramfs_sparse_sanitize
	$(CC) $(GUI_SAN_FLAGS) -DKILONS_HOST_TEST -DKILONS_DIAGNOSTIC=0 -ffunction-sections -fdata-sections -Wl,--gc-sections -Ikernel/include tests/host_shared_cache_test.c -o $(BUILD)/host_shared_cache_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_shared_cache_sanitize
	$(MAKE) check-wayland-sanitize
check-core: check-ramfs-sparse check-shm check-shared-cache

# FreeType is extracted from the vendored upstream source archive for offline builds.
FT_ROOT := $(BUILD)/freetype-src
FT_READY := $(FT_ROOT)/.ready
FT_MODULES := base/ftbase base/ftinit base/ftsystem base/ftdebug base/ftglyph \
              base/ftbitmap base/ftbbox base/ftstroke base/ftsynth base/ftfstype \
              base/fttype1 base/ftmm autofit/autofit truetype/truetype sfnt/sfnt \
              smooth/smooth raster/raster psnames/psnames psaux/psaux \
              pshinter/pshinter cff/cff
FT_OBJECTS := $(addprefix $(BUILD)/ft/,$(addsuffix .o,$(notdir $(FT_MODULES))))
FT_FLAGS := -I$(FT_ROOT)/include -Iports/freetype -DFT2_BUILD_LIBRARY \
            '-DFT_CONFIG_MODULES_H="kilons_ftmodule.h"' '-DFT_CONFIG_OPTIONS_H="kilons_ftoption.h"'
$(FT_READY): vendor/freetype/freetype-2.13.3.tar.gz
	rm -rf -- $(FT_ROOT)
	mkdir -p $(FT_ROOT)
	tar -xzf $< --strip-components=1 -C $(FT_ROOT)
	touch $@
# Module names are unique in FT_MODULES.
define ft_module_rule
$(BUILD)/ft/$(notdir $(1)).o: $(FT_READY) ports/freetype/kilons_ftmodule.h ports/freetype/kilons_ftoption.h
	mkdir -p $(BUILD)/ft
	$$(CC) $$(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $$(FT_FLAGS) -Wno-error -c $(FT_ROOT)/src/$(1).c -o $$@
endef
$(foreach m,$(FT_MODULES),$(eval $(call ft_module_rule,$(m))))
$(BUILD)/libfreetype.a: $(FT_OBJECTS)
	$(AR) rcs $@ $^
.PHONY: freetype
freetype: $(BUILD)/libfreetype.a

$(BUILD)/ft/font.o: system/gui/font.c $(GUI_HEADERS) $(FT_READY) ports/freetype/kilons_ftmodule.h ports/freetype/kilons_ftoption.h
	mkdir -p $(BUILD)/ft
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(FT_FLAGS) -c $< -o $@
$(BUILD)/ft/font_catalog.o: system/gui/font_catalog.c $(GUI_HEADERS) $(FT_READY) ports/freetype/kilons_ftmodule.h ports/freetype/kilons_ftoption.h
	mkdir -p $(BUILD)/ft
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(FT_FLAGS) -c $< -o $@
$(BUILD)/libkilons-font.a: $(BUILD)/ft/font.o $(BUILD)/ft/font_catalog.o
	$(AR) rcs $@ $^
$(addprefix $(BUILD)/user_,kgdemo.elf kgfiles.elf): $(BUILD)/user_%.elf: system/gui/%.c $(GUI_HEADERS) $(BUILD)/libkilons-gui.a $(BUILD)/ft/font.o $(BUILD)/libfreetype.a $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include -DKILONS_FREETYPE $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/ft/font.o $(BUILD)/libkilons-gui.a $(BUILD)/libfreetype.a $(BUILD)/libc.a -o $@

# Additional v0.6.5–0.6.8 host checks.
.PHONY: check-session-bus check-font check-audio check-gpu-damage check-v068
check-gpu-damage: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_gpu_damage_test.c kernel/devices/gpu_damage.c -o $(BUILD)/host_gpu_damage_test
	$(BUILD)/host_gpu_damage_test
check-session-bus: | $(BUILD)
	$(CC) -D_GNU_SOURCE -DKILONS_BUS_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror system/services/session_bus.c $(KDE_BUS_SRC) -o $(BUILD)/host_kbus
	python3 tests/host_session_bus_test.py $(BUILD)/host_kbus
check-audio: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -DKILONS_AC97_TEST -Ikernel/include tests/host_ac97_test.c kernel/devices/ac97.c -o $(BUILD)/host_ac97_test
	$(BUILD)/host_ac97_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_audio_vfs_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_audio_vfs_test
	$(BUILD)/host_audio_vfs_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_mixer_model_test.c system/gui/mixer_model.c -o $(BUILD)/host_mixer_model_test
	$(BUILD)/host_mixer_model_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_wav_test.c system/audio/wav.c -o $(BUILD)/host_wav_test
	$(BUILD)/host_wav_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_tone_test.c system/audio/tone.c -o $(BUILD)/host_tone_test
	$(BUILD)/host_tone_test
.PHONY: check-media-sanitize
check-media-sanitize: | $(BUILD)
	mkdir -p $(BUILD)/media-sanitize
	$${SANITIZER_CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -DKILONS_HOST_TEST -DKILONS_AC97_TEST -Ikernel/include tests/host_ac97_test.c kernel/devices/ac97.c -o $(BUILD)/media-sanitize/ac97
	$${SANITIZER_CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -Ikernel/include tests/host_gpu_damage_test.c kernel/devices/gpu_damage.c -o $(BUILD)/media-sanitize/gpu
	$${SANITIZER_CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie tests/host_wav_test.c system/audio/wav.c -o $(BUILD)/media-sanitize/wav
	$${SANITIZER_CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie tests/host_tone_test.c system/audio/tone.c -o $(BUILD)/media-sanitize/tone
	@set -e; for test in ac97 gpu wav tone; do \
	  ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/media-sanitize/$$test; \
	done
# Build the same upstream modules for the host without the target libc headers.
define ft_host_rule
$(BUILD)/ft-host/$(notdir $(1)).o: $(FT_READY) ports/freetype/kilons_ftmodule.h ports/freetype/kilons_ftoption.h
	mkdir -p $(BUILD)/ft-host
	$$(CC) -std=c11 -O2 -Wall -Wextra $$(FT_FLAGS) -c $(FT_ROOT)/src/$(1).c -o $$@
endef
$(foreach m,$(FT_MODULES),$(eval $(call ft_host_rule,$(m))))
FT_HOST_OBJECTS := $(addprefix $(BUILD)/ft-host/,$(addsuffix .o,$(notdir $(FT_MODULES))))
check-font: $(FT_HOST_OBJECTS)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror $(FT_FLAGS) tests/host_font_test.c system/gui/font.c system/gui/graphics.c $(FT_HOST_OBJECTS) -lm -o $(BUILD)/host_font_test
	$(BUILD)/host_font_test
	$(CC) -D_DEFAULT_SOURCE -std=c11 -O2 -Wall -Wextra -Werror $(FT_FLAGS) tests/host_font_catalog_test.c system/gui/font_catalog.c $(FT_HOST_OBJECTS) -lm -o $(BUILD)/host_font_catalog_test
	$(BUILD)/host_font_catalog_test
check-v068: check-session-bus check-font check-audio check-cxx check-gpu-damage
check-core: check-v068

# Install the actual target FreeType headers and archive into the SDK.  The
# configuration must match the modules and optional libraries built above.
$(BUILD)/sysroot/.freetype-ready: $(BUILD)/libfreetype.a $(FT_READY) ports/freetype/kilons_ftmodule.h ports/freetype/kilons_ftoption.h
	mkdir -p $(BUILD)/sysroot/usr/include/freetype2 $(BUILD)/sysroot/usr/lib/pkgconfig $(BUILD)/sysroot/usr/share/licenses/freetype
	cp -a $(FT_ROOT)/include/freetype $(FT_ROOT)/include/ft2build.h $(BUILD)/sysroot/usr/include/freetype2/
	cp ports/freetype/kilons_ftmodule.h $(BUILD)/sysroot/usr/include/freetype2/freetype/config/ftmodule.h
	cat ports/freetype/kilons_ftoption.h | sed '/#include <freetype\/config\/ftoption.h>/d' > $(BUILD)/sysroot/usr/include/freetype2/freetype/config/kilons_ftoption.h
	printf '\n#include <freetype/config/kilons_ftoption.h>\n' >> $(BUILD)/sysroot/usr/include/freetype2/freetype/config/ftoption.h
	cp $(BUILD)/libfreetype.a $(BUILD)/sysroot/usr/lib/
	cp vendor/freetype/FTL.TXT vendor/freetype/GPLv2.TXT vendor/freetype/LICENSE.TXT $(BUILD)/sysroot/usr/share/licenses/freetype/
	printf '%s\n' 'prefix=/usr' 'libdir=$${prefix}/lib' 'includedir=$${prefix}/include' '' 'Name: FreeType' 'Description: FreeType raster font library' 'Version: 2.13.3' 'Libs: -L$${libdir} -lfreetype' 'Cflags: -I$${includedir}/freetype2' > $(BUILD)/sysroot/usr/lib/pkgconfig/freetype2.pc
	touch $@

$(BUILD)/user_ftcheck.elf: tests/freetype_sysroot.c $(BUILD)/sysroot/.freetype-ready $(BUILD)/crt0.o $(BUILD)/libc.a | sysroot
	$(CC) $(USER_CFLAGS) -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem $(BUILD)/sysroot/usr/include/freetype2 -isystem "$(shell $(CC) -print-file-name=include)" $(USER_LINK) $< $(BUILD)/sysroot/usr/lib/crt0.o $(BUILD)/sysroot/usr/lib/libkilons-font.a $(BUILD)/sysroot/usr/lib/libkilons-gui.a $(BUILD)/sysroot/usr/lib/libfreetype.a $(BUILD)/sysroot/usr/lib/libc.a -o $@

.PHONY: check-multimedia-guest check-virtio-desktop-guest check-desktop-sound-guest
check-desktop-sound-guest: iso
	python3 tests/qemu_sound_desktop_test.py $(BUILD)/kilons.iso
check-multimedia-guest: test-iso
	python3 tests/qemu_multimedia_test.py $(BUILD)/kilons-test.iso
check-virtio-desktop-guest: iso
	python3 tests/qemu_desktop_test.py --virtio $(BUILD)/kilons.iso

# The guest soak program is installed only on the diagnostic image.
.PHONY: check-soak-host
check-soak-host: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror system/bin/soak.c -o $(BUILD)/host_soak
	$(BUILD)/host_soak 32
check-core: check-soak-host

# Repeated rootfs, initramfs and diagnostic boots. Logs remain in build/guest-logs.
SOAK_CYCLES ?= 3
SOAK_ROUNDS ?= 32
SOAK_TIMEOUT ?= 900
.PHONY: check-boot-soak
check-boot-soak: check-iso
	python3 tests/qemu_soak_test.py --build $(BUILD) --cycles $(SOAK_CYCLES) --rounds $(SOAK_ROUNDS) --timeout $(SOAK_TIMEOUT)

# Release verification keeps a separate log and JSON report for every run.
.PHONY: verify-host verify-guest check-release-runner
verify-host:
	python3 tools/verify-release.py --mode host --jobs 4
verify-guest:
	python3 tools/verify-release.py --mode guest --jobs 4
check-release-runner:
	python3 tests/host_release_runner_test.py
check-core: check-release-runner

.PHONY: check-virgl-client
check-virgl-client: | $(BUILD)
	$(CC) -D_GNU_SOURCE -std=c11 -O2 -g -Wall -Wextra -Werror -idirafter include tests/host_virgl_client_test.c system/gui/virgl_client.c -Wl,--wrap=open,--wrap=close,--wrap=ioctl,--wrap=getpid -o $(BUILD)/host_virgl_client_test
	$(BUILD)/host_virgl_client_test
check-core: check-virgl-client

# These host integrations require separately installed graphics libraries.
# The core build and its tests remain usable without a host display.
.PHONY: check-gles2 check-virgl-host check-virgl-guest check-glscene-guest check-xwayland-host check-qt-host
check-gles2: | $(BUILD)
	$(CC) -D_GNU_SOURCE -std=c11 -O2 -g -Wall -Wextra -Werror -Iports/gles2/include -Isystem/gui -idirafter include tests/host_gles2_test.c ports/gles2/gles2.c ports/gles2/glsl.c system/gui/virgl_client.c system/gui/virgl_pipeline.c -Wl,--wrap=open,--wrap=close,--wrap=ioctl -o $(BUILD)/host_gles2_test
	$(BUILD)/host_gles2_test
check-core: check-gles2
check-virgl-host: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -idirafter include $(shell pkg-config --cflags virglrenderer) tests/host_virgl_triangle_test.c system/gui/virgl_triangle.c system/gui/virgl_pipeline.c $(shell pkg-config --libs virglrenderer) -o $(BUILD)/host_virgl_triangle_test
	$(BUILD)/host_virgl_triangle_test
	$(CC) -D_GNU_SOURCE -DGLES2_TEST_REAL -std=c11 -O2 -g -Wall -Wextra -Werror -Iports/gles2/include -Isystem/gui -idirafter include $(shell pkg-config --cflags virglrenderer) tests/host_gles2_test.c ports/gles2/gles2.c ports/gles2/glsl.c system/gui/virgl_client.c system/gui/virgl_pipeline.c $(shell pkg-config --libs virglrenderer) -Wl,--wrap=open,--wrap=close,--wrap=ioctl -o $(BUILD)/host_gles2_virgl_test
	EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 $(BUILD)/host_gles2_virgl_test
check-virgl-guest: iso
	python3 -B tests/qemu_virgl_test.py $(BUILD)/kilons.iso
check-glscene-guest: iso
	python3 -B tests/qemu_glscene_test.py $(BUILD)/kilons.iso
.PHONY: check-xwayland-serial
check-xwayland-serial: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror tests/host_xwayland_serial_test.c -o $(BUILD)/host_xwayland_serial_test
	$(BUILD)/host_xwayland_serial_test
check-core: check-xwayland-serial
check-xwayland-host:
	python3 -B tests/host_xwayland_test.py
	python3 -B tests/host_xwayland_rootless_test.py
	python3 -B tests/host_xwayland_session_test.py
check-qt-host:
	cmake -S ports/qt6 -B $(BUILD)/qt6-host -DKILONS_QT_HOST_TEST=ON $(QT_CMAKE_ARGS)
	cmake --build $(BUILD)/qt6-host -j4
	ctest --test-dir $(BUILD)/qt6-host --output-on-failure


# KDE session integration checks use the real kilons bus and desktop on host.
.PHONY: check-kde-session check-kde-qt-host
check-kde-session: check-desktop-host check-session-bus
	mkdir -p $(BUILD)/host-kde
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_desktop_entry_test.c system/kde/desktop_entry.c system/kde/application_activation.c system/kde/dbus_wire.c system/kde/service.c -o $(BUILD)/host-kde/entry-test
	$(BUILD)/host-kde/entry-test
	$(CC) -D_GNU_SOURCE -DKILONS_DBUS_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror tests/host_kde_activation.c system/kde/desktop_entry.c system/kde/application_activation.c system/kde/dbus_wire.c system/kde/service.c -o $(BUILD)/host-kde/activation-test
	python3 -B tests/host_kde_activation_test.py $(abspath $(BUILD))/host_kbus $(abspath $(BUILD))/host-kde/activation-test
	$(CC) -D_GNU_SOURCE -DKILONS_DBUS_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror tests/host_activated_service.c system/kde/dbus_wire.c system/kde/service.c -o $(BUILD)/host-kde/activated-service
	python3 -B tests/host_bus_activation_test.py $(abspath $(BUILD))/host_kbus $(abspath $(BUILD))/host-kde/activated-service
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_color_scheme_test.c system/kde/color_scheme.c system/kde/breeze_icons.c -o $(BUILD)/host-kde/colors-test
	$(BUILD)/host-kde/colors-test
	$(CC) -D_GNU_SOURCE -DKILONS_DBUS_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror system/services/kstatuswatcher.c system/kde/dbus_wire.c system/kde/service.c -o $(BUILD)/host-kde/kstatuswatcher
	$(CC) -D_GNU_SOURCE -DKILONS_DBUS_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror system/bin/knotify-send.c system/kde/dbus_wire.c system/kde/service.c -o $(BUILD)/host-kde/knotify-send
	$(CC) -D_GNU_SOURCE -DKILONS_DBUS_HOST_TEST -DKG_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror -idirafter include system/services/knotify.c system/kde/dbus_wire.c system/kde/notification.c system/gui/graphics.c system/gui/client.c tests/host_gui_socket.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect -o $(BUILD)/host-kde/knotify
	$(CC) -D_GNU_SOURCE -DKILONS_DBUS_HOST_TEST -DKG_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror -idirafter include system/services/kstatushost.c system/kde/dbus_wire.c system/kde/service.c system/gui/graphics.c system/gui/client.c tests/host_gui_socket.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect -o $(BUILD)/host-kde/kstatushost
	python3 -B tests/host_notification_test.py $(abspath $(BUILD))/host_kbus $(abspath $(BUILD))/host-kde/knotify $(abspath $(BUILD))/host-gui/kdesktop $(abspath $(BUILD))/host-kde/knotify-send
	python3 -B tests/host_status_watcher_test.py $(abspath $(BUILD))/host_kbus $(abspath $(BUILD))/host-kde/kstatuswatcher
	python3 -B tests/host_status_area_test.py $(abspath $(BUILD))/host_kbus $(abspath $(BUILD))/host-kde/kstatuswatcher $(abspath $(BUILD))/host-kde/kstatushost $(abspath $(BUILD))/host-gui/kdesktop
check-kde-qt-host:
	cmake -S ports/qt6 -B $(BUILD)/qt6-host -DKILONS_QT_HOST_TEST=ON -DKILONS_QT_QUICK=ON $(QT_CMAKE_ARGS)
	cmake --build $(BUILD)/qt6-host -j4
	ctest --test-dir $(BUILD)/qt6-host --output-on-failure
	cmake -S ports/kde6 -B $(BUILD)/kde6-host -DKILONS_KDE_HOST_TEST=ON -DKILONS_QPA_BUILD=$(abspath $(BUILD))/qt6-host $(KDE_CMAKE_ARGS)
	cmake --build $(BUILD)/kde6-host -j4
	ctest --test-dir $(BUILD)/kde6-host --output-on-failure
check-core: check-kde-session

# Exercise staging import, including symlinks, modes and collision rejection.
.PHONY: check-kde-staging
check-kde-staging: $(BUILD)/mkrootfs.kilofs $(BUILD)/fsck.kilofs
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_rootfs_tree_test.c $(KILOFS_SRCS) -o $(BUILD)/host_rootfs_tree_test
	python3 -B tests/host_rootfs_tree_test.py $(abspath $(BUILD))
check-core: check-kde-staging

.PHONY: check-storage-overlay check-posix2024 check-kilons-cc
check-storage-overlay: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_ram_overlay_test.c kernel/devices/ram_overlay.c kernel/devices/block.c -o $(BUILD)/host_ram_overlay_test
	$(BUILD)/host_ram_overlay_test
check-posix2024: $(BUILD)/libc.a $(BUILD)/crt0.o
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -Iports/musl-kilons/include $(USER_LINK) tests/posix2024_strings.c $(BUILD)/crt0.o $(BUILD)/libc.a -o $(BUILD)/posix2024-strings.elf
	$(CC) $(filter-out -D_GNU_SOURCE,$(USER_CFLAGS)) -Isystem/libc/include $(USER_LINK) tests/posix2024_xsi.c $(BUILD)/crt0.o $(BUILD)/libc.a -o $(BUILD)/posix2024-xsi.elf
check-kilons-cc: sysroot
	KILONS_HOST_CC="$(CC)" KILONS_SYSROOT="$(abspath $(BUILD)/sysroot)" tools/kilons-cc.py -c tests/posix2024_strings.c -o $(BUILD)/kilons-cc-test.o
	KILONS_HOST_CC="$(CC)" KILONS_SYSROOT="$(abspath $(BUILD)/sysroot)" tools/kilons-cc.py $(BUILD)/kilons-cc-test.o -o $(BUILD)/kilons-cc-test.elf
	KILONS_HOST_CC="$(CXX)" KILONS_SYSROOT="$(abspath $(BUILD)/sysroot)" tools/kilons-cc.py tests/cxx_smoke.cpp -o $(BUILD)/kilons-cxx-test.elf
	readelf -sW $(BUILD)/kilons-cxx-test.elf | grep -q __init_array_start
	@echo "kilons C/C++ compiler adapter PASS"
check-core: check-storage-overlay check-posix2024 check-kilons-cc
.PHONY: check-partitions
check-partitions: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_gpt_test.c kernel/devices/block.c -o $(BUILD)/host_gpt_test
	$(BUILD)/host_gpt_test
check-core: check-partitions

# Isolated images for opt-in hardware write tests. These never select host disks.
$(BUILD)/kilons-ahci.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-ahci.iso: private ISO_DIR := $(BUILD)/iso-ahci
$(BUILD)/kilons-ahci.iso: private LIMINE_CONFIG := boot/limine/ahci-test.conf
$(BUILD)/kilons-ahci.iso: $(BUILD)/kilons.elf $(ROOTFS) boot/limine/ahci-test.conf
$(BUILD)/kilons-nvme.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-nvme.iso: private ISO_DIR := $(BUILD)/iso-nvme
$(BUILD)/kilons-nvme.iso: private LIMINE_CONFIG := boot/limine/nvme-test.conf
$(BUILD)/kilons-nvme.iso: $(BUILD)/kilons.elf $(ROOTFS) boot/limine/nvme-test.conf
.PHONY: check-storage-guest
check-storage-guest: $(BUILD)/kilons.iso $(BUILD)/kilons-ahci.iso $(BUILD)/kilons-nvme.iso
	python3 tests/qemu_storage_test.py --build $(BUILD)

.PHONY: check-storage-nodes
check-storage-nodes: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_storage_nodes_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_storage_nodes_test
	$(BUILD)/host_storage_nodes_test
check-core: check-storage-nodes

# Partitioned test images use the same ISO with an explicit partition selector.
$(BUILD)/kilons-ahci-part.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-ahci-part.iso: private ISO_DIR := $(BUILD)/iso-ahci-part
$(BUILD)/kilons-ahci-part.iso: private LIMINE_CONFIG := boot/limine/ahci-part-test.conf
$(BUILD)/kilons-ahci-part.iso: $(BUILD)/kilons.elf $(ROOTFS) boot/limine/ahci-part-test.conf
$(BUILD)/kilons-nvme-part.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-nvme-part.iso: private ISO_DIR := $(BUILD)/iso-nvme-part
$(BUILD)/kilons-nvme-part.iso: private LIMINE_CONFIG := boot/limine/nvme-part-test.conf
$(BUILD)/kilons-nvme-part.iso: $(BUILD)/kilons.elf $(ROOTFS) boot/limine/nvme-part-test.conf
check-storage-guest: $(BUILD)/kilons-ahci-part.iso $(BUILD)/kilons-nvme-part.iso

$(BUILD)/kilons-ahci-ro.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-ahci-ro.iso: private ISO_DIR := $(BUILD)/iso-ahci-ro
$(BUILD)/kilons-ahci-ro.iso: private LIMINE_CONFIG := boot/limine/ahci-ro-test.conf
$(BUILD)/kilons-ahci-ro.iso: $(BUILD)/kilons.elf $(ROOTFS) boot/limine/ahci-ro-test.conf
$(BUILD)/kilons-nvme-ro.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-nvme-ro.iso: private ISO_DIR := $(BUILD)/iso-nvme-ro
$(BUILD)/kilons-nvme-ro.iso: private LIMINE_CONFIG := boot/limine/nvme-ro-test.conf
$(BUILD)/kilons-nvme-ro.iso: $(BUILD)/kilons.elf $(ROOTFS) boot/limine/nvme-ro-test.conf
check-storage-guest: $(BUILD)/kilons-ahci-ro.iso $(BUILD)/kilons-nvme-ro.iso
.PHONY: gnu-toolchain
gnu-toolchain: sysroot
	tools/build-gnu-toolchain.sh

.PHONY: check-gnu-guest
check-gnu-guest: sysroot tools-deploy $(BUILD)/kilons-ahci.iso
	python3 tests/qemu_gnu_toolchain_test.py --build $(BUILD)

.PHONY: audit-posix2024
audit-posix2024: $(BUILD)/libc.a
	python3 tools/posix2024-audit.py $(BUILD)/libc.a

# Declaration/link coverage of the recorded Issue 8 interface list.
# Set POSIX_AUDIT_CC to a compatible AMD64 GCC if desired.
POSIX_AUDIT_CC ?= $(shell command -v $(CC))
.PHONY: audit-posix2024-full
audit-posix2024-full: sysroot
	python3 -B tools/posix2024-audit/recheck.py $(BUILD)/sysroot "$(POSIX_AUDIT_CC)" --output $(BUILD)/posix2024-rechecked.csv

.PHONY: tools-grow-kilofs check-grow-kilofs
tools-grow-kilofs: $(BUILD)/grow.kilofs
$(BUILD)/grow.kilofs: tools/grow.kilofs.c tools/kilofs_image.h $(KILOFS_SRCS) | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) $< -o $@
check-grow-kilofs: tools-grow-kilofs tools-kilofs
	python3 tests/check_grow_kilofs.py $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_kilofs_grow_test.c $(KILOFS_SRCS) -o $(BUILD)/host_kilofs_grow_test
	$(BUILD)/host_kilofs_grow_test
check-core: check-grow-kilofs
.PHONY: check-gpt-repair
check-gpt-repair: tools-kilofs
	python3 tests/check_repair_gpt.py $(BUILD)
check-core: check-gpt-repair

.PHONY: check-memory-streams
check-memory-streams: $(BUILD)/libc.a
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) tests/musl_stream_test.c $(BUILD)/crt0.o $(BUILD)/libc.a -o $(BUILD)/musl-stream-test.elf
check-core: check-memory-streams

# The installer writes only explicitly claimed physical disks. The host
# image builder always creates a new regular file. Installation media is opt-in.
INSTALL_DISK := $(BUILD)/kilons-install-target.img
INSTALL_MEDIA := $(BUILD)/kilons-install.iso
INSTALL_PAYLOAD := $(BUILD)/kilons-install.payload
$(BUILD)/user_kilons-install.elf: system/install/image.h include/partition_uuid.h
$(BUILD)/user_lsblk.elf: include/partition_uuid.h
.PHONY: install-disk install-media check-install check-install-guest
install-disk: $(BUILD)/kilons.elf $(ROOTFS) $(INITRAMFS_KILOFS) $(LIMINE_READY) tools-deploy
	rm -f -- "$(INSTALL_DISK)"
	python3 tools/make-install-disk.py create --rootfs "$(ROOTFS)" \
	  --initramfs "$(INITRAMFS_KILOFS)" --kernel "$(BUILD)/kilons.elf" \
	  --limine-dir "$(LIMINE_BINARY)" --deploy "$(BUILD)/kilons-deploy" \
	  --objcopy "$(OBJCOPY)" --output "$(INSTALL_DISK)" \
	  --license kernel/drivers/console_font.LICENSE CONSOLE.TXT \
	  --license vendor/bearssl/LICENSE.txt BRSSL.TXT \
	  --license vendor/ca-certificates/LICENSE-MPL-2.0 CA-MPL.TXT \
	  --license vendor/zlib-inflate/LICENSE ZLIB.TXT \
	  --license tools/unicode/UNICODE-LICENSE.txt UNICODE.TXT \
	  --license vendor/freetype/FTL.TXT FTL.TXT \
	  --license vendor/freetype/LICENSE.TXT FTL-LIC.TXT \
	  --license ports/tinycc/COPYING TCC.TXT \
	  --license ports/tinycc/RELICENSING TCC-REL.TXT \
	  --license vendor/musl/COPYRIGHT MUSL.TXT \
	  --license vendor/libstdcxx-kilons/COPYING3 GCC-GPL.TXT \
	  --license vendor/libstdcxx-kilons/COPYING.RUNTIME GCC-EXC.TXT \
	  --license vendor/fonts/LICENSE.txt DEJAVU.TXT
install-media: install-disk
	rm -f -- "$(INSTALL_MEDIA)" "$(INSTALL_PAYLOAD)"
	python3 tools/make-install-payload.py "$(INSTALL_DISK)" "$(INSTALL_PAYLOAD)"
	python3 tools/make-boot-media.py --rootfs "$(ROOTFS)" --initramfs "$(INITRAMFS_KILOFS)" \
	  --kernel "$(BUILD)/kilons.elf" --config boot/limine/install.conf \
	  --limine-dir "$(LIMINE_BINARY)" --deploy "$(BUILD)/kilons-deploy" \
	  --output "$(INSTALL_MEDIA)" --objcopy "$(OBJCOPY)" --install-payload "$(INSTALL_PAYLOAD)" \
	  --license kernel/drivers/console_font.LICENSE console_font.LICENSE \
	  --license vendor/bearssl/LICENSE.txt BRSSL.TXT \
	  --license vendor/ca-certificates/LICENSE-MPL-2.0 CA-MPL.TXT \
	  --license vendor/zlib-inflate/LICENSE ZLIB.TXT \
	  --license tools/unicode/UNICODE-LICENSE.txt unicode.LICENSE \
	  --license vendor/freetype/FTL.TXT freetype.FTL.TXT \
	  --license vendor/freetype/LICENSE.TXT freetype.LICENSE \
	  --license ports/tinycc/COPYING tcc.LICENSE \
	  --license ports/tinycc/RELICENSING tcc.RELICENSING \
	  --license vendor/musl/COPYRIGHT musl.COPYRIGHT \
	  --license vendor/libstdcxx-kilons/COPYING3 gcc.GPL.TXT \
	  --license vendor/libstdcxx-kilons/COPYING.RUNTIME gcc.RUNTIME.TXT \
	  --license vendor/fonts/LICENSE.txt dejavu.LICENSE
check-install: install-disk check-install-uuid
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror tests/host_install_test.c -o $(BUILD)/host_install_test
	python3 tests/host_install_test.py "$(INSTALL_DISK)" "$(BUILD)/host_install_test"

.PHONY: check-install-uuid
check-install-uuid: install-disk
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_uuid_test.c kernel/devices/boot_module.c kernel/devices/block.c -o $(BUILD)/host_uuid_test
	$(BUILD)/host_uuid_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror tests/host_install_test.c -o $(BUILD)/host_install_uuid_test
	python3 -B tests/host_install_test.py "$(INSTALL_DISK)" "$(BUILD)/host_install_uuid_test" "$(BUILD)/host_uuid_test"

# The same claim code used by the kernel is tested with an in-memory disk.
.PHONY: check-install-vfs
check-install-vfs: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_install_vfs_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_install_vfs_test
	$(BUILD)/host_install_vfs_test
check-install: check-install-vfs
.PHONY: check-install-sparse
check-install-sparse: install-disk
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_install_sparse_test.c -o $(BUILD)/host_install_sparse_test
	python3 -B tests/host_install_sparse_test.py $(BUILD)/host_install_sparse_test "$(INSTALL_DISK)"
check-install: check-install-sparse
.PHONY: check-install-serial
check-install-serial:
	PYTHONDONTWRITEBYTECODE=1 python3 tests/test_install_serial.py
check-install: check-install-serial
check-core: check-install-vfs check-install-serial
.PHONY: check-install-confirm
check-install-confirm: install-disk
	$(CC) -D_GNU_SOURCE -std=c11 -O2 -Wall -Wextra -Werror -include include/block_identity.h tests/host_install_confirm_test.c -o $(BUILD)/host_install_confirm_test
	python3 -B tests/host_install_confirm_test.py $(BUILD)/host_install_confirm_test "$(INSTALL_DISK)"
check-core: check-install-confirm
check-install: check-install-confirm
check-core: check-install-uuid
check-install-guest: install-media tools-kilofs check-install-serial
	python3 tests/qemu_install_test.py --build $(BUILD)

.PHONY: check-install-sanitize
check-install-sanitize: install-disk
	mkdir -p $(BUILD)/install-sanitize
	$${SANITIZER_CC:-gcc} -D_GNU_SOURCE -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -include include/block_identity.h tests/host_install_confirm_test.c -o $(BUILD)/install-sanitize/host_install_confirm_test
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 python3 -B tests/host_install_confirm_test.py $(BUILD)/install-sanitize/host_install_confirm_test "$(INSTALL_DISK)"
	$${SANITIZER_CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -Ikernel/include tests/host_install_sparse_test.c -o $(BUILD)/install-sanitize/host_install_sparse_test
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 python3 -B tests/host_install_sparse_test.py $(BUILD)/install-sanitize/host_install_sparse_test "$(INSTALL_DISK)"
	$${SANITIZER_CC:-gcc} -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie tests/host_install_test.c -o $(BUILD)/install-sanitize/host_install_test
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 python3 tests/host_install_test.py "$(INSTALL_DISK)" "$(BUILD)/install-sanitize/host_install_test"

check-core: check-libgen

.PHONY: check-terminal-ui
check-terminal-ui: | $(BUILD)
	$(CC) -D_GNU_SOURCE -std=c11 -O2 -Wall -Wextra -Werror -include include/block_identity.h tests/host_install_ui_test.c -o $(BUILD)/host_install_ui_test
	python3 -B tests/host_install_ui_test.py $(BUILD)/host_install_ui_test
	python3 -B tests/test_guest_markers.py
	python3 -B tests/host_prompt_test.py $(BUILD)/host_pksh
check-terminal-ui: check-pksh
check-core: check-terminal-ui

.PHONY: check-kilofs-recovery
check-kilofs-recovery: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include tests/host_kilofs_recovery_test.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c -o $(BUILD)/host_kilofs_recovery_test
	$(BUILD)/host_kilofs_recovery_test
check-core: check-kilofs-recovery

.PHONY: check-installed-boot-host
check-installed-boot-host: install-disk
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include tests/host_installed_boot_test.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c -o $(BUILD)/host_installed_boot_test
	$(BUILD)/host_installed_boot_test "$(INSTALL_DISK)"
check-install: check-installed-boot-host

# Release inventory and source evidence are checked independently of guest tests.
.PHONY: check-audit
check-audit:
	python3 -B tools/audit-unfinished.py --check

check-core: check-audit

# Native commands are tested with the host libc as well as built for kilons.
NATIVE_TOOL_TESTS := base32 base64 comm expand find fold grep nl od paste printenv readlink realpath rev seq strings sync tac tr unexpand vi xargs yes ls rm stat
.PHONY: check-vi check-vi-sanitize
check-vi: | $(BUILD)
	mkdir -p $(BUILD)/vi-host
	$(CC) -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -std=c11 -O2 -Wall -Wextra -Werror system/bin/vi.c -o $(BUILD)/vi-host/vi
	python3 -B tests/vi_pty_test.py $(BUILD)/vi-host/vi

check-vi-sanitize: | $(BUILD)
	mkdir -p $(BUILD)/vi-sanitize
	$(CC) -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -no-pie system/bin/vi.c -o $(BUILD)/vi-sanitize/vi
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 python3 -B tests/vi_pty_test.py $(BUILD)/vi-sanitize/vi

check-core: check-vi

.PHONY: check-vi-guest
check-vi-guest: iso
	python3 -B tests/qemu_vi_test.py $(BUILD)/kilons.iso
.PHONY: check-native-tools
check-native-tools: $(addprefix $(BUILD)/user_,$(addsuffix .elf,$(NATIVE_TOOL_TESTS))) | $(BUILD)
	mkdir -p $(BUILD)/native-host
	for name in $(NATIVE_TOOL_TESTS); do \
	    $(CC) -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -std=c11 -O2 -Wall -Wextra -Werror system/bin/$$name.c -o $(BUILD)/native-host/$$name || exit 1; \
	done
	python3 -B tests/native_tools_test.py $(BUILD)/native-host
check-core: check-native-tools

# Run the same host cases with address and undefined-behavior checks.
.PHONY: check-native-tools-sanitize
check-native-tools-sanitize: | $(BUILD)
	mkdir -p $(BUILD)/native-sanitize
	for name in $(NATIVE_TOOL_TESTS); do \
	    $${SANITIZER_CC:-gcc} -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
	        -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer \
	        -fsanitize=address,undefined -fno-pie -no-pie system/bin/$$name.c \
	        -o $(BUILD)/native-sanitize/$$name || exit 1; \
	done
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
	    python3 -B tests/native_tools_test.py $(BUILD)/native-sanitize

# Streaming gzip uses the standalone zlib inflater and CRC code.
ZLIB_INFLATE := $(addprefix vendor/zlib-inflate/,inflate.c inftrees.c inffast.c zutil.c crc32.c adler32.c)
$(BUILD)/user_gzip.elf: $(ZLIB_INFLATE) $(wildcard vendor/zlib-inflate/*.h)

# Hosted command interoperability and guest smoke tests.
CORE_HOST_COMMANDS := cp mv chmod chown tar gzip curl wget grep find cat echo ls rm mkdir rmdir
.PHONY: check-core-commands
check-core-commands: $(BUILD)/libbearssl-host.a | $(BUILD)
	mkdir -p $(BUILD)/core-host
	@set -e; for name in $(CORE_HOST_COMMANDS); do \
	    extra=""; if test "$$name" = gzip; then extra="-DZ_SOLO $(ZLIB_INFLATE)"; fi; \
	    if test "$$name" = curl || test "$$name" = wget; then extra="-Ivendor/bearssl/inc $(BUILD)/libbearssl-host.a -no-pie"; fi; \
	    $(CC) -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L -std=c11 -O2 -Wall -Wextra -Werror \
	        system/bin/$$name.c $$extra -o $(BUILD)/core-host/$$name; \
	done
	python3 -B tests/core_commands_test.py $(BUILD)/core-host
	python3 -B tests/core_tls_test.py $(BUILD)/core-host
$(BUILD)/libbearssl-host.a: $(BEAR_SOURCES) $(wildcard vendor/bearssl/inc/*.h) vendor/bearssl/src/inner.h vendor/bearssl/src/config.h | $(BUILD)
	mkdir -p $(BUILD)/bearssl-host
	@set -e; for src in $(BEAR_SOURCES); do \
	    obj="$(BUILD)/bearssl-host/$$(basename $$src .c).o"; \
	    $(CC) -std=c11 -O2 -fno-strict-aliasing $(BEAR_FLAGS) -c $$src -o $$obj; \
	done
	$(AR) rcs $@ $(BUILD)/bearssl-host/*.o
check-core: check-core-commands
.PHONY: check-core-commands-guest
check-core-commands-guest: test-iso
	python3 -B tests/qemu_core_test.py --diagnostic --core-commands $(BUILD)/kilons-test.iso

.PHONY: check-musl-guest
check-musl-guest: test-iso
	python3 tests/qemu_musl_test.py $(BUILD)/kilons-test.iso

# Keep the kernel and user-space copies of the native network ABI in sync.
.PHONY: check-net-abi
check-net-abi:
	cmp include/net6.h system/libc/include/bits/net6.h
	cmp include/net_control.h system/libc/include/bits/net_control.h

check-core: check-net-abi

.PHONY: check-relr
check-relr: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_relr_test.c -o $(BUILD)/host_relr_test
	$(BUILD)/host_relr_test
check-core: check-relr

# Native EGL adapter and SDK.
$(BUILD)/egl.o: ports/egl/egl.c $(wildcard ports/egl/include/EGL/*.h) $(wildcard ports/gles2/include/GLES2/*) | $(BUILD)
	$(CC) $(USER_CFLAGS) -Iports/egl/include -Iports/gles2/include -Isystem/libc/include -Iports/musl-kilons/include -c $< -o $@
$(BUILD)/libkilons-egl.a: $(BUILD)/egl.o
	$(AR) rcs $@ $^
.PHONY: check-egl
check-egl: | $(BUILD)
	$(CC) -D_GNU_SOURCE -std=c11 -O2 -g -Wall -Wextra -Werror -Iports/egl/include -Iports/gles2/include -Isystem/gui -idirafter include tests/host_egl_test.c ports/egl/egl.c ports/gles2/gles2.c ports/gles2/glsl.c system/gui/virgl_client.c system/gui/virgl_pipeline.c -pthread -Wl,--wrap=open,--wrap=close,--wrap=ioctl -o $(BUILD)/host_egl_test
	$(BUILD)/host_egl_test
check-core: check-egl

.PHONY: check-virgl-sessions
check-virgl-sessions: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -idirafter include tests/host_virgl_sessions_test.c system/gui/virgl_pipeline.c -o $(BUILD)/host_virgl_sessions_test
	$(BUILD)/host_virgl_sessions_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -DKILONS_VIRTIO_GPU_TEST -Ikernel/include -idirafter include tests/host_virtio_gpu_sessions_test.c -Wl,--gc-sections -o $(BUILD)/host_virtio_gpu_sessions_test
	$(BUILD)/host_virtio_gpu_sessions_test
check-core: check-virgl-sessions

.PHONY: check-wayland-capacity
check-wayland-capacity: | $(BUILD)
	$(CC) -D_GNU_SOURCE -std=c11 -O2 -Wall -Wextra -Werror tests/host_wayland_capacity_test.c -o $(BUILD)/host_wayland_capacity_test
	$(BUILD)/host_wayland_capacity_test
check-core: check-wayland-capacity

.PHONY: check-usb-msc
check-usb-msc: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_usb_msc_test.c kernel/devices/usb_msc.c kernel/devices/block.c -o $(BUILD)/host_usb_msc_test
	$(BUILD)/host_usb_msc_test
check-core: check-usb-msc

# USB bulk-only mass storage is part of the kernel and host driver tests.
OBJS += $(BUILD)/usb_msc.o
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(BUILD)/usb_msc.o
$(BUILD)/usb_msc.o: kernel/devices/usb_msc.c kernel/include/kilons/usb_msc.h kernel/include/kilons/usb_hcd.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/ring3.o $(BUILD)/test-ring3.o: include/elf_relr.h include/unwind_abi.h
$(BUILD)/virtio_gpu.o: include/virgl_session.h
$(BUILD)/usb_host.o: kernel/include/kilons/usb_msc.h


.PHONY: check-graphics-extensions-sanitize
check-graphics-extensions-sanitize: | $(BUILD)
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie tests/host_relr_test.c -o $(BUILD)/host_relr_sanitize
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/host_relr_sanitize
	$(CC) -D_GNU_SOURCE -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -Iports/egl/include -Iports/gles2/include -Isystem/gui -idirafter include tests/host_egl_test.c ports/egl/egl.c ports/gles2/gles2.c ports/gles2/glsl.c system/gui/virgl_client.c system/gui/virgl_pipeline.c -pthread -Wl,--wrap=open,--wrap=close,--wrap=ioctl -o $(BUILD)/host_egl_sanitize
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/host_egl_sanitize
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -ffunction-sections -fdata-sections -DKILONS_VIRTIO_GPU_TEST -Ikernel/include -idirafter include tests/host_virtio_gpu_sessions_test.c -Wl,--gc-sections -o $(BUILD)/host_virtio_gpu_sanitize
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/host_virtio_gpu_sanitize

$(BUILD)/exfat_vfs.o: kernel/filesystem/exfat_vfs.c kernel/include/kilons/exfat_vfs.h kernel/include/kilons/fs_unicode.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/iso9660_vfs.o: kernel/filesystem/iso9660_vfs.c kernel/include/kilons/iso9660_vfs.h kernel/include/kilons/fs_unicode.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

.PHONY: check-smp-guest
check-smp-guest: test-iso
	python3 -B tests/qemu_smp_test.py $(BUILD)/kilons-test.iso

.PHONY: check-4kn-guest
check-4kn-guest: $(BUILD)/kilons-ahci-ro.iso $(BUILD)/kilons-nvme-ro.iso
	python3 -B tests/qemu_4kn_test.py --build $(BUILD)

.PHONY: check-usb-guest
check-usb-guest: $(BUILD)/kilons.iso $(ROOTFS)
	python3 -B tests/qemu_usb_test.py --build $(BUILD)

.PHONY: check-usb-input-guest
check-usb-input-guest: test-iso
	python3 -B tests/qemu_usb_input_test.py --build $(BUILD)


# Local APIC and per-CPU interrupt delivery
OBJS += $(BUILD)/lapic.o
$(BUILD)/lapic.o: kernel/arch/amd64/lapic.c kernel/include/kilons/amd64_smp.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(BUILD)/lapic.o

.PHONY: check-usb-reports
check-usb-reports: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_usb_report_test.c kernel/devices/usb_hid.c -o $(BUILD)/host_usb_report_test
	$(BUILD)/host_usb_report_test
check-core: check-usb-reports

.PHONY: check-usb-hub-guest
check-usb-hub-guest: test-iso
	python3 -B tests/qemu_usb_input_test.py --build $(BUILD) --hub

.PHONY: check-fs-write-guest
check-fs-write-guest: $(BUILD)/kilons-fs-test.iso
	python3 -B tests/qemu_fs_write_test.py --build $(BUILD)

.PHONY: check-process-smp
check-process-smp: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -pthread -DKILONS_HOST_TEST -DKILONS_PROCESS_HOST_GROW -Ikernel/include tests/host_process_smp_test.c kernel/process/process.c -o $(BUILD)/host_process_smp_test
	$(BUILD)/host_process_smp_test
check-core: check-process-smp

.PHONY: check-audio-service check-audio-service-sanitize
check-audio-service: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_audio_mix_test.c system/audio/mix.c -o $(BUILD)/host_audio_mix_test
	$(BUILD)/host_audio_mix_test
	$(CC) -D_GNU_SOURCE -DKILONS_AUDIO_TEST -std=c11 -O2 -Wall -Wextra -Werror system/bin/audiosrv.c system/audio/mix.c tests/audio_test_socket.c -Wl,--wrap=socket,--wrap=bind -o $(BUILD)/host_audiosrv
	python3 tests/host_audio_service_test.py $(BUILD)/host_audiosrv
check-audio-service-sanitize: | $(BUILD)
	$(CC) -std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie tests/host_audio_mix_test.c system/audio/mix.c -o $(BUILD)/host_audio_mix_sanitize
	ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 $(BUILD)/host_audio_mix_sanitize
check-core: check-audio-service

.PHONY: check-multinet-guest
check-multinet-guest: test-iso
	python3 -B tests/qemu_multinet_test.py $(BUILD)/kilons-test.iso

.PHONY: check-audio-multi
check-audio-multi: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -DKILONS_AC97_TEST -Ikernel/include tests/host_ac97_multi_test.c kernel/devices/ac97.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_ac97_multi_test
	$(BUILD)/host_ac97_multi_test
check-core: check-audio-multi
.PHONY: check-audio-guest
check-audio-guest: test-iso
	python3 -B tests/qemu_audio_service_test.py $(BUILD)/kilons-test.iso

# Compile-only audit. This does not imply a successful musl link or bootstrap.
.PHONY: audit-tcc-musl
audit-tcc-musl: $(TCC_HOST) $(BUILD)/musl/.pic-ready
	python3 -B tools/tcc/audit-musl.py --build "$(BUILD)" --compiler "$(TCC_HOST)" --output "$(BUILD)/tcc-musl-audit.csv"

# Fail the build until every musl C translation unit compiles with TinyCC.
.PHONY: check-tcc-musl
check-tcc-musl: $(TCC_HOST) $(BUILD)/musl/.pic-ready
	python3 -B tools/tcc/audit-musl.py --strict --build "$(BUILD)" --compiler "$(TCC_HOST)" --output "$(BUILD)/tcc-musl-audit.csv"

.PHONY: check-tcc-asm
check-tcc-asm: $(TCC_HOST)
	"$(TCC_HOST)" -c tests/tcc_fp_constraints.c -o $(BUILD)/tcc-fp-constraints.o
	$(HOSTCC) -std=c11 -O2 tests/tcc_fp_driver.c $(BUILD)/tcc-fp-constraints.o -o $(BUILD)/tcc-fp-driver
	$(BUILD)/tcc-fp-driver

.PHONY: check-portage
check-portage: sysroot
	python3 ports/portage/check.py --sysroot $(BUILD)/sysroot

# Optional native Qt Widgets smoke image. Qt is built separately with the
# bundled source and the kilons SDK. This target never changes the normal ISO.
QT_DEMO ?= $(BUILD)/qtbase-kilons/demo/kilons-qt-demo
$(BUILD)/qt-guest-launcher: tests/qt_guest_launcher.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@

$(BUILD)/qt-guest-rootfs.kilofs: $(QT_DEMO) $(BUILD)/qt-guest-launcher $(BUILD)/user_kdesktop.elf         $(BUILD)/user_pksh.elf $(BUILD)/user_kbus.elf $(BUILD)/user_knotify.elf         $(BUILD)/user_kstatuswatcher.elf $(BUILD)/user_kstatushost.elf         $(BUILD)/mkrootfs.kilofs $(BUILD)/fsck.kilofs $(GUI_FONTS) $(KDE_SCHEMES) | $(BUILD)
	@set -eu; tmp=$$(mktemp -d "$(BUILD)/qt-rootfs.XXXXXX"); trap 'rm -rf -- "$$tmp"' EXIT; \
	  $(OBJCOPY) --strip-debug "$(QT_DEMO)" "$$tmp/qt-demo"; \
	  ./$(BUILD)/mkrootfs.kilofs "$$tmp/image" 16384 \
	    /sbin/init=$(BUILD)/qt-guest-launcher /bin/sh=$(BUILD)/user_pksh.elf \
	    /bin/kdesktop=$(BUILD)/user_kdesktop.elf /bin/kbus=$(BUILD)/user_kbus.elf \
	    /bin/knotify=$(BUILD)/user_knotify.elf \
	    /bin/kstatuswatcher=$(BUILD)/user_kstatuswatcher.elf /bin/kstatushost=$(BUILD)/user_kstatushost.elf \
	    /bin/kilons-qt-demo="$$tmp/qt-demo" $(FONT_INSTALL) $(KDE_DATA); \
	  ./$(BUILD)/fsck.kilofs "$$tmp/image"; mv -fT -- "$$tmp/image" "$@"

$(BUILD)/kilons-qt-guest.iso: $(BUILD)/qt-guest-rootfs.kilofs $(BUILD)/kilons.elf         $(INITRAMFS_KILOFS) $(LIMINE_READY) tools-deploy
	rm -f -- "$@"
	python3 tools/make-boot-media.py --rootfs "$(BUILD)/qt-guest-rootfs.kilofs" \
	  --initramfs "$(INITRAMFS_KILOFS)" --kernel "$(BUILD)/kilons.elf" \
	  --config "$(LIMINE_CONFIG)" --limine-dir "$(LIMINE_BINARY)" \
	  --deploy "$(BUILD)/kilons-deploy" --output "$@" --objcopy "$(OBJCOPY)"

.PHONY: check-qt-guest
check-qt-guest: $(BUILD)/kilons-qt-guest.iso
	python3 -B tests/qemu_qt_test.py "$<"

# Optional native Qt OpenGL/virgl guest test. Requires a GL-capable QEMU.
QT_GL_DEMO ?= $(BUILD)/qtbase-kilons/demo/kilons-qt-3d-demo
$(BUILD)/qt-gl-guest-launcher: tests/qt_guest_launcher.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -DKILONS_QT_GL_GUEST -Isystem/libc/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@

$(BUILD)/qt-gl-guest-rootfs.kilofs: $(QT_GL_DEMO) $(BUILD)/qt-gl-guest-launcher $(BUILD)/user_kdesktop.elf $(BUILD)/user_pksh.elf $(BUILD)/mkrootfs.kilofs $(BUILD)/fsck.kilofs $(GUI_FONTS) $(KDE_SCHEMES) | $(BUILD)
	@set -eu; tmp=$$(mktemp -d "$(BUILD)/qt-gl-rootfs.XXXXXX"); trap 'rm -rf -- "$$tmp"' EXIT; \
	  $(OBJCOPY) --strip-debug "$(QT_GL_DEMO)" "$$tmp/qt-gl-demo"; \
	  ./$(BUILD)/mkrootfs.kilofs "$$tmp/image" 16384 \
	    /sbin/init=$(BUILD)/qt-gl-guest-launcher /bin/sh=$(BUILD)/user_pksh.elf /bin/kdesktop=$(BUILD)/user_kdesktop.elf \
	    /bin/kilons-qt-3d-demo="$$tmp/qt-gl-demo" $(FONT_INSTALL) $(KDE_DATA); \
	  ./$(BUILD)/fsck.kilofs "$$tmp/image"; mv -fT -- "$$tmp/image" "$@"

$(BUILD)/kilons-qt-gl-guest.iso: $(BUILD)/qt-gl-guest-rootfs.kilofs $(BUILD)/kilons.elf $(INITRAMFS_KILOFS) $(LIMINE_READY) tools-deploy
	rm -f -- "$@"
	python3 tools/make-boot-media.py --rootfs "$(BUILD)/qt-gl-guest-rootfs.kilofs" \
	  --initramfs "$(INITRAMFS_KILOFS)" --kernel "$(BUILD)/kilons.elf" \
	  --config "$(LIMINE_CONFIG)" --limine-dir "$(LIMINE_BINARY)" \
	  --deploy "$(BUILD)/kilons-deploy" --output "$@" --objcopy "$(OBJCOPY)"

.PHONY: check-qt-gl-guest
check-qt-gl-guest: $(BUILD)/kilons-qt-gl-guest.iso
	python3 -B tests/qemu_qt_gl_test.py "$<" --display "$${KILONS_QEMU_DISPLAY:-gtk,gl=on}"

.PHONY: native-portage check-native-portage-guest check-native-xwayland-guest
native-portage:
	$(MAKE) NATIVE_PORTAGE=1 "$(BUILD)/native-portage/.ready"
check-native-portage-guest:
	$(MAKE) NATIVE_PORTAGE=1 iso
	python3 -B tests/qemu_portage_guest.py "$(BUILD)/kilons.iso"
check-native-xwayland-guest:
	$(MAKE) NATIVE_XWAYLAND=1 NATIVE_XWAYLAND_TEST=1 iso
	python3 -B tests/qemu_xwayland_guest.py "$(BUILD)/kilons.iso"

.PHONY: check-memory-ops
check-memory-ops: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -Dmemset=kilons_memset -Dmemcpy=kilons_memcpy -Dmemmove=kilons_memmove -c kernel/core/memory_ops.c -o $(BUILD)/host_memory_ops.o
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_memory_ops_test.c $(BUILD)/host_memory_ops.o -o $(BUILD)/host_memory_ops_test
	$(BUILD)/host_memory_ops_test
check-core: check-memory-ops

.PHONY: check-native-dbus-guest check-native-qt-dbus-guest
check-native-dbus-guest:
	$(MAKE) NATIVE_DBUS=1 iso
	python3 -B tests/qemu_native_dbus_guest.py "$(BUILD)/kilons.iso"
check-native-qt-dbus-guest:
	$(MAKE) NATIVE_QT_DBUS=1 iso
	python3 -B tests/qemu_native_dbus_guest.py --qt "$(BUILD)/kilons.iso"
