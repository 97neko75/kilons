/* Run from the repository root
 * gcc -std=c11 -O2 -g -Wall -Wextra -Werror -DKILONS_NVME_TEST \
 *   -Ikernel/include tests/host_nvme_test.c kernel/devices/nvme.c \
 *   kernel/devices/block.c -o /tmp/kilons-nvme-test && /tmp/kilons-nvme-test
 */
#include <kilons/nvme.h>
#include <kilons/pci.h>
#include <kilons/block.h>
#include <kilons/vm.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define PAGE 4096u
#define DMA_BASE UINT64_C(0x100000)
#define BAR_BASE UINT64_C(0x80000000)
#define NSID 7u
#define SECTORS (UINT64_C(1) << 32 | UINT64_C(1024))
struct command {
    uint8_t opcode, flags;
    uint16_t cid;
    uint32_t nsid;
    uint64_t reserved, metadata, prp1, prp2;
    uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
};
struct completion { uint32_t result, reserved; uint16_t head, sqid, cid, status; };
_Static_assert(sizeof(struct command) == 64 && sizeof(struct completion) == 16, "wire layout");
struct queue {
    uint64_t sq, cq;
    unsigned depth, sq_head, cq_tail, phase;
};
enum fault { NONE, DROP, BAD_CID, STATUS_ERROR };
struct hardware {
    uint32_t regs[0x1100 / 4];
    struct queue q[2];
    uint16_t pci_command;
    unsigned stride, map_calls, maps, allocations, freed, writes, reads, flushes, admin;
    unsigned fail_map_call, fail_alloc_after, alloc_attempts, tick_step;
    size_t map_size;
    bool mapped, fail_alloc, stuck_disable, stall_enable, bad_format, bad_metadata, bad_protection, readonly, native4k;
    enum fault next_fault;
    uint8_t disk[2][PAGE];
};
static struct hardware hw;
_Alignas(PAGE) static uint8_t pages[32][PAGE];
static bool page_used[32];
static uint64_t ticks;
static const struct pci_device device = {
    .address = {0, 1, 0}, .vendor_id = 0x1234, .device_id = 0x5678,
    .class_code = PCI_CLASS_STORAGE, .subclass = 8, .interface = 2, .pcie = true
};
static void init(void) {
    memset(&hw, 0, sizeof(hw)); memset(page_used, 0, sizeof(page_used));
    hw.stride = 16; hw.tick_step = 1; hw.pci_command = 1;
    hw.regs[0] = 15u | (2u << 24); /* 16 entries and a one-second ready timeout */
    hw.regs[1] = (1u << 5) | 2u; /* NVM command set and 16-byte stride */
    for (unsigned i = 0; i < BLOCK_SECTOR_SIZE; ++i) {
        hw.disk[0][i] = (uint8_t)i; hw.disk[1][i] = (uint8_t)(i ^ 0x5a);
    }
    ticks = 0;
    block_init();
}
static void put32(uint8_t *p, uint32_t v) {
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24);
}
static void put64(uint8_t *p, uint64_t v) { put32(p,(uint32_t)v); put32(p+4,(uint32_t)(v>>32)); }
uint64_t interrupt_ticks(void) { ticks += hw.tick_step; return ticks; }
uint64_t page_alloc(void) {
    if (hw.fail_alloc && hw.alloc_attempts++ >= hw.fail_alloc_after) return 0;
    for (unsigned i = 0; i < 32; ++i) if (!page_used[i]) {
        page_used[i] = true; ++hw.allocations;
        memset(pages[i], 0xcc, PAGE);
        return DMA_BASE + (uint64_t)i * PAGE;
    }
    return 0;
}
void *memory_phys_ptr(uint64_t phys) {
    if (phys < DMA_BASE || (phys - DMA_BASE) % PAGE || (phys - DMA_BASE) / PAGE >= 32) return NULL;
    unsigned i = (unsigned)((phys - DMA_BASE) / PAGE);
    return page_used[i] ? pages[i] : NULL;
}
bool page_free(uint64_t phys) {
    assert(!(hw.regs[0x1c / 4] & 1u)); /* Never free DMA while the controller is ready. */
    assert(memory_phys_ptr(phys));
    page_used[(phys - DMA_BASE) / PAGE] = false; ++hw.freed; return true;
}
uint16_t pci_read16(struct pci_address a, uint16_t off) {
    assert(a.bus == 0 && a.device == 1 && a.function == 0 && off == 4);
    return hw.pci_command;
}
void pci_write16(struct pci_address a, uint16_t off, uint16_t value) {
    assert(a.bus == 0 && a.device == 1 && a.function == 0 && off == 4);
    hw.pci_command = value;
}
bool pci_enable(const struct pci_device *d, uint16_t bits) {
    assert(d == &device); hw.pci_command |= bits; return true;
}
struct pci_bar pci_get_bar(const struct pci_device *d, unsigned index) {
    assert(d == &device && index == 0);
    return (struct pci_bar){PCI_BAR_MEM32, BAR_BASE, false};
}
void *vm_ioremap(uint64_t phys, size_t length) {
    assert(phys == BAR_BASE && !hw.mapped);
    ++hw.map_calls;
    if (hw.fail_map_call == hw.map_calls) return NULL;
    assert(length == PAGE || length == 0x1000 + 3 * hw.stride + 4);
    hw.mapped = true; hw.map_size = length; ++hw.maps; return &hw;
}
bool vm_iounmap(void *p, size_t length) {
    assert(p == &hw && hw.mapped && length == hw.map_size);
    hw.mapped = false; --hw.maps; return true;
}
uint32_t nvme_test_read32(void *p, size_t offset) {
    assert(p == &hw && hw.mapped && offset % 4 == 0 && offset < hw.map_size);
    assert(offset / 4 < sizeof(hw.regs) / sizeof(hw.regs[0]));
    return hw.regs[offset / 4];
}
static void admin_command(struct command *cmd) {
    ++hw.admin;
    switch (cmd->opcode) {
    case 6: {
        uint8_t *data = memory_phys_ptr(cmd->prp1); assert(data && !cmd->prp2);
        memset(data, 0, PAGE);
        if (cmd->cdw10 == 1) {
            assert(!cmd->nsid); put32(data + 516, 1);
        } else {
            assert(cmd->cdw10 == 0 && cmd->nsid == NSID);
            put64(data, SECTORS); put64(data + 8, SECTORS);
            data[128 + 2] = hw.bad_format ? 11 : hw.native4k ? 12 : 9;
            if (hw.bad_metadata) data[128] = 8;
            if (hw.bad_protection) data[29] = 1;
            if (hw.readonly) data[99] = 1;
        }
        break;
    }
    case 9: assert(cmd->cdw10 == 7 && cmd->cdw11 == 0); break;
    case 5:
        assert((cmd->cdw10 & 0xffffu) == 1 && cmd->cdw11 == 1 && cmd->prp1);
        hw.q[1].cq = cmd->prp1; hw.q[1].depth = (cmd->cdw10 >> 16) + 1; hw.q[1].phase = 1;
        break;
    case 1:
        assert((cmd->cdw10 & 0xffffu) == 1 && cmd->cdw11 == (1u | 1u << 16));
        assert(hw.q[1].cq && hw.q[1].depth == (cmd->cdw10 >> 16) + 1);
        hw.q[1].sq = cmd->prp1; break;
    default: assert(!"unexpected admin command");
    }
}
static void io_command(struct command *cmd) {
    assert(cmd->nsid == NSID && cmd->cdw12 == 0 && !cmd->prp2);
    if (cmd->opcode == 0) {
        assert(!cmd->prp1 && !cmd->cdw10 && !cmd->cdw11); ++hw.flushes; return;
    }
    uint64_t lba = (uint64_t)cmd->cdw10 | (uint64_t)cmd->cdw11 << 32;
    assert(lba == 3 || lba == (UINT64_C(1) << 32) + 3);
    uint8_t *data = memory_phys_ptr(cmd->prp1); assert(data);
    unsigned index = lba == 3 ? 0 : 1;
    unsigned bytes=hw.native4k?PAGE:BLOCK_SECTOR_SIZE;
    if (cmd->opcode == 1) { memcpy(hw.disk[index], data, bytes); ++hw.writes; }
    else { assert(cmd->opcode == 2); memcpy(data, hw.disk[index], bytes); ++hw.reads; }
}
static void ring(unsigned qid, unsigned tail) {
    struct queue *q = &hw.q[qid];
    struct command *sq = memory_phys_ptr(q->sq);
    struct completion *cq = memory_phys_ptr(q->cq);
    assert(sq && cq && q->depth >= 2 && tail == (q->sq_head + 1) % q->depth);
    struct command cmd = sq[q->sq_head]; q->sq_head = tail;
    enum fault fault = qid ? hw.next_fault : NONE;
    if (qid) hw.next_fault = NONE;
    if (!qid) admin_command(&cmd);
    else if (fault != STATUS_ERROR) io_command(&cmd);
    if (fault == DROP) return;
    struct completion *entry = &cq[q->cq_tail];
    entry->result = 0; entry->head = (uint16_t)q->sq_head;
    entry->sqid = (uint16_t)qid; entry->cid = (uint16_t)(cmd.cid + (fault == BAD_CID));
    entry->status = (uint16_t)(q->phase | (fault == STATUS_ERROR ? 2 : 0));
    if (++q->cq_tail == q->depth) { q->cq_tail = 0; q->phase ^= 1; }
}
void nvme_test_write32(void *p, size_t offset, uint32_t value) {
    assert(p == &hw && hw.mapped && offset % 4 == 0 && offset < hw.map_size);
    if (offset >= 0x1000) {
        assert((offset - 0x1000) % hw.stride == 0);
        unsigned db = (unsigned)((offset - 0x1000) / hw.stride);
        assert(db < 4);
        if (!(db & 1)) ring(db / 2, value);
        else assert(value < hw.q[db / 2].depth);
        return;
    }
    assert(offset / 4 < sizeof(hw.regs) / sizeof(hw.regs[0]));
    hw.regs[offset / 4] = value;
    if (offset == 0x14) {
        if (value & 1u) {
            assert((value & 0x00ff0000u) == 0x00460000u);
            assert(hw.pci_command & PCI_COMMAND_BUS_MASTER);
            if (hw.stall_enable) return;
            struct queue *q = &hw.q[0];
            q->depth = (hw.regs[0x24 / 4] & 0xfffu) + 1;
            q->sq = hw.regs[0x28 / 4] | (uint64_t)hw.regs[0x2c / 4] << 32;
            q->cq = hw.regs[0x30 / 4] | (uint64_t)hw.regs[0x34 / 4] << 32;
            q->phase = 1; hw.regs[0x1c / 4] = 1;
        } else if (!hw.stuck_disable) hw.regs[0x1c / 4] = 0;
    }
}
static void test_rw(void) {
    init(); int id = nvme_register(&device, NSID, true); assert(id >= 0 && hw.admin == 5);
    assert(nvme_register(&device, NSID, true) < 0);
    uint64_t sectors; bool writable;
    assert(block_info(id, &sectors, &writable) && sectors == SECTORS && writable);
    uint8_t in[512], out[512];
    assert(block_read(id, 3, out) && !memcmp(out, hw.disk[0], 512));
    for (unsigned i = 0; i < sizeof(in); ++i) in[i] = (uint8_t)(i ^ 0xa5);
    uint64_t high = (UINT64_C(1) << 32) + 3;
    assert(block_write(id, high, in) && hw.writes == 1 && hw.flushes == 0);
    assert(block_flush(id) && hw.flushes == 1);
    for (unsigned i = 0; i < 35; ++i) assert(block_read(id, high, out) && !memcmp(in, out, 512));
    assert(!block_read(id, SECTORS, out) && !block_write(id, SECTORS, in));
    assert(hw.writes == 1 && hw.reads == 36);
    hw.next_fault = STATUS_ERROR; memset(out, 0x55, sizeof(out));
    assert(!block_read(id, 3, out) && out[0] == 0x55);
    assert(block_read(id, 3, out));
}
static void test_readonly(void) {
    init(); hw.readonly = true;
    int id = nvme_register(&device, NSID, false); assert(id >= 0);
    uint64_t n; bool writable; uint8_t buf[512];
    assert(block_info(id, &n, &writable) && !writable);
    assert(block_read(id, 3, buf) && !block_write(id, 3, buf) && !block_flush(id));
    assert(!hw.writes && !hw.flushes);
}
static void test_native4k(void) {
    init();hw.native4k=true;
    int id=nvme_register(&device,NSID,true);assert(id>=0);
    uint64_t n;bool writable;
    assert(block_info(id,&n,&writable) && n==SECTORS*8 && writable);
    assert(block_native_sector_size(id)==4096);
    memset(hw.disk[0],0x7b,PAGE);
    uint8_t in[512],out[512];memset(in,0x32,sizeof in);
    assert(block_write(id,3*8+2,in) && block_read(id,3*8+2,out));
    assert(!memcmp(in,out,sizeof in) && block_flush(id));
    for(unsigned i=0;i<PAGE;i++)assert(hw.disk[0][i]==(i>=1024 && i<1536?0x32:0x7b));
}
static void test_bad_formats(void) {
    for (unsigned i = 0; i < 4; ++i) {
        init();
        hw.bad_format = i == 0; hw.bad_metadata = i == 1;
        hw.bad_protection = i == 2; hw.readonly = i == 3;
        assert(nvme_register(&device, NSID, true) < 0);
        assert(hw.freed == hw.allocations && !hw.mapped && !(hw.pci_command & PCI_COMMAND_BUS_MASTER));
    }
}
static void test_init_failures(void) {
    init(); assert(nvme_register(&device, 0, true) < 0 && !hw.map_calls);
    hw.fail_map_call = 2; assert(nvme_register(&device, NSID, true) < 0 && !hw.mapped);
    init(); hw.fail_alloc = true; hw.fail_alloc_after = 3;
    assert(nvme_register(&device, NSID, true) < 0);
    assert(hw.allocations == 3 && hw.freed == 3 && !hw.mapped);
    init(); hw.stall_enable = true; hw.tick_step = 100;
    assert(nvme_register(&device, NSID, true) < 0 && hw.freed == hw.allocations && !hw.mapped);
    init(); hw.regs[1] &= ~(1u << 5);
    assert(nvme_register(&device, NSID, true) < 0 && !hw.allocations && !hw.mapped);
    init(); hw.regs[1] |= 1u << 16; /* 4 KiB pages unsupported. */
    assert(nvme_register(&device, NSID, true) < 0 && !hw.allocations && !hw.mapped);
    init(); hw.regs[0] &= ~0xffffu; /* Queue depth one is unusable. */
    assert(nvme_register(&device, NSID, true) < 0 && !hw.allocations && !hw.mapped);
}
static bool dummy_read(void *ctx, uint64_t lba, uint8_t out[512]) {
    (void)ctx; (void)lba; (void)out; return false;
}
static void test_queue_limits(void) {
    init();
    hw.regs[0] = 1u | (2u << 24); /* Minimum valid queue depth. */
    hw.regs[1] = (1u << 5) | 15u; hw.stride = 4u << 15;
    hw.regs[0x14 / 4] = 1; hw.regs[0x1c / 4] = 1; /* Firmware left it enabled. */
    int id = nvme_register(&device, NSID, true); assert(id >= 0);
    uint8_t buf[512];
    for (unsigned i = 0; i < 10; ++i) assert(block_read(id, 3, buf));
    assert(block_flush(id) && hw.flushes == 1);
}
static void test_block_table_full(void) {
    init(); struct block_device block = {1, dummy_read, NULL, NULL};
    unsigned count = 0;
    while (block_register(&block) >= 0) { ++count; assert(count < 100); }
    assert(count && nvme_register(&device, NSID, true) < 0);
    assert(hw.freed == hw.allocations && !hw.mapped);
}
static void test_timeout(void) {
    init(); int id = nvme_register(&device, NSID, true); assert(id >= 0);
    uint8_t buf[512]; memset(buf, 0x33, sizeof(buf));
    hw.next_fault = DROP; hw.tick_step = 100;
    assert(!block_write(id, 3, buf)); /* Completion lost after a possible write. */
    assert(hw.writes == 1 && hw.freed == hw.allocations && !hw.mapped);
    assert(!block_write(id, 3, buf) && !block_flush(id) && hw.writes == 1);
}
static void test_quarantine(void) {
    init(); int id = nvme_register(&device, NSID, true); assert(id >= 0);
    uint8_t buf[512]; hw.next_fault = BAD_CID; hw.stuck_disable = true; hw.tick_step = 100;
    assert(!block_read(id, 3, buf));
    assert(hw.freed == 0 && hw.mapped && !(hw.pci_command & PCI_COMMAND_BUS_MASTER));
    assert(!block_read(id, 3, buf) && nvme_register(&device, NSID, true) < 0);
}
static void test_spin_bound(void) {
    init(); int id = nvme_register(&device, NSID, false); assert(id >= 0);
    uint8_t buf[512]; hw.next_fault = DROP; hw.tick_step = 0;
    assert(!block_read(id, 3, buf)); /* Timer stopped, polling still terminates. */
    assert(hw.freed == hw.allocations && !hw.mapped);
}
static void run(const char *name, void (*test)(void)) {
    pid_t child = fork(); assert(child >= 0);
    if (!child) { test(); _exit(0); }
    int status; assert(waitpid(child, &status, 0) == child);
    if (!WIFEXITED(status) || WEXITSTATUS(status)) {
        fprintf(stderr, "NVMe test failed: %s\n", name); assert(0);
    }
}
int main(void) {
    run("read/write/flush", test_rw); run("read-only", test_readonly); run("native 4Kn",test_native4k);
    run("namespace formats", test_bad_formats); run("initialization failures", test_init_failures);
    run("queue limits", test_queue_limits); run("full block table", test_block_table_full);
    run("timeout", test_timeout); run("DMA quarantine", test_quarantine); run("spin bound", test_spin_bound);
    puts("NVMe host tests passed"); return 0;
}
