#include <kilons/nvme.h>
#include <kilons/block.h>
#include <kilons/interrupt.h>
#include <kilons/memory.h>
#include <kilons/pci.h>
#include <kilons/vm.h>
#include <stddef.h>

/* PCIe NVMe, NVM command set, 4 KiB pages, polled single-command queues.
 * No DMA address translation is available on this kernel. */
#define NVME_MAX_CONTROLLERS 4u
#define NVME_QUEUE_DEPTH 16u
#define NVME_PAGE 4096u
#define NVME_REG_CAP 0x00u
#define NVME_REG_CC 0x14u
#define NVME_REG_CSTS 0x1cu
#define NVME_REG_AQA 0x24u
#define NVME_REG_ASQ 0x28u
#define NVME_REG_ACQ 0x30u
#define NVME_DOORBELL 0x1000u
#define NVME_CC_ENABLE 1u
#define NVME_CSTS_READY 1u
#define NVME_CSTS_FATAL 2u
#define NVME_PCI_INTX_DISABLE (1u << 10)
#define NVME_ADMIN_TIMEOUT 3000u /* PIT ticks, 100 Hz */
#define NVME_IO_TIMEOUT 500u
#ifdef KILONS_NVME_TEST
#define NVME_SPIN_LIMIT 4096u
extern uint32_t nvme_test_read32(void *base, size_t offset);
extern void nvme_test_write32(void *base, size_t offset, uint32_t value);
#else
/* Also bound polling when timer interrupts are unavailable. */
#define NVME_SPIN_LIMIT 500000000u
#endif

struct nvme_command {
    uint8_t opcode, flags;
    uint16_t cid;
    uint32_t nsid;
    uint64_t reserved, metadata, prp1, prp2;
    uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15;
};
struct nvme_completion {
    uint32_t result, reserved;
    uint16_t sq_head, sq_id, cid, status;
};
_Static_assert(sizeof(struct nvme_command) == 64, "NVMe command size");
_Static_assert(sizeof(struct nvme_completion) == 16, "NVMe completion size");
_Static_assert(offsetof(struct nvme_command, prp1) == 24, "NVMe PRP offset");
_Static_assert(NVME_QUEUE_DEPTH * sizeof(struct nvme_command) <= NVME_PAGE, "SQ page");
struct nvme_queue {
    uint64_t sq_phys, cq_phys;
    struct nvme_command *sq;
    volatile struct nvme_completion *cq;
    uint16_t tail, head, cid, depth, id;
    uint8_t phase;
};
struct nvme_controller {
    bool used, touched, live, quarantined, have_command, writable, pci_changed, claimed;
    unsigned busy;
    struct pci_address pci;
    uint16_t saved_command;
    void *regs;
    size_t map_size, doorbell_stride;
    uint32_t ready_ticks, nsid;
    uint64_t sectors, data_phys;
    unsigned sector_size;
    uint8_t *data;
    struct nvme_queue admin, io;
};
static struct nvme_controller controllers[NVME_MAX_CONTROLLERS];
static unsigned registration_busy;

static uint32_t reg_read(struct nvme_controller *c, size_t offset) {
#ifdef KILONS_NVME_TEST
    return nvme_test_read32(c->regs, offset);
#else
    return *(volatile uint32_t *)((uint8_t *)c->regs + offset);
#endif
}
static void reg_write(struct nvme_controller *c, size_t offset, uint32_t value) {
#ifdef KILONS_NVME_TEST
    nvme_test_write32(c->regs, offset, value);
#else
    *(volatile uint32_t *)((uint8_t *)c->regs + offset) = value;
#endif
}
static void reg_write64(struct nvme_controller *c, size_t offset, uint64_t value) {
    reg_write(c, offset, (uint32_t)value);
    reg_write(c, offset + 4, (uint32_t)(value >> 32));
}
static void relax_cpu(void) { __asm__ volatile("pause" ::: "memory"); }
static void zero_bytes(void *ptr, size_t n) {
    uint8_t *p = ptr;
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}
static uint32_t data32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t data64(const uint8_t *p) {
    return (uint64_t)data32(p) | (uint64_t)data32(p + 4) << 32;
}
static bool acquire(unsigned *lock) {
    unsigned expected = 0;
    return __atomic_compare_exchange_n(lock, &expected, 1, false,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static void release(unsigned *lock) { __atomic_store_n(lock, 0, __ATOMIC_RELEASE); }

static bool wait_ready(struct nvme_controller *c, bool ready) {
    uint64_t start = interrupt_ticks();
    for (unsigned i = 0; i < NVME_SPIN_LIMIT; ++i) {
        uint32_t status = reg_read(c, NVME_REG_CSTS);
        if (status == UINT32_MAX || (ready && (status & NVME_CSTS_FATAL))) return false;
        if (!!(status & NVME_CSTS_READY) == ready) return true;
        if (!(i & 255u) && interrupt_ticks() - start >= c->ready_ticks) return false;
        relax_cpu();
    }
    return false;
}
static bool disable_controller(struct nvme_controller *c) {
    uint32_t cc = reg_read(c, NVME_REG_CC);
    if (cc == UINT32_MAX) return false;
    if (cc & NVME_CC_ENABLE) {
        reg_write(c, NVME_REG_CC, cc & ~NVME_CC_ENABLE);
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
    }
    if (!wait_ready(c, false)) return false;
    c->touched = false;
    return true;
}
static void disable_bus_master(struct nvme_controller *c) {
    uint16_t command = pci_read16(c->pci, 4);
    if (command != UINT16_MAX) pci_write16(c->pci, 4, command & ~PCI_COMMAND_BUS_MASTER);
}
static void free_dma(struct nvme_controller *c) {
    uint64_t pages[] = {c->admin.sq_phys, c->admin.cq_phys, c->io.sq_phys,
                        c->io.cq_phys, c->data_phys};
    for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); ++i)
        if (pages[i]) (void)page_free(pages[i]);
    c->admin.sq_phys = c->admin.cq_phys = c->io.sq_phys = c->io.cq_phys = c->data_phys = 0;
}
/* A controller that cannot be stopped may still DMA. Keep every page and
 * mapping reserved in that case, and never reuse this controller slot. */
