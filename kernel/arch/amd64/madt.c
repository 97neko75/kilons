#include <kilons/smp_topology.h>

#define ACPI_HEADER_SIZE 36u
#define ACPI_MAX_TABLE_SIZE (1024u * 1024u)
#define ACPI_MAX_RSDP_SIZE 4096u

static uint16_t read16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8);
}
static uint32_t read32(const uint8_t *p) {
    return (uint32_t)read16(p) | (uint32_t)read16(p + 2) << 16;
}
static uint64_t read64(const uint8_t *p) {
    return (uint64_t)read32(p) | (uint64_t)read32(p + 4) << 32;
}
static bool signature(const uint8_t *p, const char *s, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (p[i] != (uint8_t)s[i]) return false;
    return true;
}
static bool checksum(const uint8_t *p, size_t n) {
    uint8_t sum = 0;
    for (size_t i = 0; i < n; ++i) sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}
static void clear_topology(struct smp_topology *out) {
    uint8_t *p = (uint8_t *)out;
    for (size_t i = 0; i < sizeof(*out); ++i) p[i] = 0;
}
static enum smp_acpi_result fail(struct smp_topology *out, enum smp_acpi_result result) {
    clear_topology(out);
    return result;
}
static enum smp_acpi_result add_cpu(struct smp_topology *out, uint32_t uid,
                                    uint32_t id, uint32_t flags, bool x2apic) {
    for (uint32_t i = 0; i < out->cpu_count; ++i)
        if (out->cpus[i].apic_id == id || out->cpus[i].acpi_uid == uid)
            return SMP_ACPI_INVALID;
    if (out->cpu_count == SMP_MAX_CPUS) return SMP_ACPI_LIMIT;
    struct smp_cpu *cpu = &out->cpus[out->cpu_count++];
    cpu->acpi_uid = uid;
    cpu->apic_id = id;
    cpu->flags = flags;
    cpu->x2apic = x2apic;
    if (flags & SMP_CPU_ENABLED) ++out->enabled_count;
    return SMP_ACPI_OK;
}

enum smp_acpi_result smp_madt_parse(const void *table, size_t available,
                                    struct smp_topology *out) {
    if (!out) return SMP_ACPI_INVALID;
    clear_topology(out);
    if (!table || available < 44) return SMP_ACPI_INVALID;
    const uint8_t *p = table;
    uint32_t length = read32(p + 4);
    if (!signature(p, "APIC", 4) || length < 44 ||
        length > ACPI_MAX_TABLE_SIZE || length > available || !checksum(p, length))
        return SMP_ACPI_INVALID;
    out->lapic_address = read32(p + 36);
    out->madt_flags = read32(p + 40);
    bool address_override = false;
    for (size_t off = 44; off < length;) {
        if (length - off < 2) return fail(out, SMP_ACPI_INVALID);
        const uint8_t *e = p + off;
        uint8_t size = e[1];
        if (size < 2 || size > length - off) return fail(out, SMP_ACPI_INVALID);
        enum smp_acpi_result result = SMP_ACPI_OK;
        switch (e[0]) {
        case 0:
            if (size < 8) return fail(out, SMP_ACPI_INVALID);
            result = add_cpu(out, e[2], e[3], read32(e + 4), false);
            break;
        case 1: {
            if (size < 12) return fail(out, SMP_ACPI_INVALID);
            for (uint32_t i = 0; i < out->ioapic_count; ++i)
                if (out->ioapics[i].id == e[2] || out->ioapics[i].address == read32(e + 4))
                    return fail(out, SMP_ACPI_INVALID);
            if (out->ioapic_count == SMP_MAX_IOAPICS) return fail(out, SMP_ACPI_LIMIT);
            struct smp_ioapic *io = &out->ioapics[out->ioapic_count++];
            io->id = e[2];
            io->address = read32(e + 4);
            io->gsi_base = read32(e + 8);
            break;
        }
        case 2: {
            if (size < 10) return fail(out, SMP_ACPI_INVALID);
            for (uint32_t i = 0; i < out->override_count; ++i)
                if (out->overrides[i].bus == e[2] && out->overrides[i].source == e[3])
                    return fail(out, SMP_ACPI_INVALID);
            if (out->override_count == SMP_MAX_OVERRIDES) return fail(out, SMP_ACPI_LIMIT);
            struct smp_irq_override *iso = &out->overrides[out->override_count++];
            iso->bus = e[2];
            iso->source = e[3];
            iso->gsi = read32(e + 4);
            iso->flags = read16(e + 8);
            break;
        }
        case 3: {
            if (size < 8) return fail(out, SMP_ACPI_INVALID);
            if (out->nmi_source_count == SMP_MAX_NMI_SOURCES) return fail(out, SMP_ACPI_LIMIT);
            struct smp_nmi_source *nmi = &out->nmi_sources[out->nmi_source_count++];
            nmi->flags = read16(e + 2);
            nmi->gsi = read32(e + 4);
            break;
        }
        case 4:
        case 10: {
            bool x2 = e[0] == 10;
            if (size < (x2 ? 12 : 6)) return fail(out, SMP_ACPI_INVALID);
            uint8_t lint = e[x2 ? 8 : 5];
            if (lint > 1) return fail(out, SMP_ACPI_INVALID);
            if (out->local_nmi_count == SMP_MAX_LOCAL_NMIS) return fail(out, SMP_ACPI_LIMIT);
            struct smp_local_nmi *nmi = &out->local_nmis[out->local_nmi_count++];
            nmi->acpi_uid = x2 ? read32(e + 4) : (e[2] == 0xff ? SMP_NMI_ALL_CPUS : e[2]);
            nmi->flags = read16(e + (x2 ? 2 : 3));
            nmi->lint = lint;
            break;
        }
        case 5:
            if (size < 12 || address_override) return fail(out, SMP_ACPI_INVALID);
            address_override = true;
            out->lapic_address = read64(e + 4);
            break;
        case 9:
            if (size < 16) return fail(out, SMP_ACPI_INVALID);
            result = add_cpu(out, read32(e + 12), read32(e + 4), read32(e + 8), true);
            break;
        default:
            /* Skip newer or platform-specific records using their declared size. */
            break;
        }
        if (result != SMP_ACPI_OK) return fail(out, result);
        off += size;
    }
    if (!out->cpu_count) return fail(out, SMP_ACPI_INVALID);
    return SMP_ACPI_OK;
}

