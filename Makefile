CC ?= gcc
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
INITRAMFS_BLOCKS ?= 128
ROOTFS ?= $(BUILD)/rootfs.kilofs
TEST_ROOTFS := $(BUILD)/rootfs-test.kilofs
BLOCKS ?= 2048
TEST_BLOCKS ?= 2048
OBJS := $(BUILD)/user_signal.o $(BUILD)/wall_clock.o $(BUILD)/fpu.o $(BUILD)/boot.o $(BUILD)/limine.o $(BUILD)/kernel.o $(BUILD)/console.o $(BUILD)/serial.o $(BUILD)/physical.o $(BUILD)/keyboard.o $(BUILD)/interrupt.o $(BUILD)/interrupt_stubs.o $(BUILD)/virtual.o $(BUILD)/heap.o $(BUILD)/tss.o $(BUILD)/process.o $(BUILD)/block.o $(BUILD)/boot_module.o $(BUILD)/ata_pio.o $(BUILD)/fat32_vfs.o $(BUILD)/ramfs.o $(BUILD)/vfs.o $(BUILD)/power.o $(BUILD)/ring3.o $(BUILD)/exec_args.o $(BUILD)/ring3_entry.o $(BUILD)/posix.o $(BUILD)/record_lock.o
.PHONY: all clean iso run run-fat32
all: $(BUILD)/kilons.elf
$(BUILD):
	mkdir -p $@
$(BUILD)/fpu.o: kernel/arch/amd64/fpu.c kernel/include/kilons/fpu.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/wall_clock.o: kernel/arch/amd64/wall_clock.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/boot.o: boot/amd64/entry.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@
$(BUILD)/limine.o: kernel/boot/limine.c kernel/include/kilons/limine.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/boot_module.o: kernel/devices/boot_module.c kernel/include/kilons/boot_module.h kernel/include/kilons/limine.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kernel.o: kernel/core/main.c kernel/include/kilons/version.h kernel/include/kilons/boot_module.h kernel/include/kilons/limine.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/console.o: kernel/drivers/console.c kernel/drivers/console_font.h kernel/include/kilons/limine.h | $(BUILD)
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
$(BUILD)/fat32.o: kernel/filesystem/fat32.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ramfs.o: kernel/filesystem/ramfs.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/vfs.o: kernel/filesystem/vfs/vfs.c include/dirent.h kernel/include/kilons/irq_guard.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/iso9660.o: kernel/filesystem/iso9660.c | $(BUILD)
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
$(BUILD)/kilons-test.iso: $(BUILD)/kilons-test.elf $(TEST_ROOTFS) tests/iso-hello.txt
$(BUILD)/kilons-test.iso: private IMAGE_ROOT := $(TEST_ROOTFS)
$(BUILD)/kilons-test.iso: private ISO_DIR := $(BUILD)/iso-test
$(BUILD)/kilons-ata.iso: private IMAGE_ROOT := $(ROOTFS)
$(BUILD)/kilons-ata.iso: private ISO_DIR := $(BUILD)/iso-ata
$(BUILD)/kilons-ata.iso: private LIMINE_CONFIG := boot/limine/persistent-test.conf
$(BUILD)/kilons-ata.iso: $(BUILD)/kilons.elf $(ROOTFS) boot/limine/persistent-test.conf
$(BUILD)/kilons.iso $(BUILD)/kilons-test.iso $(BUILD)/kilons-ata.iso: $(INITRAMFS_KILOFS) $(LIMINE_READY) $(LIMINE_CONFIG) kernel/drivers/console_font.LICENSE tools/unicode/UNICODE-LICENSE.txt Makefile
	@command -v xorriso >/dev/null || (echo 'xorriso is required' && exit 1)
	rm -rf -- $(ISO_DIR)
	mkdir -p $(ISO_LIMINE_DIR) $(ISO_BOOT_DIR) $(ISO_DIR)/EFI/BOOT
	$(OBJCOPY) --strip-debug $(filter %.elf,$^) $(ISO_KERNEL_IMAGE)
	cp $(LIMINE_CONFIG) $(ISO_LIMINE_DIR)/limine.conf
	cp $(LIMINE_BINARY)/LICENSE $(LIMINE_BINARY)/3RDPARTY.md $(ISO_LIMINE_DIR)/
	cp kernel/drivers/console_font.LICENSE $(ISO_BOOT_DIR)/console_font.LICENSE
	cp tools/unicode/UNICODE-LICENSE.txt $(ISO_BOOT_DIR)/unicode.LICENSE
	cp $(IMAGE_ROOT) $(ISO_ROOTFS_IMAGE)
	cp $(INITRAMFS_KILOFS) $(ISO_INITRAMFS_IMAGE)
	cp $(LIMINE_BINARY)/limine-bios.sys $(ISO_LIMINE_DIR)/limine-bios.sys
	cp $(LIMINE_BINARY)/limine-bios-cd.bin $(ISO_LIMINE_DIR)/limine-bios-cd.bin
	cp $(LIMINE_BINARY)/limine-uefi-cd.bin $(ISO_LIMINE_DIR)/limine-uefi-cd.bin
	cp $(LIMINE_BINARY)/BOOTX64.EFI $(ISO_DIR)/EFI/BOOT/BOOTX64.EFI
	$(if $(filter tests/iso-hello.txt,$^),cp tests/iso-hello.txt $(ISO_DIR)/HELLO.TXT)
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