static bool retire(struct nvme_controller *c) {
    c->live = false;
    if (c->touched && !disable_controller(c)) {
        disable_bus_master(c);
        c->quarantined = true;
        return false;
    }
    if (c->have_command && c->pci_changed) {
        if (c->claimed) disable_bus_master(c);
        pci_write16(c->pci, 4, c->claimed ? c->saved_command & ~PCI_COMMAND_BUS_MASTER : c->saved_command);
    }
    free_dma(c);
    if (c->regs && !vm_iounmap(c->regs, c->map_size)) {
        c->quarantined = true;
        return false;
    }
    c->regs = NULL;
    return true;
}
static bool alloc_page(uint64_t *phys, void **ptr) {
    *phys = page_alloc();
    if (!*phys || (*phys & (NVME_PAGE - 1u))) return false;
    *ptr = memory_phys_ptr(*phys);
    if (!*ptr) return false;
    zero_bytes(*ptr, NVME_PAGE);
    return true;
}
static bool alloc_queue(struct nvme_queue *q, uint16_t id, uint16_t depth) {
    void *sq = NULL, *cq = NULL;
    if (!alloc_page(&q->sq_phys, &sq) || !alloc_page(&q->cq_phys, &cq)) return false;
    q->sq = sq;
    q->cq = cq;
    q->id = id;
    q->depth = depth;
    q->phase = 1;
    return true;
}
enum command_result { COMMAND_OK, COMMAND_ERROR, COMMAND_FATAL };
/* Only one command may be outstanding per controller. A timeout leaves its
 * outcome unknown, so callers must stop the controller without retrying. */
