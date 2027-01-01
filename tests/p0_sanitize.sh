#!/bin/sh
# Hosted P0 sanitizers: exercises core C code, not CPU privilege transitions.
set -eu
CC=${SANITIZER_CC:-gcc}
command -v "$CC" >/dev/null 2>&1 || { echo "Need $CC for P0 sanitizers" >&2; exit 77; }
mkdir -p build/sanitize
FLAGS='-std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -DKILONS_HOST_TEST -Ikernel/include'
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1}
export UBSAN_OPTIONS=${UBSAN_OPTIONS:-halt_on_error=1}
"$CC" $FLAGS -pthread tests/host_p0_physical_test.c kernel/memory/physical.c -o build/sanitize/physical
build/sanitize/physical
"$CC" $FLAGS tests/host_p0_vm_test.c kernel/memory/virtual.c kernel/process/user_signal.c -o build/sanitize/vm
build/sanitize/vm
"$CC" $FLAGS -pthread tests/host_p0_heap_test.c kernel/memory/heap.c -o build/sanitize/heap
build/sanitize/heap
"$CC" $FLAGS tests/host_p0_process_test.c kernel/process/process.c -o build/sanitize/process
build/sanitize/process
"$CC" $FLAGS tests/host_p0_syscalls_test.c tests/host_posix_support.c kernel/process/process.c kernel/arch/amd64/posix.c kernel/net/*.c kernel/filesystem/vfs/record_lock.c \
  kernel/filesystem/vfs/vfs.c kernel/filesystem/ramfs.c kernel/filesystem/fat32_vfs.c kernel/filesystem/exfat_vfs.c kernel/filesystem/iso9660_vfs.c \
  kernel/devices/block.c kernel/filesystem/kilofs/disk.c \
  kernel/filesystem/kilofs/alloc.c kernel/filesystem/kilofs/inode.c \
  kernel/filesystem/kilofs/directory.c kernel/filesystem/kilofs/file.c \
  kernel/filesystem/kilofs/vfs_adapter.c kernel/filesystem/kilofs/fsck.c \
  kernel/filesystem/kilofs/block_adapter.c -o build/sanitize/syscalls
build/sanitize/syscalls
KILOFS_SRCS='kernel/filesystem/kilofs/disk.c kernel/filesystem/kilofs/alloc.c kernel/filesystem/kilofs/inode.c kernel/filesystem/kilofs/directory.c kernel/filesystem/kilofs/file.c kernel/filesystem/kilofs/vfs_adapter.c kernel/filesystem/kilofs/fsck.c'
"$CC" $FLAGS $KILOFS_SRCS tests/host_kilofs_test.c -o build/sanitize/kilofs
build/sanitize/kilofs
"$CC" $FLAGS $KILOFS_SRCS tests/host_kilofs_indirect_test.c -o build/sanitize/kilofs_indirect
build/sanitize/kilofs_indirect
"$CC" $FLAGS $KILOFS_SRCS tests/host_kilofs_fault_test.c -o build/sanitize/kilofs_fault
build/sanitize/kilofs_fault
"$CC" $FLAGS $KILOFS_SRCS tests/host_kilofs_groups_test.c -o build/sanitize/kilofs_groups
build/sanitize/kilofs_groups
"$CC" $FLAGS $KILOFS_SRCS tests/host_kilofs_stress_test.c -o build/sanitize/kilofs_stress
build/sanitize/kilofs_stress
"$CC" $FLAGS -D_POSIX_C_SOURCE=200809L -D_XOPEN_SOURCE=700 system/shell/pksh.c system/shell/script.c \
    system/shell/arith.c system/shell/trap.c system/shell/builtins.c \
    system/shell/commands.c system/shell/completion.c -o build/sanitize/host_pksh
python3 tests/host_pksh_test.py build/sanitize/host_pksh
echo "P0/POSIX/KILOFS $CC ASan/UBSan hosted suite: PASS"
