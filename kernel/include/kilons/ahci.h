#ifndef KILONS_AHCI_H
#define KILONS_AHCI_H
#include <stdbool.h>
#include <stdint.h>
#include <kilons/pci.h>

struct ahci_identify {
    uint64_t sectors;             /* native logical sectors */
    unsigned sector_size;
    bool lba48,flush,flush_ext;
    char model[41];
};

/* Decode an ATA IDENTIFY DEVICE page. Accept 512-byte and 4096-byte logical sectors. */
bool ahci_decode_identify(const uint8_t data[512],struct ahci_identify *info);

/* Explicitly claim one AHCI PCI port and register it with the block layer.
 * Returns its block ID or -1. No discovery, registration, or writes run at boot.
 * The default registration is read-only. The writable variant also requires
 * an advertised FLUSH CACHE command. A registered port remains owned by the
 * driver for the lifetime of the block device. Re-registering it fails.
 * Commands are polled and serialized per port. A failed command takes the
 * port offline; a timed-out write must be treated as having unknown outcome. */
int ahci_register_block(const struct pci_device *controller,unsigned port);
int ahci_register_writable_block(const struct pci_device *controller,unsigned port);
#endif