static enum command_result submit(struct nvme_controller *c, struct nvme_queue *q,
                                   struct nvme_command command, uint32_t timeout,
                                   uint32_t *result) {
    command.cid = q->cid++;
    q->sq[q->tail] = command;
    q->tail = (uint16_t)((q->tail + 1u) % q->depth);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    reg_write(c, NVME_DOORBELL + (2u * q->id) * c->doorbell_stride, q->tail);
    uint64_t start = interrupt_ticks();
    for (unsigned i = 0; i < NVME_SPIN_LIMIT; ++i) {
        volatile struct nvme_completion *entry = &q->cq[q->head];
        uint16_t status = entry->status;
        if ((status & 1u) == q->phase) {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            uint16_t cid = entry->cid, sq_id = entry->sq_id, sq_head = entry->sq_head;
            if (cid != command.cid || sq_id != q->id || sq_head >= q->depth)
                return COMMAND_FATAL;
            if (result) *result = entry->result;
            if (++q->head == q->depth) { q->head = 0; q->phase ^= 1u; }
            __atomic_thread_fence(__ATOMIC_RELEASE);
            reg_write(c, NVME_DOORBELL + (2u * q->id + 1u) * c->doorbell_stride, q->head);
            return (status & 0xfffeu) ? COMMAND_ERROR : COMMAND_OK;
        }
        if (!(i & 255u)) {
            uint32_t status_reg = reg_read(c, NVME_REG_CSTS);
            if (status_reg == UINT32_MAX || !(status_reg & NVME_CSTS_READY) ||
                (status_reg & NVME_CSTS_FATAL) || interrupt_ticks() - start >= timeout)
                return COMMAND_FATAL;
        }
        relax_cpu();
    }
    return COMMAND_FATAL;
}
static bool admin_command(struct nvme_controller *c, struct nvme_command command,
                           uint32_t *result) {
    return submit(c, &c->admin, command, NVME_ADMIN_TIMEOUT, result) == COMMAND_OK;
}
static bool identify(struct nvme_controller *c, uint32_t nsid, uint32_t cns) {
    zero_bytes(c->data, NVME_PAGE);
    struct nvme_command cmd = { .opcode = 0x06, .nsid = nsid, .prp1 = c->data_phys,
                                .cdw10 = cns };
    return admin_command(c, cmd, NULL);
}
static bool init_queues(struct nvme_controller *c, uint16_t depth) {
    if (!alloc_queue(&c->admin, 0, depth) || !alloc_queue(&c->io, 1, depth)) return false;
    void *data = NULL;
    if (!alloc_page(&c->data_phys, &data)) return false;
    c->data = data;
    reg_write(c, NVME_REG_AQA, (uint32_t)(depth - 1u) | (uint32_t)(depth - 1u) << 16);
    reg_write64(c, NVME_REG_ASQ, c->admin.sq_phys);
    reg_write64(c, NVME_REG_ACQ, c->admin.cq_phys);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    /* NVM command set, 4 KiB MPS, 64-byte SQEs and 16-byte CQEs. */
    reg_write(c, NVME_REG_CC, 1u | (6u << 16) | (4u << 20));
    if (!wait_ready(c, true)) return false;
    if (!identify(c, 0, 1) || !data32(c->data + 516)) return false;
    if (!identify(c, c->nsid, 0)) return false;
    uint64_t nsze = data64(c->data), ncap = data64(c->data + 8);
    uint8_t flbas = c->data[26], nlbaf = c->data[25];
    unsigned format = (flbas & 0x0fu) | ((flbas & 0x60u) >> 1);
    if (!nsze || !ncap || ncap > nsze || nlbaf > 63 || format > nlbaf ||
        (flbas & 0x90u) || (c->data[29] & 7u) || (c->writable && (c->data[99] & 1u))) return false;
    const uint8_t *lbaf = c->data + 128 + 4u * format;
    if (lbaf[0] || lbaf[1] || (lbaf[2] != 9 && lbaf[2] != 12)) return false;
    c->sector_size = 1u << lbaf[2];
    c->sectors = nsze;
    struct nvme_command cmd = { .opcode = 0x09, .cdw10 = 7 }; /* one SQ and CQ */
    if (!admin_command(c, cmd, NULL)) return false;
    cmd = (struct nvme_command){ .opcode = 0x05, .prp1 = c->io.cq_phys,
        .cdw10 = 1u | (uint32_t)(depth - 1u) << 16, .cdw11 = 1u };
    if (!admin_command(c, cmd, NULL)) return false;
    cmd = (struct nvme_command){ .opcode = 0x01, .prp1 = c->io.sq_phys,
        .cdw10 = 1u | (uint32_t)(depth - 1u) << 16, .cdw11 = 1u | (1u << 16) };
    return admin_command(c, cmd, NULL);
}

