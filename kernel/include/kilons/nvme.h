#ifndef KILONS_NVME_H
#define KILONS_NVME_H

#include <stdbool.h>
#include <stdint.h>

struct pci_device;

/* Explicitly take ownership of one PCI NVMe controller and register one
 * namespace. Call after pci_scan(), block_init(), and MMIO mapping init.
 * Returns a block ID or -1. A controller can be registered only once.
 * The namespace must use 512-byte or 4096-byte LBAs without metadata or protection.
 * When writable is true, block_write() and block_flush() are available.
 * Writes and flushes occur only when explicitly requested through the block API.
 * Polling uses a single outstanding command and a coherent physical DMA page.
 * Requires identity-addressable DMA without an IOMMU. */
int nvme_register(const struct pci_device *device, uint32_t namespace_id, bool writable);

#endif
