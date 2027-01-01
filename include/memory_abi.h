#ifndef KILONS_MEMORY_ABI_H
#define KILONS_MEMORY_ABI_H
#include <stdint.h>
#define KILONS_SYS_MEMORY_INFO 629
/* Counters are in 4 KiB frames except highest_address and fault counts. */
struct kilons_memory_info {
    uint64_t firmware_usable_pages, metadata_pages, managed_pages;
    uint64_t free_pages, allocated_pages, mapped_pages, highest_address;
    uint64_t regions, demand_pages, cow_faults, cow_copies;
};
#endif