$(BUILD)/exec_args.o: kernel/process/exec_args.c kernel/include/kilons/exec_args.h include/exec_limits.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ring3.o: kernel/arch/amd64/ring3.c include/signal_numbers.h kernel/include/kilons/exec_args.h kernel/include/kilons/memory.h include/exec_limits.h include/internet_socket.h include/local_socket.h include/posix_io.h kernel/include/kilons/posix.h kernel/include/kilons/process.h kernel/include/kilons/ring3.h kernel/include/kilons/user_signal.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ring3_entry.o: boot/amd64/ring3.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD)/record_lock.o: kernel/filesystem/vfs/record_lock.c kernel/include/kilons/record_lock.h include/record_lock.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/posix.o: private override CFLAGS += -Wframe-larger-than=4096
$(BUILD)/posix.o: kernel/arch/amd64/posix.c kernel/arch/amd64/local_socket.h kernel/arch/amd64/terminal.h include/fcntl_flags.h include/signal_numbers.h include/terminal.h kernel/include/kilons/record_lock.h include/record_lock.h include/sys/stat.h include/internet_socket.h include/local_socket.h include/posix_io.h include/uname_abi.h kernel/include/kilons/version.h kernel/include/kilons/posix.h kernel/include/kilons/process.h kernel/include/kilons/ring3.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

USER_CFLAGS := -ffunction-sections -fdata-sections -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -fno-pie -m64 -mno-red-zone -fno-asynchronous-unwind-tables -fno-unwind-tables -mno-avx -mno-mmx

# Hosted process-state regression. Outputs remain under build/ and are not shipped.
.PHONY: check
check: all
	$(CC) -std=c11 -Wall -Wextra -Werror -Ikernel/include -DKILONS_HOST_TEST tests/process_state_test.c kernel/process/process.c -o $(BUILD)/process_state_test
	./$(BUILD)/process_state_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_filesystem_block_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_filesystem_block_test
	./$(BUILD)/host_filesystem_block_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_vfs_path_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_vfs_path_test
	./$(BUILD)/host_vfs_path_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include -DKILONS_HOST_TEST tests/host_posix_io_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_posix_io_test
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

# Include kilofs in kernel binary. The normal boot path only mounts existing
# kilofs partitions read-only; no automatic format or disk writes.
KFS_KERNEL_OBJS := $(addprefix $(BUILD)/kfs_,$(addsuffix .o,disk alloc inode directory file vfs_adapter fsck block_adapter))
OBJS += $(KFS_KERNEL_OBJS)
$(BUILD)/kfs_%.o: kernel/filesystem/kilofs/%.c kernel/filesystem/kilofs/internal.h kernel/include/kilons/kilofs.h kernel/include/kilons/irq_guard.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/kilons.elf $(BUILD)/kilons-test.elf: $(KFS_KERNEL_OBJS)
.PHONY: check-vfs-kilofs
check-vfs-kilofs: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include tests/host_vfs_kilofs_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_vfs_kilofs_test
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
BASE_COMMANDS := basename cat chmod cksum clear cmp cp cut date df dirname echo env false \
	getconf head help id kill ln ls mkdir mkfifo mv printf pwd rm rmdir sleep sort \
	stat tail tee test touch true uname uniq wc
