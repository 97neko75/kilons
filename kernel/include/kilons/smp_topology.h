#ifndef KILONS_SMP_TOPOLOGY_H
#define KILONS_SMP_TOPOLOGY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Discovery only. None of these entries imply that an AP has been started. */
#define SMP_MAX_CPUS 256u
#define SMP_MAX_IOAPICS 32u
#define SMP_MAX_OVERRIDES 64u
#define SMP_MAX_NMI_SOURCES 64u
#define SMP_MAX_LOCAL_NMIS 256u
#define SMP_CPU_ENABLED 1u
#define SMP_CPU_ONLINE_CAPABLE 2u
#define SMP_NMI_ALL_CPUS UINT32_MAX

struct smp_cpu {
    uint32_t acpi_uid, apic_id, flags;
    bool x2apic;
};
struct smp_ioapic {
    uint32_t address, gsi_base;
    uint8_t id;
};
struct smp_irq_override {
    uint32_t gsi;
    uint16_t flags;
    uint8_t bus, source;
};
struct smp_nmi_source {
    uint32_t gsi;
    uint16_t flags;
};
struct smp_local_nmi {
    uint32_t acpi_uid;
    uint16_t flags;
    uint8_t lint;
};
struct smp_topology {
    uint64_t lapic_address;
    uint32_t madt_flags;
    uint32_t cpu_count, enabled_count, ioapic_count, override_count;
    uint32_t nmi_source_count, local_nmi_count;
    /* Set by the boot probe, when CPUID exposes an APIC ID. */
    uint32_t bsp_apic_id;
    bool bsp_id_valid;
    struct smp_cpu cpus[SMP_MAX_CPUS];
    struct smp_ioapic ioapics[SMP_MAX_IOAPICS];
    struct smp_irq_override overrides[SMP_MAX_OVERRIDES];
    struct smp_nmi_source nmi_sources[SMP_MAX_NMI_SOURCES];
    struct smp_local_nmi local_nmis[SMP_MAX_LOCAL_NMIS];
};

enum smp_acpi_result {
    SMP_ACPI_OK,
    SMP_ACPI_NOT_FOUND,
    SMP_ACPI_INVALID,
    SMP_ACPI_LIMIT
};

/* The mapper must return a readable span of exactly the requested size or NULL.
 * The caller retains ownership of all input memory. */
typedef const void *(*smp_acpi_map_fn)(void *context, uint64_t address, size_t size);
enum smp_acpi_result smp_madt_parse(const void *table, size_t available,
                                    struct smp_topology *out);
enum smp_acpi_result smp_acpi_discover(const void *rsdp, size_t available,
                                      smp_acpi_map_fn map, void *context,
                                      struct smp_topology *out);

struct limine_memmap_response;
enum smp_acpi_result smp_topology_probe(const struct limine_memmap_response *map);
const struct smp_topology *smp_topology_get(void);

#endif
