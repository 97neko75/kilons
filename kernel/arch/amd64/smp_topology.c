#include <kilons/smp_topology.h>
#include <kilons/limine.h>
#include <kilons/memory.h>

static struct smp_topology topology;
static bool ready;

static bool acpi_mapped_type(uint64_t type) {
    return type == LIMINE_MEMMAP_ACPI_RECLAIMABLE || type == LIMINE_MEMMAP_ACPI_NVS ||
           type == LIMINE_MEMMAP_RESERVED_MAPPED;
}

/* Limine base revision 6 maps these ACPI regions in the HHDM. Never read a
 * firmware-provided physical address outside the mapped memory map. */
static const void *map_acpi(void *context, uint64_t address, size_t size) {
    const struct limine_memmap_response *map = context;
    if (!map || !map->entries || map->entry_count > 4096 || !size ||
        size > UINT64_MAX - address) return NULL;
    uint64_t end = address + size;
    uint64_t offset = memory_hhdm_offset();
    if (end - 1 > UINT64_MAX - offset) return NULL;
    uint64_t cursor = address;
    while (cursor < end) {
        uint64_t next = cursor;
        for (uint64_t i = 0; i < map->entry_count; ++i) {
            const struct limine_memmap_entry *entry = map->entries[i];
            if (!entry || !entry->length || entry->base > UINT64_MAX - entry->length)
                return NULL;
            uint64_t entry_end = entry->base + entry->length;
            if (entry->base >= end || entry_end <= cursor) continue;
            if (!acpi_mapped_type(entry->type)) return NULL;
            if (entry->base <= cursor && entry_end > next) next = entry_end;
        }
        if (next == cursor) return NULL;
        cursor = next;
    }
    return memory_phys_ptr(address);
}

static void cpuid(uint32_t leaf, uint32_t subleaf, uint32_t *a, uint32_t *b,
                  uint32_t *c, uint32_t *d) {
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(subleaf));
}
static bool current_apic_id(uint32_t *id) {
    uint32_t a, b, c, d;
    cpuid(0, 0, &a, &b, &c, &d);
    uint32_t max_leaf = a;
    const uint32_t topology_leaves[] = { 0x1f, 0x0b };
    for (size_t i = 0; i < sizeof(topology_leaves) / sizeof(topology_leaves[0]); ++i) {
        if (max_leaf < topology_leaves[i]) continue;
        cpuid(topology_leaves[i], 0, &a, &b, &c, &d);
        if ((b & 0xffffu) && ((c >> 8) & 0xffu)) {
            *id = d;
            return true;
        }
    }
    if (max_leaf >= 1) {
        cpuid(1, 0, &a, &b, &c, &d);
        if (d & (1u << 9)) {
            *id = b >> 24;
            return true;
        }
    }
    return false;
}

enum smp_acpi_result smp_topology_probe(const struct limine_memmap_response *map) {
    ready = false;
    const void *provided = limine_rsdp_address();
    if (!provided) return SMP_ACPI_NOT_FOUND;
    uint64_t virtual_address = (uint64_t)(uintptr_t)provided;
    uint64_t offset = memory_hhdm_offset();
    if (virtual_address < offset) return SMP_ACPI_INVALID;
    uint64_t physical = virtual_address - offset;
    const uint8_t *rsdp = map_acpi((void *)map, physical, 20);
    if (!rsdp) return SMP_ACPI_INVALID;
    size_t available = 20;
    if (rsdp[15] >= 2) {
        const uint8_t *extended = map_acpi((void *)map, physical, 36);
        if (extended) {
            uint32_t length = (uint32_t)extended[20] | (uint32_t)extended[21] << 8 |
                              (uint32_t)extended[22] << 16 | (uint32_t)extended[23] << 24;
            if (length >= 36 && length <= 4096 && map_acpi((void *)map, physical, length))
                available = length;
        }
    }
    enum smp_acpi_result result = smp_acpi_discover(rsdp, available, map_acpi,
                                                    (void *)map, &topology);
    if (result == SMP_ACPI_OK) {
        topology.bsp_id_valid = current_apic_id(&topology.bsp_apic_id);
        ready = true;
    }
    return result;
}

const struct smp_topology *smp_topology_get(void) {
    return ready ? &topology : NULL;
}