static const uint8_t *map_table(uint64_t address, smp_acpi_map_fn map, void *context,
                                const char *sig, uint32_t *length) {
    if (!address) return NULL;
    const uint8_t *p = map(context, address, ACPI_HEADER_SIZE);
    if (!p || !signature(p, sig, 4)) return NULL;
    uint32_t n = read32(p + 4);
    if (n < ACPI_HEADER_SIZE || n > ACPI_MAX_TABLE_SIZE || n > UINT64_MAX - address)
        return NULL;
    p = map(context, address, n);
    if (!p || !checksum(p, n)) return NULL;
    *length = n;
    return p;
}
static enum smp_acpi_result discover_root(uint64_t address, bool xsdt,
        smp_acpi_map_fn map, void *context, struct smp_topology *out) {
    uint32_t length;
    const uint8_t *root = map_table(address, map, context, xsdt ? "XSDT" : "RSDT", &length);
    size_t stride = xsdt ? 8 : 4;
    if (!root || (length - ACPI_HEADER_SIZE) % stride) return SMP_ACPI_INVALID;
    for (size_t off = ACPI_HEADER_SIZE; off < length; off += stride) {
        uint64_t child = xsdt ? read64(root + off) : read32(root + off);
        if (!child || child > UINT64_MAX - ACPI_HEADER_SIZE) continue;
        const uint8_t *header = map(context, child, ACPI_HEADER_SIZE);
        if (!header || !signature(header, "APIC", 4)) continue;
        uint32_t madt_length;
        const uint8_t *madt = map_table(child, map, context, "APIC", &madt_length);
        if (!madt) return SMP_ACPI_INVALID;
        return smp_madt_parse(madt, madt_length, out);
    }
    return SMP_ACPI_NOT_FOUND;
}

enum smp_acpi_result smp_acpi_discover(const void *rsdp, size_t available,
        smp_acpi_map_fn map, void *context, struct smp_topology *out) {
    if (!out) return SMP_ACPI_INVALID;
    clear_topology(out);
    if (!rsdp || !map || available < 20) return SMP_ACPI_INVALID;
    const uint8_t *r = rsdp;
    if (!signature(r, "RSD PTR ", 8) || !checksum(r, 20)) return SMP_ACPI_INVALID;
    enum smp_acpi_result extended = SMP_ACPI_NOT_FOUND;
    if (r[15] >= 2 && available >= 36) {
        uint32_t n = read32(r + 20);
        if (n >= 36 && n <= ACPI_MAX_RSDP_SIZE && n <= available && checksum(r, n)) {
            uint64_t xsdt = read64(r + 24);
            if (xsdt) {
                extended = discover_root(xsdt, true, map, context, out);
                if (extended == SMP_ACPI_OK) return extended;
            }
        }
    }
    uint32_t rsdt = read32(r + 16);
    if (rsdt) {
        enum smp_acpi_result result = discover_root(rsdt, false, map, context, out);
        if (result == SMP_ACPI_OK) return result;
        clear_topology(out);
        return result == SMP_ACPI_NOT_FOUND ? extended : result;
    }
    clear_topology(out);
    return extended;
}
