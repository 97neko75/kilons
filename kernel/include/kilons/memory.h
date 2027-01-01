#ifndef KILONS_MEMORY_H
#define KILONS_MEMORY_H
#include <stdint.h>
#include <stdbool.h>
#define PAGE_SIZE 4096ULL
struct limine_memmap_response;
struct limine_module_response;
bool memory_init(const struct limine_memmap_response *memmap,
                 const struct limine_module_response *modules,
                 uint64_t kernel_phys_start, uint64_t kernel_phys_end,
                 uint64_t hhdm_offset);
uint64_t memory_hhdm_offset(void);
void *memory_phys_ptr(uint64_t phys);
/* Physical ranges are half-open. Alignment is a power of two in pages.
 * All pages in a contiguous allocation must be freed together or separately
 * after their mapping claims have been released. */
struct memory_stats {
    uint64_t firmware_usable_pages, metadata_pages, managed_pages;
    uint64_t free_pages, allocated_pages, mapped_pages, highest_address;
    uint32_t regions;
};
void memory_get_stats(struct memory_stats *out);
uint64_t page_alloc_contiguous(uint64_t pages,uint64_t alignment_pages,uint64_t max_phys_exclusive);
uint64_t page_alloc_below(uint64_t max_phys_exclusive);
bool page_free_contiguous(uint64_t phys,uint64_t pages);
uint64_t page_alloc(void); /* physical address, zero on failure */
bool page_free(uint64_t phys);
/* Single-owner VM mapping claims. A mapped frame cannot be freed or mapped
 * a second time until the claim is explicitly released. UP only. */
bool page_claim_mapping(uint64_t phys);
bool page_release_mapping(uint64_t phys);
bool page_is_mapped(uint64_t phys);
/* Tests whether an aligned physical frame is currently allocator-owned. */
bool page_is_allocated(uint64_t phys);
/* Atomically check that all page-table frames are allocated and have no
 * user mapping claim. Batches the allocator lock for page-table validation. */
bool page_tables_valid(const uint64_t *frames, unsigned count);
uint32_t memory_free_pages(void);
/* Expensive full-frame allocator invariant audit; use at startup/tests. */
bool memory_validate(void);
#endif
