#ifndef KILONS_BOOT_MODULE_H
#define KILONS_BOOT_MODULE_H
#include <stdbool.h>
/* Read-only block device backed by a Limine module named "rootfs". */
int boot_module_register_rootfs(void);
bool boot_module_persistent_requested(void);
bool boot_module_desktop_requested(void);
#endif
