#ifndef KILONS_PCI_H
#define KILONS_PCI_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#define PCI_MAX_DEVICES 256U
#define PCI_CLASS_STORAGE 0x01U
#define PCI_CLASS_NETWORK 0x02U
#define PCI_CLASS_SERIAL_BUS 0x0cU
#define PCI_COMMAND_IO 0x0001U
#define PCI_COMMAND_MEMORY 0x0002U
#define PCI_COMMAND_BUS_MASTER 0x0004U
struct pci_address { uint8_t bus,device,function; };
struct pci_device {
    struct pci_address address;
    uint16_t vendor_id,device_id;
    uint8_t class_code,subclass,interface,revision,header_type;
    bool pcie;
};
enum pci_bar_kind { PCI_BAR_NONE, PCI_BAR_IO, PCI_BAR_MEM32, PCI_BAR_MEM64 };
struct pci_bar { enum pci_bar_kind kind; uint64_t address; bool prefetchable; };
/* Configuration mechanism 1, segment zero. BAR addresses are assigned by
 * firmware. Reading a BAR never changes its value or probes a live device. */
void pci_scan(void);
size_t pci_device_count(void);
bool pci_scan_truncated(void);
const struct pci_device *pci_device_at(size_t index);
const struct pci_device *pci_find_class(uint8_t class_code,uint8_t subclass,uint8_t interface,
                                         size_t occurrence);
uint32_t pci_read32(struct pci_address,uint16_t offset);
uint16_t pci_read16(struct pci_address,uint16_t offset);
void pci_write16(struct pci_address,uint16_t offset,uint16_t value);
/* Atomically modify the command word without touching W1C status bits.
 * The readback must reflect every requested change. */
bool pci_update_command(struct pci_address,uint16_t clear_bits,uint16_t set_bits);
bool pci_enable(const struct pci_device *,uint16_t command_bits);
struct pci_bar pci_get_bar(const struct pci_device *,unsigned index);
#ifdef KILONS_PCI_TEST
uint32_t pci_test_read32(uint32_t address);
void pci_test_write16(uint32_t address,uint16_t value);
#endif
#endif