TEST_COMMANDS := intrcheck kregress posixcheck preempt usercheck
ifneq ($(sort $(BASE_COMMANDS) $(TEST_COMMANDS)),$(sort $(UTILITIES)))
$(error Classify each system/bin program in BASE_COMMANDS or TEST_COMMANDS)
endif
TEST_PROGRAMS := $(LEGACY) $(INIT_MAIN) ud divide $(TEST_COMMANDS)
GUI_PROGRAMS := kdesktop kgdemo kgterm kgfiles
BASE_PROGRAMS := pks $(BASE_COMMANDS) $(GUI_PROGRAMS)
BASE_ELFS := $(BUILD)/user_init.elf $(addprefix $(BUILD)/user_,$(addsuffix .elf,$(BASE_PROGRAMS)))
USER_ROOTFS_ELFS := $(BASE_ELFS) $(addprefix $(BUILD)/user_,$(addsuffix .elf,$(TEST_PROGRAMS)))
USER_LINK := -Wl,--gc-sections -nostdlib -static -no-pie -Wl,--build-id=none -Wl,-T,system/init/user.ld
USER_LIB := system/libc/ioctl.c system/libc/usage.c system/libc/setjmp.c system/libc/resource.c system/libc/signal.c system/libc/unistd.c system/libc/dirent.c system/libc/env.c system/libc/time.c system/libc/exec.c system/libc/io.c system/libc/ctype.c system/libc/string.c system/libc/alloc.c system/libc/stdlib.c system/libc/stdio.c system/libc/printf.c system/libc/exit.c system/libc/conf.c system/libc/path.c system/libc/fnmatch.c system/libc/glob.c system/libc/float.c system/libc/float_ext.c system/libc/math_basic.c system/libc/fenv.c system/libc/inet.c system/libc/netdb.c system/libc/socket.c system/libc/spawn.c system/libc/process.c system/libc/getopt.c system/libc/calendar.c system/libc/scanf.c system/libc/termios.c system/libc/locale.c system/libc/wchar.c
USER_HEADERS := include/usage_abi.h include/terminal.h include/io_limits.h include/signal_numbers.h include/fcntl_flags.h include/internet_socket.h include/local_socket.h include/posix_io.h include/uname_abi.h $(wildcard system/libc/include/bits/*.h) $(wildcard system/libc/include/netinet/*.h system/libc/include/arpa/*.h) include/dirent.h include/sys/stat.h include/sys/fb.h include/sys/input_event.h $(wildcard system/libc/*.h system/libc/include/*.h system/libc/include/sys/*.h)
USER_LIB_OBJS := $(patsubst system/libc/%.c,$(BUILD)/libc/%.o,$(USER_LIB))
USER_LIB_ASM := system/libc/signal_restore.S system/libc/setjmp_amd64.S
USER_LIB_ASM_OBJS := $(patsubst system/libc/%.S,$(BUILD)/libc/%.o,$(USER_LIB_ASM))
$(BUILD)/libc/%.o: system/libc/%.c $(USER_HEADERS) include/exec_limits.h include/record_lock.h | $(BUILD)
	mkdir -p $(BUILD)/libc
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -c $< -o $@
$(BUILD)/libc/%.o: system/libc/%.S | $(BUILD)
	mkdir -p $(BUILD)/libc
	$(CC) $(ASFLAGS) -c $< -o $@
$(BUILD)/libc.a: $(USER_LIB_OBJS) $(USER_LIB_ASM_OBJS)
	$(AR) rcs $@ $^
$(BUILD)/crt0.o: system/libc/crt0.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@

# Standalone AMD64 user development files. Install the actual declarations
# behind the in-tree forwarding headers, so no source checkout is required.
.PHONY: sysroot
sysroot: $(BUILD)/libc.a $(BUILD)/crt0.o $(BUILD)/libkilons-gui.a
	mkdir -p $(BUILD)/sysroot/usr/include/sys $(BUILD)/sysroot/usr/include/bits $(BUILD)/sysroot/usr/lib
	cp system/libc/include/*.h $(BUILD)/sysroot/usr/include/
	mkdir -p $(BUILD)/sysroot/usr/include/netinet $(BUILD)/sysroot/usr/include/arpa
	cp system/libc/include/netinet/*.h $(BUILD)/sysroot/usr/include/netinet/
	cp system/libc/include/arpa/*.h $(BUILD)/sysroot/usr/include/arpa/
	cp system/libc/include/sys/*.h $(BUILD)/sysroot/usr/include/sys/
	cp include/sys/fb.h include/sys/input_event.h $(BUILD)/sysroot/usr/include/sys/
	mkdir -p $(BUILD)/sysroot/usr/include/kilons/gui
	cp system/gui/graphics.h system/gui/protocol.h system/gui/client.h system/gui/keymap.h $(BUILD)/sysroot/usr/include/kilons/gui/
	cp include/sys/stat.h $(BUILD)/sysroot/usr/include/bits/
	cp include/dirent.h system/libc/time.h $(BUILD)/sysroot/usr/include/
	cp system/libc/env.h $(BUILD)/sysroot/usr/include/bits/env.h
	cp include/usage_abi.h include/resource_abi.h include/signal_numbers.h include/record_lock.h include/fcntl_flags.h include/internet_socket.h include/local_socket.h include/posix_io.h include/io_limits.h include/terminal.h include/uname_abi.h $(BUILD)/sysroot/usr/include/bits/
	cp $(BUILD)/libc.a $(BUILD)/libkilons-gui.a $(BUILD)/crt0.o system/init/user.ld $(BUILD)/sysroot/usr/lib/

.PHONY: check-sysroot
check-sysroot: sysroot
	$(CC) $(USER_CFLAGS) -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem "$(shell $(CC) -print-file-name=include)" -nostdlib -static -no-pie -Wl,--gc-sections,--build-id=none -Wl,-T,$(BUILD)/sysroot/usr/lib/user.ld system/bin/posixcheck.c $(BUILD)/sysroot/usr/lib/crt0.o $(BUILD)/sysroot/usr/lib/libc.a -o $(BUILD)/sysroot-posixcheck.elf
	$(CC) $(USER_CFLAGS) -nostdinc -isystem $(BUILD)/sysroot/usr/include -isystem "$(shell $(CC) -print-file-name=include)" -nostdlib -static -no-pie -Wl,--gc-sections,--build-id=none -Wl,-T,$(BUILD)/sysroot/usr/lib/user.ld system/bin/usercheck.c $(BUILD)/sysroot/usr/lib/crt0.o $(BUILD)/sysroot/usr/lib/libc.a -o $(BUILD)/sysroot-usercheck.elf

$(USER_ROOTFS_ELFS): $(USER_HEADERS) system/init/user.ld include/exec_limits.h include/record_lock.h
# All C user programs enter through crt0. The kernel supplies an aligned
# process stack, while a C function expects a return-address slot at entry.
# Calling a C _start directly can fault on aligned SSE stack stores.
$(addprefix $(BUILD)/user_,$(addsuffix .elf,$(LEGACY))): $(BUILD)/user_%.elf: system/init/%.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_execprobe.elf: kernel/include/kilons/version.h
$(addprefix $(BUILD)/user_,$(addsuffix .elf,$(INIT_MAIN))): $(BUILD)/user_%.elf: system/init/%.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_ud.elf: system/init/invalid_opcode.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_divide.elf: system/init/divide_fault.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_test.elf $(BUILD)/user_printf.elf: system/shell/builtins.c system/shell/shell.h
$(addprefix $(BUILD)/user_,$(addsuffix .elf,$(UTILITIES))): $(BUILD)/user_%.elf: system/bin/%.c $(wildcard system/bin/*.h) $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) system/bin/$*.c $(filter system/shell/%.c,$^) $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
$(BUILD)/user_init.elf: system/sbin/init.c $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
PKS_SRC := system/shell/trap.c system/shell/pks.c system/shell/script.c system/shell/arith.c system/shell/builtins.c
$(BUILD)/user_pks.elf: $(PKS_SRC) system/shell/shell.h $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) $(PKS_SRC) $(BUILD)/crt0.o $(BUILD)/libc.a -o $@
GUI_HEADERS := $(wildcard system/gui/*.h) include/sys/fb.h include/sys/input_event.h
$(BUILD)/gui/%.o: system/gui/%.c $(GUI_HEADERS) $(USER_HEADERS) kernel/drivers/console_font.h | $(BUILD)
	mkdir -p $(BUILD)/gui
	$(CC) $(USER_CFLAGS) -Isystem/libc/include -c $< -o $@
$(BUILD)/libkilons-gui.a: $(BUILD)/gui/graphics.o $(BUILD)/gui/client.o $(BUILD)/gui/keymap.o
	$(AR) rcs $@ $^
$(BUILD)/user_kdesktop.elf: system/gui/kdesktop.c system/gui/compositor.c $(GUI_HEADERS) $(BUILD)/libkilons-gui.a $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) system/gui/kdesktop.c system/gui/compositor.c $(BUILD)/crt0.o $(BUILD)/libkilons-gui.a $(BUILD)/libc.a -o $@
$(addprefix $(BUILD)/user_,kgdemo.elf kgterm.elf kgfiles.elf): $(BUILD)/user_%.elf: system/gui/%.c $(GUI_HEADERS) $(BUILD)/libkilons-gui.a $(BUILD)/crt0.o $(BUILD)/libc.a | $(BUILD)
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) $< $(BUILD)/crt0.o $(BUILD)/libkilons-gui.a $(BUILD)/libc.a -o $@

check: $(USER_ROOTFS_ELFS)
$(BUILD)/mkrootfs.kilofs: tools/mkrootfs.kilofs.c tools/kilofs_image.h $(KILOFS_SRCS) | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include $(KILOFS_SRCS) tools/mkrootfs.kilofs.c -o $@
# Three read-only images share one atomic construction and validation path.
# On-disk aliases point to an existing inode and retain their argv[0].
.PHONY: rootfs-kilofs test-rootfs-kilofs initramfs-kilofs FORCE
rootfs-kilofs: $(ROOTFS)
test-rootfs-kilofs: $(TEST_ROOTFS)
initramfs-kilofs: $(INITRAMFS_KILOFS)
GUI_FONTS := vendor/fonts/DejaVuSans.ttf vendor/fonts/DejaVuSans-Bold.ttf vendor/fonts/LICENSE.txt
FONT_INSTALL := /usr/share/fonts/DejaVuSans.ttf=+vendor/fonts/DejaVuSans.ttf \
	/usr/share/fonts/DejaVuSans-Bold.ttf=+vendor/fonts/DejaVuSans-Bold.ttf \
	/usr/share/fonts/LICENSE.txt=+vendor/fonts/LICENSE.txt
BASE_INSTALL := /sbin/init=$(BUILD)/user_init.elf /bin/sh=$(BUILD)/user_pks.elf \
	$(FONT_INSTALL) \
	/bin/pks=@/bin/sh $(foreach p,$(BASE_COMMANDS) $(GUI_PROGRAMS),/bin/$(p)=$(BUILD)/user_$(p).elf)
TEST_INSTALL := $(BASE_INSTALL) $(foreach p,$(TEST_PROGRAMS),/bin/$(p)=$(BUILD)/user_$(p).elf) \
	/bin/test19=@/bin/kregress /bin/stress=@/bin/kregress
$(ROOTFS): $(BASE_ELFS) $(GUI_FONTS)
$(ROOTFS): private ENTRIES := $(BASE_INSTALL)
$(ROOTFS): private CAPACITY := $(BLOCKS)
$(TEST_ROOTFS): $(USER_ROOTFS_ELFS) $(GUI_FONTS)
$(TEST_ROOTFS): private ENTRIES := $(TEST_INSTALL)
$(TEST_ROOTFS): private CAPACITY := $(TEST_BLOCKS)
$(INITRAMFS_KILOFS): $(BUILD)/user_init.elf $(BUILD)/user_pks.elf
$(INITRAMFS_KILOFS): private ENTRIES := /sbin/init=$(BUILD)/user_init.elf /bin/sh=$(BUILD)/user_pks.elf
$(INITRAMFS_KILOFS): private CAPACITY := $(INITRAMFS_BLOCKS)
FORCE:
$(ROOTFS) $(TEST_ROOTFS) $(INITRAMFS_KILOFS): $(BUILD)/mkrootfs.kilofs $(BUILD)/fsck.kilofs Makefile FORCE
	@set -eu; test ! -e "$@" || test -f "$@"; \
	if test -f "$@" && test ! -L "$@" && test -z "$(filter-out FORCE,$?)" && \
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
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_physical_test.c kernel/memory/physical.c -o $(BUILD)/host_p0_physical_test
	./$(BUILD)/host_p0_physical_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_vm_test.c kernel/memory/virtual.c kernel/process/user_signal.c -o $(BUILD)/host_p0_vm_test
	./$(BUILD)/host_p0_vm_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_heap_test.c kernel/memory/heap.c -o $(BUILD)/host_p0_heap_test
	./$(BUILD)/host_p0_heap_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_p0_process_test.c kernel/process/process.c -o $(BUILD)/host_p0_process_test
	./$(BUILD)/host_p0_process_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Ikernel/include -DKILONS_HOST_TEST tests/host_p0_syscalls_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_p0_syscalls_test
	./$(BUILD)/host_p0_syscalls_test

# Optional on a machine with QEMU and Limine ISO tooling. The hosted tests
# cannot verify real interrupts, CR3, ELFs or Limine module placement.
.PHONY: check-qemu-p0
check-qemu-p0: test-iso
	sh tests/qemu_p0_smoke.sh

# Optional hosted AddressSanitizer + UndefinedBehaviorSanitizer P0 suite.
# This is not a substitute for QEMU/real-CPU privilege and IRQ checks.
.PHONY: check-p0-sanitize
check-p0-sanitize:
	sh tests/p0_sanitize.sh

# Run the shell entry point against host process and filesystem adapters.
.PHONY: check-pks
check-pks: | $(BUILD)
	$(CC) -D_XOPEN_SOURCE=700 -std=c11 -O2 -Wall -Wextra -Werror $(PKS_SRC) -o $(BUILD)/host_pks
	python3 tests/host_pks_test.py $(BUILD)/host_pks

.PHONY: check-boot-root
check-boot-root: rootfs-kilofs test-rootfs-kilofs
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_boot_root_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_boot_root
	$(BUILD)/host_boot_root "$(ROOTFS)" base /bin/sh $(addprefix /bin/,$(BASE_PROGRAMS))
	$(BUILD)/host_boot_root "$(TEST_ROOTFS)" test /bin/sh $(addprefix /bin/,$(BASE_PROGRAMS) $(TEST_PROGRAMS) test19 stress)

.PHONY: check-initramfs
check-initramfs: initramfs-kilofs
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_initramfs_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_initramfs_test
	$(BUILD)/host_initramfs_test "$(INITRAMFS_KILOFS)"

.PHONY: check-boot-menu
check-boot-menu:
	python3 tests/check_limine_menu.py

.PHONY: check-boot-corrupt
check-boot-corrupt: initramfs-kilofs
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_boot_corrupt_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_boot_corrupt
	$(BUILD)/host_boot_corrupt "$(INITRAMFS_KILOFS)"

.PHONY: check-exec
check-exec: | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_exec_args_test.c kernel/process/exec_args.c -o $(BUILD)/host_exec_args
	$(BUILD)/host_exec_args
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Derrno=target_errno -Dexecv=target_execv -Dexecl=target_execl -Dexecle=target_execle -Dexeclp=target_execlp -Dexecve=target_execve -Dexecvp=target_execvp -Denviron=target_environ -Dgetenv=target_getenv -Dsetenv=target_setenv -Dunsetenv=target_unsetenv -Dputenv=target_putenv tests/host_exec_search_test.c system/libc/exec.c system/libc/env.c -o $(BUILD)/host_exec_search
	$(BUILD)/host_exec_search

.PHONY: check-core check-core-guest
check-core: all $(BUILD)/iso9660.o $(BUILD)/fat32.o check-console-input check check-exec check-pks check-p0 check-kilofs check-kilofs-fault check-vfs-kilofs check-boot-root check-initramfs check-boot-corrupt check-boot-menu check-sysroot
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
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_console_test.c kernel/drivers/framebuffer.c -o $(BUILD)/host_console_test
	$(BUILD)/host_console_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_keyboard_test.c kernel/drivers/input.c -o $(BUILD)/host_keyboard_test
	$(BUILD)/host_keyboard_test

$(BUILD)/user_signal.o: kernel/process/user_signal.c kernel/include/kilons/user_signal.h include/signal_numbers.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/ring3.o: kernel/include/kilons/user_signal.h

$(OBJS) $(BUILD)/test-kernel.o $(BUILD)/test-ring3.o: Makefile
-include $(wildcard $(BUILD)/*.d)

# Hosted tests of the actual target libc implementations.
.PHONY: check-libc-local check-ata
check-libc-local: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -fno-builtin -ffunction-sections -fdata-sections -Isystem/libc/include tests/host_math_test.c system/libc/math_basic.c system/libc/fenv.c -Wl,--gc-sections -o $(BUILD)/host_math_test
	$(BUILD)/host_math_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -fno-builtin -ffunction-sections -fdata-sections -Isystem/libc/include tests/host_float_extended_test.c system/libc/float.c system/libc/float_ext.c system/libc/printf.c -Wl,--gc-sections -ldl -o $(BUILD)/host_float_extended_test
	$(BUILD)/host_float_extended_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Isystem/libc/include tests/host_setjmp_test.c system/libc/setjmp.c system/libc/setjmp_amd64.S -o $(BUILD)/host_setjmp_test
	$(BUILD)/host_setjmp_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -fno-builtin -ffunction-sections -fdata-sections -Isystem/libc/include tests/host_float_test.c system/libc/float.c system/libc/float_ext.c system/libc/fenv.c system/libc/printf.c system/libc/scanf.c -Wl,--gc-sections -o $(BUILD)/host_float_test
	$(BUILD)/host_float_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -fno-builtin -ffunction-sections -fdata-sections -Isystem/libc/include tests/host_utf8_test.c system/libc/locale.c system/libc/wchar.c system/libc/printf.c system/libc/ctype.c system/libc/float.c system/libc/float_ext.c -Wl,--gc-sections -o $(BUILD)/host_utf8_test
	$(BUILD)/host_utf8_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -fno-builtin -ffunction-sections -fdata-sections -Isystem/libc/include tests/host_netdb_test.c system/libc/inet.c system/libc/netdb.c -Wl,--gc-sections -o $(BUILD)/host_netdb_test
	$(BUILD)/host_netdb_test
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
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel/include tests/host_persistent_root_test.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_persistent_root
	@set -eu; dir=$$(mktemp -d); trap 'rm -rf -- "$$dir"' EXIT; \
		cp -- "$(ROOTFS)" "$$dir/disk.kilofs"; \
		$(BUILD)/host_persistent_root "$$dir/disk.kilofs"
check-core: check-persistent-root

# Run the real AMD64 crt0 and diagnostic C entry on the host with syscall
# stubs. This catches misaligned C entry even when QEMU is unavailable.
.PHONY: check-entry-abi
check-entry-abi: $(BUILD)/crt0.o
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) system/init/execprobe.c tests/host_entry_stubs.c $(BUILD)/crt0.o -o $(BUILD)/host_execprobe_entry
	$(BUILD)/host_execprobe_entry
	$(CC) $(USER_CFLAGS) -Isystem/libc/include $(USER_LINK) tests/host_entry_abi.c tests/host_entry_stubs.c $(BUILD)/crt0.o -o $(BUILD)/host_entry_abi
	env -i KILONS_ENTRY_TEST=ok $(BUILD)/host_entry_abi argument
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
check-cpu-usage: | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -Derrno=kilons_test_errno -Isystem/libc/include tests/host_usage_test.c system/libc/usage.c -o $(BUILD)/host_usage_test
	$(BUILD)/host_usage_test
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
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_graphics_devices_test.c kernel/drivers/framebuffer.c kernel/drivers/input.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_graphics_devices_test
	$(BUILD)/host_graphics_devices_test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -DKILONS_HOST_TEST -Ikernel/include tests/host_desktop_syscalls_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c kernel/drivers/framebuffer.c kernel/drivers/input.c kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_desktop_syscalls_test
	$(BUILD)/host_desktop_syscalls_test
check-core: check-graphics-devices

.PHONY: check-gui
check-gui: sysroot | $(BUILD)
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror tests/host_gui_test.c system/gui/graphics.c system/gui/client.c system/gui/compositor.c system/gui/keymap.c -o $(BUILD)/host_gui_test
	$(BUILD)/host_gui_test
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -idirafter include tests/host_desktop_test.c system/gui/graphics.c system/gui/client.c system/gui/compositor.c -o $(BUILD)/host_desktop_test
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
	$(CC) $(GUI_SAN_FLAGS) -idirafter include tests/host_desktop_test.c system/gui/graphics.c system/gui/client.c system/gui/compositor.c -o $(BUILD)/host_desktop_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_desktop_sanitize
	$(CC) $(GUI_SAN_FLAGS) -DKILONS_HOST_TEST -Ikernel/include tests/host_graphics_devices_test.c kernel/drivers/framebuffer.c kernel/drivers/input.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_graphics_devices_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_graphics_devices_sanitize
	$(CC) $(GUI_SAN_FLAGS) -DKILONS_HOST_TEST -Ikernel/include tests/host_desktop_syscalls_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c kernel/drivers/framebuffer.c kernel/drivers/input.c kernel/filesystem/vfs/record_lock.c kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/devices/block.c $(KILOFS_SRCS) kernel/filesystem/kilofs/block_adapter.c -o $(BUILD)/host_desktop_syscalls_sanitize
	$(GUI_SAN_ENV) $(BUILD)/host_desktop_syscalls_sanitize

check-desktop-guest: iso
	python3 tests/qemu_desktop_test.py $(BUILD)/kilons.iso

# Run real desktop and client processes with temporary host device files.
.PHONY: check-desktop-host
check-desktop-host: | $(BUILD)
	mkdir -p $(BUILD)/host-gui
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -D_GNU_SOURCE -DKG_HOST_TEST -DKG_APP_DIR='"$(abspath $(BUILD))/host-gui/"' -idirafter include system/gui/kdesktop.c system/gui/compositor.c system/gui/graphics.c system/gui/client.c tests/host_gui_socket.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect -o $(BUILD)/host-gui/kdesktop
	@set -e; for app in kgterm kgfiles kgdemo; do \
	  $(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -D_GNU_SOURCE -DKG_HOST_TEST -idirafter include system/gui/$$app.c system/gui/graphics.c system/gui/client.c system/gui/keymap.c tests/host_gui_socket.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect -o $(BUILD)/host-gui/$$app; \
	done
	$(CC) -std=c11 -O2 -g -Wall -Wextra -Werror -D_GNU_SOURCE -DKG_HOST_TEST -idirafter include tests/host_gui_clipboard_test.c system/gui/graphics.c system/gui/client.c tests/host_gui_socket.c -Wl,--wrap=socket,--wrap=bind,--wrap=connect -o $(BUILD)/host-gui/clipboard-test
	python3 tests/host_desktop_integration.py $(abspath $(BUILD)/host-gui)
check-core: check-desktop-host
