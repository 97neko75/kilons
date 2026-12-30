#ifndef KILONS_RAM_OVERLAY_H
#define KILONS_RAM_OVERLAY_H
#include <stdint.h>
/* Volatile copy-on-write view of a reserved boot module. One instance. */
int ram_overlay_register(const void *image, uint64_t bytes);
#endif
