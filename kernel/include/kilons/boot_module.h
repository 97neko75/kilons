#ifndef KILONS_BOOT_MODULE_H
#define KILONS_BOOT_MODULE_H
#include <stdbool.h>
#include <stdint.h>
/* Read-only block device backed by a Limine module named "rootfs". */
int boot_module_register_rootfs(void);
bool boot_module_persistent_requested(void);
bool boot_module_desktop_requested(void);
bool boot_module_verbose_requested(void);
bool boot_module_large_console_requested(void);
bool boot_module_test_storage_requested(void);
enum boot_disk_kind { BOOT_DISK_NONE, BOOT_DISK_AHCI, BOOT_DISK_NVME };
enum boot_disk_kind boot_module_disk_kind(void);
unsigned boot_module_disk_partition(void);
bool boot_module_disk_writable(void);
bool boot_module_ram_requested(void);
int boot_module_register_ram_root(void);
bool boot_module_installer_requested(void);
int boot_module_register_install_source(void);
/* 0 means absent, 1 valid, -1 malformed or ambiguous. UUID uses GPT byte order. */
int boot_module_root_uuid(uint8_t out[16]);
#endif
