#include <kilons/smp_topology.h>
#include <kilons/limine.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Simulated physical memory, also used by the boot-probe adapter below. */
static uint8_t arena[0x8000];
static uint8_t *rsdp, *rsdt, *xsdt, *madt;
static struct smp_topology topology;
static const void *provided_rsdp;
static struct limine_memmap_entry region = { 0x100, sizeof(arena) - 0x100, LIMINE_MEMMAP_ACPI_RECLAIMABLE };
static struct limine_memmap_entry *entries[] = { &region };
static struct limine_memmap_response memory_map = { 0, 1, entries };

const void *limine_rsdp_address(void) { return provided_rsdp; }
uint64_t memory_hhdm_offset(void) { return (uint64_t)(uintptr_t)arena; }
void *memory_phys_ptr(uint64_t address) {
    return address < sizeof(arena) ? arena + address : NULL;
}
static const void *map_fixture(void *context, uint64_t address, size_t size) {
    (void)context;
    if (address >= sizeof(arena) || size > sizeof(arena) - address) return NULL;
    return arena + address;
}
static void put16(uint8_t *p, uint16_t n) {
    p[0] = (uint8_t)n; p[1] = (uint8_t)(n >> 8);
}
static void put32(uint8_t *p, uint32_t n) {
    put16(p, (uint16_t)n); put16(p + 2, (uint16_t)(n >> 16));
}
static void put64(uint8_t *p, uint64_t n) {
    put32(p, (uint32_t)n); put32(p + 4, (uint32_t)(n >> 32));
}
static void fix_sum(uint8_t *p, size_t size, size_t field) {
    p[field] = 0;
    uint8_t sum = 0;
    for (size_t i = 0; i < size; ++i) sum = (uint8_t)(sum + p[i]);
    p[field] = (uint8_t)(0u - sum);
}
static void table_header(uint8_t *p, const char *sig, uint32_t size) {
    memset(p, 0, size);
    memcpy(p, sig, 4);
    put32(p + 4, size);
    p[8] = 1;
}
static void finish_table(uint8_t *p) {
    uint32_t size = (uint32_t)p[4] | (uint32_t)p[5] << 8 |
                    (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
    fix_sum(p, size, 9);
}
static void append(uint8_t *p, size_t *off, const uint8_t *record, size_t size) {
    memcpy(p + *off, record, size);
    *off += size;
}
static void make_fixture(void) {
    memset(arena, 0, sizeof(arena));
    rsdp = arena + 0x100;
    rsdt = arena + 0x2000;
    madt = arena + 0x3000;
    xsdt = arena + 0x5000;
    size_t off = 44;
    const uint8_t cpu0[] = {0,8,0,0,1,0,0,0};
    const uint8_t cpu1[] = {0,8,1,1,0,0,0,0};
    const uint8_t x2online[] = {9,16,0,0,0x23,1,0,0,2,0,0,0,4,1,0,0};
    const uint8_t x2enabled[] = {9,16,0,0,0x24,1,0,0,1,0,0,0,5,1,0,0};
    const uint8_t io[] = {1,12,3,0,0,0,0xc0,0xfe,0,0,0,0};
    const uint8_t iso[] = {2,10,0,9,20,0,0,0,0x0f,0};
    const uint8_t nmi[] = {3,8,0x0f,0,21,0,0,0};
    const uint8_t local[] = {4,6,0xff,0x05,0,1};
    const uint8_t local2[] = {10,12,0x0f,0,4,1,0,0,0,0,0,0};
    const uint8_t override[] = {5,12,0,0,0,0,0xe0,0xfe,1,0,0,0};
    const uint8_t unknown[] = {0x80,3,0x42};
    table_header(madt, "APIC", 44);
    put32(madt + 36, 0xfee00000u);
    put32(madt + 40, 1);
    append(madt,&off,cpu0,sizeof(cpu0)); append(madt,&off,cpu1,sizeof(cpu1));
    append(madt,&off,x2online,sizeof(x2online)); append(madt,&off,x2enabled,sizeof(x2enabled));
    append(madt,&off,io,sizeof(io)); append(madt,&off,iso,sizeof(iso));
    append(madt,&off,nmi,sizeof(nmi)); append(madt,&off,local,sizeof(local));
    append(madt,&off,local2,sizeof(local2)); append(madt,&off,override,sizeof(override));
    append(madt,&off,unknown,sizeof(unknown));
    put32(madt + 4, (uint32_t)off); finish_table(madt);
    table_header(rsdt, "RSDT", 40); put32(rsdt + 36, 0x3000); finish_table(rsdt);
    table_header(xsdt, "XSDT", 44); put64(xsdt + 36, 0x3000); finish_table(xsdt);
    memcpy(rsdp, "RSD PTR ", 8); rsdp[15] = 2;
    put32(rsdp + 16, 0x2000); put32(rsdp + 20, 36); put64(rsdp + 24, 0x5000);
    fix_sum(rsdp, 20, 8); fix_sum(rsdp, 36, 32);
    provided_rsdp = rsdp;
}
static void check_topology(void) {
    assert(topology.cpu_count == 4 && topology.enabled_count == 2);
    assert(topology.cpus[0].apic_id == 0 && !topology.cpus[0].x2apic);
    assert(topology.cpus[1].flags == 0);
    assert(topology.cpus[2].apic_id == 0x123 && topology.cpus[2].acpi_uid == 0x104);
    assert(topology.cpus[2].flags == SMP_CPU_ONLINE_CAPABLE && topology.cpus[2].x2apic);
    assert(topology.lapic_address == UINT64_C(0x1fee00000) && topology.madt_flags == 1);
    assert(topology.ioapic_count == 1 && topology.ioapics[0].id == 3);
    assert(topology.ioapics[0].address == 0xfec00000 && topology.ioapics[0].gsi_base == 0);
    assert(topology.override_count == 1 && topology.overrides[0].source == 9);
    assert(topology.overrides[0].gsi == 20 && topology.overrides[0].flags == 15);
    assert(topology.nmi_source_count == 1 && topology.nmi_sources[0].gsi == 21);
    assert(topology.local_nmi_count == 2 && topology.local_nmis[0].acpi_uid == SMP_NMI_ALL_CPUS);
    assert(topology.local_nmis[0].lint == 1 && topology.local_nmis[1].acpi_uid == 0x104);
}
static enum smp_acpi_result discover(void) {
    return smp_acpi_discover(rsdp, 36, map_fixture, NULL, &topology);
}
static void test_discovery(void) {
    make_fixture();
    assert(discover() == SMP_ACPI_OK); check_topology();
    /* The RSDT remains usable if XSDT or its extended RSDP checksum is bad. */
    xsdt[9] ^= 1;
    assert(discover() == SMP_ACPI_OK); check_topology();
    make_fixture(); rsdp[32] ^= 1;
    assert(discover() == SMP_ACPI_OK); check_topology();
    make_fixture(); rsdp[15] = 0; fix_sum(rsdp, 20, 8);
    assert(smp_acpi_discover(rsdp, 20, map_fixture, NULL, &topology) == SMP_ACPI_OK);
    check_topology();
    make_fixture(); rsdp[8] ^= 1;
    assert(discover() == SMP_ACPI_INVALID && topology.cpu_count == 0);
    make_fixture(); put64(xsdt + 36, UINT64_MAX - 2); finish_table(xsdt);
    put32(rsdp + 16, 0); fix_sum(rsdp, 20, 8); fix_sum(rsdp, 36, 32);
    assert(discover() == SMP_ACPI_NOT_FOUND && topology.cpu_count == 0);
    make_fixture(); madt[9] ^= 1;
    assert(discover() == SMP_ACPI_INVALID && topology.cpu_count == 0);
    make_fixture(); put32(xsdt + 4, 43); finish_table(xsdt);
    put32(rsdp + 16, 0); fix_sum(rsdp, 20, 8); fix_sum(rsdp, 36, 32);
    assert(discover() == SMP_ACPI_INVALID);
}
static void test_madt_validation(void) {
    make_fixture();
    uint8_t unaligned[512];
    size_t size = madt[4];
    memcpy(unaligned + 1, madt, size);
    assert(smp_madt_parse(unaligned + 1, size, &topology) == SMP_ACPI_OK); check_topology();
    assert(smp_madt_parse(madt, size - 1, &topology) == SMP_ACPI_INVALID);
    assert(smp_madt_parse(NULL, 0, &topology) == SMP_ACPI_INVALID);
    assert(smp_madt_parse(madt, size, NULL) == SMP_ACPI_INVALID);
    const uint8_t types[] = {0,1,2,3,4,5,9,10};
    const uint8_t minima[] = {8,12,10,8,6,12,16,12};
    uint8_t buffer[8192];
    for (size_t i = 0; i < sizeof(types); ++i) {
        table_header(buffer, "APIC", 44 + minima[i] - 1);
        buffer[44] = types[i]; buffer[45] = (uint8_t)(minima[i] - 1);
        finish_table(buffer);
        assert(smp_madt_parse(buffer, 44 + minima[i] - 1, &topology) == SMP_ACPI_INVALID);
    }
    make_fixture(); madt[45] = 0; finish_table(madt);
    assert(smp_madt_parse(madt, size, &topology) == SMP_ACPI_INVALID && topology.cpu_count == 0);
    make_fixture(); madt[45] = 255; finish_table(madt);
    assert(smp_madt_parse(madt, size, &topology) == SMP_ACPI_INVALID);
    make_fixture(); madt[54] = 0; finish_table(madt);
    assert(smp_madt_parse(madt, size, &topology) == SMP_ACPI_INVALID);
    make_fixture(); madt[55] = 0; finish_table(madt);
    assert(smp_madt_parse(madt, size, &topology) == SMP_ACPI_INVALID);
    table_header(buffer, "APIC", 44 + 16 * (SMP_MAX_CPUS + 1));
    for (uint32_t i = 0; i <= SMP_MAX_CPUS; ++i) {
        uint8_t *p = buffer + 44 + i * 16;
        p[0] = 9; p[1] = 16; put32(p + 4, i); put32(p + 8, 1); put32(p + 12, i);
    }
    finish_table(buffer);
    assert(smp_madt_parse(buffer, 44 + 16 * (SMP_MAX_CPUS + 1), &topology) == SMP_ACPI_LIMIT);
    assert(topology.cpu_count == 0);
}
static void test_boot_probe(void) {
    make_fixture();
    assert(smp_topology_probe(&memory_map) == SMP_ACPI_OK);
    const struct smp_topology *found = smp_topology_get();
    assert(found && found->cpu_count == 4 && found->enabled_count == 2);
    region.type = LIMINE_MEMMAP_RESERVED;
    assert(smp_topology_probe(&memory_map) == SMP_ACPI_INVALID && !smp_topology_get());
    region.type = LIMINE_MEMMAP_ACPI_NVS;
    assert(smp_topology_probe(&memory_map) == SMP_ACPI_OK);
    region.type = LIMINE_MEMMAP_RESERVED_MAPPED;
    assert(smp_topology_probe(&memory_map) == SMP_ACPI_OK);
    region.type = LIMINE_MEMMAP_ACPI_RECLAIMABLE;
    provided_rsdp = NULL;
    assert(smp_topology_probe(&memory_map) == SMP_ACPI_NOT_FOUND && !smp_topology_get());
    make_fixture();
    assert(smp_topology_probe(NULL) == SMP_ACPI_INVALID && !smp_topology_get());
}
int main(void) {
    test_discovery(); test_madt_validation(); test_boot_probe();
    puts("SMP ACPI MADT host tests passed");
    return 0;
}
