#!/bin/sh
# Hosted tests for the v0.6 driver and protocol code. CPU/PCI I/O is mocked.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc=${SANITIZER_CC:-gcc}
command -v "$cc" >/dev/null 2>&1 || { echo "Missing compiler: $cc" >&2; exit 77; }
flags="-std=c11 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer -fsanitize=address,undefined -fno-pie -no-pie -Ikernel/include"
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0:halt_on_error=1}
export UBSAN_OPTIONS=${UBSAN_OPTIONS:-halt_on_error=1}
run_test() {
    name=$1
    shift
    "$cc" $flags "$@" -o "$tmp/$name"
    "$tmp/$name"
}
run_test network tests/host_network_test.c kernel/net/*.c
run_test e1000 -DKILONS_HOST_TEST -DKILONS_PCI_TEST -DKILONS_E1000_TEST tests/host_e1000_test.c kernel/devices/e1000.c kernel/devices/pci.c
run_test pci -DKILONS_HOST_TEST -DKILONS_PCI_TEST tests/host_pci_test.c kernel/devices/pci.c
run_test ahci -DKILONS_HOST_TEST -DKILONS_AHCI_TEST tests/host_ahci_test.c kernel/devices/ahci.c kernel/devices/block.c
run_test nvme -DKILONS_HOST_TEST -DKILONS_NVME_TEST tests/host_nvme_test.c kernel/devices/nvme.c kernel/devices/block.c
run_test xhci -DKILONS_XHCI_TEST -DXHCI_POLL_LIMIT=4096 tests/host_xhci_test.c kernel/devices/xhci.c
run_test hid -DKILONS_HOST_TEST tests/host_usb_hid_test.c kernel/devices/usb_hid.c
run_test usb -DKILONS_HOST_TEST tests/host_usb_host_test.c kernel/devices/usb_host.c kernel/devices/usb_hid.c kernel/devices/usb_msc.c kernel/devices/block.c
run_test usb-msc tests/host_usb_msc_test.c kernel/devices/usb_msc.c kernel/devices/block.c
run_test topology tests/host_smp_topology_test.c kernel/arch/amd64/madt.c kernel/arch/amd64/smp_topology.c
run_test smp -DKILONS_HOST_TEST -DKILONS_SMP_TEST tests/host_smp_work_test.c kernel/arch/amd64/smp.c
echo "v0.6 hosted driver and protocol ASan/UBSan suite: PASS"