static bool transfer(struct nvme_controller *c, uint64_t lba, uint8_t *out,
                     const uint8_t *in, bool flush) {
    if (!c || !acquire(&c->busy)) return false;
    bool ok = false;
    if (!c->live || (flush && !c->writable) ||
        (!flush && (lba >= c->sectors || (!out && !in) || (in && !c->writable))))
        goto done;
    if (in) for (size_t i = 0; i < c->sector_size; ++i) c->data[i] = in[i];
    struct nvme_command cmd = { .opcode = flush ? 0x00 : (in ? 0x01 : 0x02),
        .nsid = c->nsid, .prp1 = flush ? 0 : c->data_phys,
        .cdw10 = flush ? 0 : (uint32_t)lba, .cdw11 = flush ? 0 : (uint32_t)(lba >> 32) };
    enum command_result result = submit(c, &c->io, cmd, flush ? NVME_ADMIN_TIMEOUT : NVME_IO_TIMEOUT, NULL);
    if (result == COMMAND_FATAL) (void)retire(c);
    if (result != COMMAND_OK) goto done;
    if (out) for (size_t i = 0; i < c->sector_size; ++i) out[i] = c->data[i];
    ok = true;
done:
    release(&c->busy);
    return ok;
}
static bool block_read_nvme(void *ctx, uint64_t lba, void *out) {
    return out && transfer(ctx, lba, out, NULL, false);
}
static bool block_write_nvme(void *ctx, uint64_t lba, const void *in) {
    return in && transfer(ctx, lba, NULL, in, false);
}
static bool block_flush_nvme(void *ctx) { return transfer(ctx, 0, NULL, NULL, true); }
static bool same_pci(struct pci_address a, struct pci_address b) {
    return a.bus == b.bus && a.device == b.device && a.function == b.function;
}
int nvme_register(const struct pci_device *device, uint32_t namespace_id, bool writable) {
    if (!device || device->class_code != PCI_CLASS_STORAGE || device->subclass != 0x08 ||
        device->interface != 0x02 || !namespace_id || namespace_id == UINT32_MAX ||
        !acquire(&registration_busy)) return -1;
    int id = -1;
    struct nvme_controller *c = NULL;
    for (unsigned i = 0; i < NVME_MAX_CONTROLLERS; ++i) {
        if (controllers[i].used && same_pci(controllers[i].pci, device->address)) goto done;
        if (!controllers[i].used && !c) c = &controllers[i];
    }
    if (!c) goto done;
    zero_bytes(c, sizeof(*c));
    c->used = true;
    c->pci = device->address;
    c->nsid = namespace_id;
    c->writable = writable;
    c->saved_command = pci_read16(c->pci, 4);
    if (c->saved_command == UINT16_MAX) goto fail;
    c->have_command = true;
    struct pci_bar bar = pci_get_bar(device, 0);
    if ((bar.kind != PCI_BAR_MEM32 && bar.kind != PCI_BAR_MEM64) || !bar.address ||
        (bar.address & (NVME_PAGE - 1u))) goto fail;
    c->pci_changed = true;
    if (!pci_enable(device, PCI_COMMAND_MEMORY)) goto fail;
    uint16_t command = pci_read16(c->pci, 4);
    if (command == UINT16_MAX) goto fail;
    pci_write16(c->pci, 4, (uint16_t)(command | NVME_PCI_INTX_DISABLE));
    if (!(pci_read16(c->pci, 4) & NVME_PCI_INTX_DISABLE)) goto fail;
    c->map_size = NVME_PAGE;
    c->regs = vm_ioremap(bar.address, c->map_size);
    if (!c->regs) goto fail;
    uint32_t cap_lo = reg_read(c, NVME_REG_CAP), cap_hi = reg_read(c, NVME_REG_CAP + 4);
    if ((cap_lo == UINT32_MAX && cap_hi == UINT32_MAX) || !(cap_hi & (1u << 5)) ||
        ((cap_hi >> 16) & 0xfu) != 0) goto fail;
    uint32_t max_entries = (cap_lo & 0xffffu) + 1u;
    if (max_entries < 2) goto fail;
    uint16_t depth = (uint16_t)(max_entries < NVME_QUEUE_DEPTH ? max_entries : NVME_QUEUE_DEPTH);
    c->ready_ticks = (((cap_lo >> 24) & 0xffu) ? ((cap_lo >> 24) & 0xffu) : 1u) * 50u + 10u;
    c->doorbell_stride = (size_t)4u << (cap_hi & 0xfu);
    size_t full_size = NVME_DOORBELL + 3u * c->doorbell_stride + 4u;
    if (bar.address > UINT64_MAX - full_size) goto fail;
    if (!vm_iounmap(c->regs, c->map_size)) { c->quarantined = true; goto fail; }
    c->regs = NULL;
    c->map_size = full_size;
    c->regs = vm_ioremap(bar.address, c->map_size);
    if (!c->regs) goto fail;
    c->claimed = true;
    c->touched = true;
    if (!disable_controller(c)) { c->quarantined = true; goto fail; }
    /* Mark ownership again before enabling and programming DMA addresses. */
    c->touched = true;
    if (!pci_enable(device, PCI_COMMAND_MEMORY | PCI_COMMAND_BUS_MASTER) || !init_queues(c, depth))
        goto fail;
    struct block_native_device block = { .sectors = c->sectors, .sector_size = c->sector_size, .read = block_read_nvme,
        .write = writable ? block_write_nvme : NULL, .ctx = c };
    id = block_register_native(&block);
    if (id < 0) goto fail;
    if (writable && !block_set_flush(id, block_flush_nvme, c)) {
        (void)retire(c); /* The registered block retains this slot. */
        id = -1;
        goto done;
    }
    c->live = true;
    goto done;
fail:
    /* A failed initial disable is already known unsafe. Avoid a second wait. */
    if (c->quarantined) {
        if (c->have_command && c->pci_changed) disable_bus_master(c);
    } else if (retire(c)) {
        zero_bytes(c, sizeof(*c));
    }
done:
    release(&registration_busy);
    return id;
}
