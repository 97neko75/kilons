#include <kilons/smp.h>
#include <kilons/smp_topology.h>
#pragma weak smp_parallel_for
#pragma weak smp_online_cpus
#pragma weak smp_tlb_broadcast
#pragma weak smp_cpu_index
#pragma weak smp_set_active_cr3
#include <kilons/vm.h>
#include <kilons/memory.h>
#include <kilons/irq_guard.h>
#ifdef KILONS_HOST_TEST
#pragma weak page_tables_valid
#endif
#include <stddef.h>
/* Freestanding compiler support is provided by kernel/core/memory_ops.c. */
extern void *memset(void *,int,size_t);
/* CR3 still points at bootstrap tables; first GiB is identity-mapped with 2 MiB pages.
 * Replace the test slot and the multi-page kernel-heap range with leaf PTs.
 * User spaces share the supervisor mappings. Runtime page-table changes
 * invalidate local and remote translations through the SMP shootdown path. */
#define P 1ULL
#define W 2ULL
#define HUGE (1ULL << 7)
/* x86-64 hardware sets Accessed in every walked paging entry and Dirty
 * on writable leaf entries. They are not evidence of table corruption. */
#define ACCESSED (1ULL << 5)
#define DIRTY (1ULL << 6)
#define ADDR 0x000ffffffffff000ULL
#define VM_HEAP_PT_COUNT ((VM_HEAP_PAGES+511U)/512U)
static uint64_t *test_pt, *heap_pt[VM_HEAP_PT_COUNT];
static uint64_t test_pt_phys, heap_pt_phys[VM_HEAP_PT_COUNT];
/* A fixed supervisor window. Its page tables are installed before any
 * process CR3 is created, so later BAR mappings are visible in every space. */
#define IO_BASE 0x30800000ULL
#define IO_PT_COUNT 8U
#define IO_PAGES (IO_PT_COUNT*512U)
#define IO_RECORDS 64U
#define IO_UNCACHED ((1ULL<<3)|(1ULL<<4)) /* PWT + PCD, default PAT UC */
static uint64_t *io_pt[IO_PT_COUNT],io_pt_phys[IO_PT_COUNT];
static uint8_t io_used[IO_PAGES];
static struct {uint64_t phys;size_t length;unsigned first,pages;bool used;} io_maps[IO_RECORDS];
static bool ready;
#ifdef KILONS_HOST_TEST
/* Test-only CR3 and TLB stand-ins. Hosted page-table operations still use
 * the same creation, mapping, cloning and copy paths as the real kernel. */
static uint64_t host_cr3;
static uint64_t host_fail_phys_access;
void vm_host_set_cr3(uint64_t phys) { host_cr3=phys; }
void vm_host_fail_phys_access_for(uint64_t phys) { host_fail_phys_access=phys; }
static uint64_t cr3(void) { return host_cr3; }
static void flush(uint64_t va) { (void)va; }
#else
static uint64_t cr3(void) { uint64_t v; __asm__ volatile("mov %%cr3,%0":"=r"(v)); return v & ADDR; }
static void flush(uint64_t va) { __asm__ volatile("invlpg (%0)" :: "r"(va) : "memory"); }
#endif
static void *phys_ptr(uint64_t pa) {
#ifdef KILONS_HOST_TEST
    if(pa && pa==host_fail_phys_access) {
        host_fail_phys_access=0;
        return NULL;
    }
    return (void *)(uintptr_t)pa;
#else
    return memory_phys_ptr(pa);
#endif
}
static uint64_t *pt_phys(uint64_t pa) { return (uint64_t *)phys_ptr(pa); }
static void zero_pt(uint64_t *pt) { for (unsigned i=0;i<512;i++) pt[i]=0; }
static uint64_t *directory(void) {
    uint64_t *pml4 = pt_phys(cr3());
    if (!pml4) return NULL;
    bool made_pdpt=false, made_pd=false;
    if (!(pml4[0] & P)) {
        uint64_t phys=page_alloc();
        if (!phys) return NULL;
        uint64_t *table=pt_phys(phys);
        if (!table) { (void)page_free(phys); return NULL; }
        zero_pt(table);
        pml4[0]=phys|P|W;
        made_pdpt=true;
    }
    if (pml4[0] & HUGE) return NULL;
    uint64_t *pdpt=pt_phys(pml4[0]&ADDR);
    if (!pdpt) return NULL;
    if (!(pdpt[0] & P)) {
        uint64_t phys=page_alloc();
        if (!phys) {
            if (made_pdpt) { (void)page_free(pml4[0]&ADDR); pml4[0]=0; }
            return NULL;
        }
        uint64_t *table=pt_phys(phys);
        if (!table) {
            (void)page_free(phys);
            if (made_pdpt) { (void)page_free(pml4[0]&ADDR); pml4[0]=0; }
            return NULL;
        }
        zero_pt(table);
        pdpt[0]=phys|P|W;
        made_pd=true;
    }
    if (pdpt[0] & HUGE) return NULL;
    uint64_t *pd=pt_phys(pdpt[0]&ADDR);
    if (!pd) return NULL;
    /* Limine's high-half bootstrap does not promise low identity mappings.
     * Recreate the bounded 1 GiB supervisor identity window used by the
     * existing VM and physical-page self-tests. */
    for (unsigned i=0;i<512;i++) {
        uint64_t expected=(uint64_t)i*0x200000ULL|P|W|HUGE;
        if (!(pd[i]&P)) pd[i]=expected;
        else if ((pd[i]&(ADDR|P|W|HUGE))!=expected) {
            if (made_pd) { (void)page_free(pdpt[0]&ADDR); pdpt[0]=0; }
            if (made_pdpt) { (void)page_free(pml4[0]&ADDR); pml4[0]=0; }
            return NULL;
        }
    }
    return pd;
}
bool vm_init(void) {
    uint64_t *pd=directory();
    if (!pd || ready) return false;
    unsigned a=(unsigned)(VM_TEST_BASE >> 21), b=(unsigned)(VM_HEAP_BASE >> 21);
    unsigned io=(unsigned)(IO_BASE>>21);
    if ((pd[a] & (P|HUGE)) != (P|HUGE) || b+VM_HEAP_PT_COUNT>512U ||
        io+IO_PT_COUNT>512U) return false;
    for(unsigned i=0;i<IO_PT_COUNT;i++)if((pd[io+i]&(P|HUGE))!=(P|HUGE))return false;
    for(unsigned i=0;i<VM_HEAP_PT_COUNT;i++)
        if((pd[b+i]&(P|HUGE))!=(P|HUGE))return false;
    test_pt_phys=page_alloc();
    if (!test_pt_phys) return false;
    test_pt=pt_phys(test_pt_phys);
    if(!test_pt){(void)page_free(test_pt_phys);test_pt_phys=0;return false;}
    zero_pt(test_pt);
    unsigned made=0,io_made=0;
    for(;made<VM_HEAP_PT_COUNT;made++) {
        heap_pt_phys[made]=page_alloc();
        if(!heap_pt_phys[made])goto rollback;
        heap_pt[made]=pt_phys(heap_pt_phys[made]);
        if(!heap_pt[made]){(void)page_free(heap_pt_phys[made]);goto rollback;}
        zero_pt(heap_pt[made]);
    }
    for(;io_made<IO_PT_COUNT;io_made++) {
        io_pt_phys[io_made]=page_alloc();
        if(!io_pt_phys[io_made])goto rollback;
        io_pt[io_made]=pt_phys(io_pt_phys[io_made]);
        if(!io_pt[io_made]){(void)page_free(io_pt_phys[io_made]);goto rollback;}
        zero_pt(io_pt[io_made]);
    }
    /* These virtual ranges are now unmapped. They must not be used as physical aliases. */
    pd[a]=test_pt_phys|P|W;
    for(unsigned i=0;i<VM_HEAP_PT_COUNT;i++)pd[b+i]=heap_pt_phys[i]|P|W;
    for(unsigned i=0;i<IO_PT_COUNT;i++)pd[io+i]=io_pt_phys[i]|P|W;
    for (uint64_t va=VM_TEST_BASE;va<VM_TEST_BASE+0x200000;va+=4096) flush(va);
    for (uint64_t va=VM_HEAP_BASE;va<VM_HEAP_BASE+VM_HEAP_SIZE;va+=4096) flush(va);
    for(uint64_t va=IO_BASE;va<IO_BASE+(uint64_t)IO_PAGES*PAGE_SIZE;va+=PAGE_SIZE)flush(va);
    ready=true;
    return true;
rollback:
    while(io_made)(void)page_free(io_pt_phys[--io_made]);
    while(made)(void)page_free(heap_pt_phys[--made]);
    (void)page_free(test_pt_phys);
    test_pt=NULL;test_pt_phys=0;
    return false;
}
static uint64_t *entry(uint64_t va) {
    if (!ready || (va & 4095)) return NULL;
    if (va>=VM_TEST_BASE && va<VM_TEST_BASE+0x200000) return &test_pt[(va-VM_TEST_BASE)>>12];
    if (va>=VM_HEAP_BASE && va<VM_HEAP_BASE+VM_HEAP_SIZE) {
        uint64_t offset=va-VM_HEAP_BASE;
        return &heap_pt[offset>>21][(offset>>12)&511U];
    }
    return NULL;
}
bool vm_map(uint64_t va,uint64_t pa,uint64_t flags) {
    uint64_t *e=entry(va);
    if (!e || (pa & 4095) || !pa || (flags & ~(W)) || (*e & P) ||
        !page_is_allocated(pa)) return false;
    /* Both test and bootstrap heap maps own a frame. Never map one frame
     * twice into these independently-destroyable virtual regions. */
    for(unsigned i=0;i<512;i++)if((test_pt[i]&P) && (test_pt[i]&ADDR)==pa)return false;
    for(unsigned table=0;table<VM_HEAP_PT_COUNT;table++)
        for(unsigned i=0;i<512;i++)
            if((heap_pt[table][i]&P) && (heap_pt[table][i]&ADDR)==pa)return false;
    /* Supervisor-only; NX requires EFER.NXE, so not enabled here. */
    if(!page_claim_mapping(pa))return false;
    *e=pa|P|flags; flush(va);
    if(smp_tlb_broadcast)smp_tlb_broadcast(0,va);
    return true;
}
bool vm_unmap(uint64_t va) {
    uint64_t *e=entry(va);
    if(!e || !(*e&P) || !page_release_mapping(*e&ADDR))return false;
    *e=0;flush(va);
    if(smp_tlb_broadcast)smp_tlb_broadcast(0,va);
    return true;
}
uint64_t vm_translate(uint64_t va) {
    uint64_t *e=entry(va&~4095ULL);
    if(!e && ready && va>=IO_BASE && va<IO_BASE+(uint64_t)IO_PAGES*PAGE_SIZE) {
        uint64_t index=(va-IO_BASE)/PAGE_SIZE;
        e=&io_pt[index/512U][index%512U];
    }
    return e&&(*e&P) ? (*e&ADDR)|(va&4095) : 0;
}

void *vm_ioremap(uint64_t physical,size_t length) {
    /* The bootstrap identity window is write-back. Mapping it again as UC
     * would create conflicting cache types. Reject that range. */
    if(!ready || physical<(1ULL<<30) || !length || physical>ADDR+4095ULL ||
       length-1>ADDR+4095ULL-physical)return NULL;
    uint64_t base=physical&~4095ULL, offset=physical&4095ULL;
    uint64_t pages64=(offset+length+4095ULL)/PAGE_SIZE;
    if(!pages64 || pages64>IO_PAGES)return NULL;
    unsigned pages=(unsigned)pages64,record=IO_RECORDS,first=0,run=0;
    uint64_t flags=kilons_irq_save();
    /* Do not create overlapping aliases with independently managed lifetimes. */
    for(unsigned i=0;i<IO_RECORDS;i++) {
        if(!io_maps[i].used){if(record==IO_RECORDS)record=i;continue;}
        uint64_t end=base+(uint64_t)pages*PAGE_SIZE;
        uint64_t other_base=io_maps[i].phys&~4095ULL;
        uint64_t other_end=other_base+(uint64_t)io_maps[i].pages*PAGE_SIZE;
        if(base<other_end && other_base<end){kilons_irq_restore(flags);return NULL;}
    }
    if(record==IO_RECORDS){kilons_irq_restore(flags);return NULL;}
    for(unsigned i=0;i<IO_PAGES;i++) {
        if(io_used[i])run=0;
        else if(++run==pages){first=i+1-pages;break;}
    }
    if(run!=pages){kilons_irq_restore(flags);return NULL;}
    for(unsigned i=0;i<pages;i++) {
        unsigned slot=first+i;
        io_used[slot]=1;
        io_pt[slot/512U][slot%512U]=(base+(uint64_t)i*PAGE_SIZE)|P|W|IO_UNCACHED;
        flush(IO_BASE+(uint64_t)slot*PAGE_SIZE);
        if(smp_tlb_broadcast)smp_tlb_broadcast(0,IO_BASE+(uint64_t)slot*PAGE_SIZE);
    }
    io_maps[record].phys=physical;io_maps[record].length=length;
    io_maps[record].first=first;io_maps[record].pages=pages;io_maps[record].used=true;
    kilons_irq_restore(flags);
    return (void *)(uintptr_t)(IO_BASE+(uint64_t)first*PAGE_SIZE+offset);
}
bool vm_iounmap(void *address,size_t length) {
    uint64_t va=(uint64_t)(uintptr_t)address,flags=kilons_irq_save();
    for(unsigned i=0;i<IO_RECORDS;i++)if(io_maps[i].used) {
        uint64_t expected=IO_BASE+(uint64_t)io_maps[i].first*PAGE_SIZE+
                          (io_maps[i].phys&4095ULL);
        if(va!=expected || length!=io_maps[i].length)continue;
        for(unsigned n=0;n<io_maps[i].pages;n++) {
            unsigned slot=io_maps[i].first+n;
            io_pt[slot/512U][slot%512U]=0;
            io_used[slot]=0;
            flush(IO_BASE+(uint64_t)slot*PAGE_SIZE);
        if(smp_tlb_broadcast)smp_tlb_broadcast(0,IO_BASE+(uint64_t)slot*PAGE_SIZE);
        }
        io_maps[i].used=false;
        kilons_irq_restore(flags);
        return true;
    }
    kilons_irq_restore(flags);
    return false;
}

/* A process has private PML4/PDPT/PD/PT pages. Kernel identity mappings
 * remain supervisor-only; only the dedicated user PDE has U/S set. The
 * bootstrap kernel page tables are never used as user page tables. */
#define USER_BASE VM_USER_BASE
#define USER_PAGES VM_USER_PAGES
#define ANON_FIRST VM_ANON_FIRST
#define ANON_COUNT VM_ANON_PAGES
#define U 4ULL
_Static_assert((USER_BASE & 0x1fffffULL)==0 && (USER_BASE>>21)+VM_PT_COUNT<=512,
               "user page tables must fit in one page directory");
static uint64_t *user_leaf(const struct vm_space *s,unsigned i) {
    if(!s || i>=USER_PAGES || !s->pts[i/512U])return NULL;
    uint64_t *table=pt_phys(s->pts[i/512U]);
    return table?&table[i%512U]:NULL;
}
/* Used after chain validation, when all leaf table aliases are available. */
#define LEAF(s,i) (*user_leaf((s),(i)))

static bool prepare_read(struct vm_space *,uint64_t,uint64_t);
static bool prepare_read_valid(struct vm_space *,uint64_t,uint64_t);
static bool prepare_write_valid(struct vm_space *,uint64_t,uint64_t);
static uint64_t kernel_cr3;
static struct vm_space *active_spaces[SMP_MAX_CPUS];
static unsigned vm_cpu(void){return smp_cpu_index?smp_cpu_index():0;}
#define active_space (active_spaces[vm_cpu()])
static void invalidate_space(struct vm_space *space,uint64_t address) {
    if(active_space==space)flush(address);
    if(smp_tlb_broadcast)smp_tlb_broadcast(space->pml4,address);
}
static bool nx_available;
static bool user_ready;
static struct vm_fault_stats fault_stats;
void vm_get_fault_stats(struct vm_fault_stats *out) {
    if(!out)return;
    uint64_t flags=kilons_irq_save();*out=fault_stats;kilons_irq_restore(flags);
}
static bool deferred_index(unsigned i) {
    return i>=ANON_FIRST && i<ANON_FIRST+ANON_COUNT;
}
static unsigned deferred_prot(const struct vm_space *s,unsigned i) {
    return deferred_index(i)?s->deferred[i-ANON_FIRST]:0;
}
#ifndef KILONS_HOST_TEST
static bool cpu_has_nx(void) {
    uint32_t max, d;
    __asm__ volatile("cpuid" : "=a"(max) : "a"(0x80000000U) : "rbx", "rcx", "rdx");
    if(max<0x80000001U) return false;
    __asm__ volatile("cpuid" : "=d"(d) : "a"(0x80000001U) : "rbx", "rcx");
    return (d&(1U<<20))!=0;
}
#endif
static void enable_nx(void) {
#ifdef KILONS_HOST_TEST
    /* The hosted fixture models an NX-capable CPU, no privileged MSR. */
    nx_available=true;
    return;
#else
    if(!cpu_has_nx()) return;
    uint32_t lo,hi;
    __asm__ volatile("rdmsr" : "=a"(lo),"=d"(hi) : "c"(0xc0000080U));
    lo|=(1U<<11);
    __asm__ volatile("wrmsr" :: "c"(0xc0000080U),"a"(lo),"d"(hi));
    nx_available=true;
#endif
}
bool vm_user_init(void) {
    if(!ready) return false;
    if(!user_ready) {
        kernel_cr3=cr3();
        enable_nx();
        /* W^X cannot be enforced in ring3 without EFER.NXE. Refuse the
         * user subsystem instead of silently providing executable stacks. */
        if(!nx_available)return false;
#ifndef KILONS_HOST_TEST
        /* Supervisor writes must respect read-only COW PTEs too. User
         * buffers are prepared before the kernel writes through them. */
        uint64_t cr0;
        __asm__ volatile("mov %%cr0,%0":"=r"(cr0));
        cr0|=1ULL<<16;
        __asm__ volatile("mov %0,%%cr0"::"r"(cr0):"memory");
#endif
        user_ready=true;
    }
    return true;
}
static bool anon_used(const struct vm_space *s,unsigned index) {
    return (s->anon_pages[index/64U] & (UINT64_C(1)<<(index%64U)))!=0;
}
static bool zero_used(const struct vm_space *s,unsigned index) {
    return (s->zero_pages[index/64U] & (UINT64_C(1)<<(index%64U)))!=0;
}
static void zero_mark(struct vm_space *s,unsigned index,bool used) {
    uint64_t bit=UINT64_C(1)<<(index%64U);
    if(used)s->zero_pages[index/64U]|=bit;
    else s->zero_pages[index/64U]&=~bit;
}
static bool anon_range_is(const struct vm_space *s,unsigned first,unsigned pages,bool used) {
    for(unsigned i=0;i<pages;i++)if(anon_used(s,first+i)!=used)return false;
    return true;
}
/* Find a free run in one pass, including when the arena is heavily
 * fragmented. The old repeated range checks could scan quadratically. */
static bool anon_find_free(const struct vm_space *s,unsigned pages,unsigned *first) {
    unsigned run=0;
    for(unsigned i=0;i<ANON_COUNT;i++) {
        if(anon_used(s,i))run=0;
        else if(++run==pages){*first=i+1-pages;return true;}
    }
    return false;
}
static void anon_mark(struct vm_space *s,unsigned first,unsigned pages,bool used) {
    for(unsigned i=0;i<pages;i++) {
        unsigned index=first+i;
        uint64_t bit=UINT64_C(1)<<(index%64U);
        if(used)s->anon_pages[index/64U]|=bit;
        else s->anon_pages[index/64U]&=~bit;
    }
}
/* Shared pages have one physical ownership claim. Each inherited mapping
 * holds a reference, while permissions remain local to each address space.
 * The kernel dispatcher serializes reference and page-table updates. */
#define SHARED_SLOTS 65535U
struct shared_frame { uint64_t pa; unsigned refs; };
static struct shared_frame shared_frames[SHARED_SLOTS+1];
static unsigned share_cursor=1;
static unsigned share_create(uint64_t pa) {
    for(unsigned n=0;n<SHARED_SLOTS;n++) {
        unsigned i=share_cursor;
        if(++share_cursor>SHARED_SLOTS)share_cursor=1;
        if(!shared_frames[i].refs) {
            shared_frames[i]=(struct shared_frame){pa,1};
            return i;
        }
    }
    return 0;
}
static bool cow_writable(const struct vm_space *s,unsigned i) {
    return (s->cow_write[i/64U] & (UINT64_C(1)<<(i%64U)))!=0;
}
static void cow_set_write(struct vm_space *s,unsigned i,bool enabled) {
    uint64_t bit=UINT64_C(1)<<(i%64U);
    if(enabled)s->cow_write[i/64U]|=bit;
    else s->cow_write[i/64U]&=~bit;
}
static bool share_valid(unsigned id,uint64_t pa) {
    return id && id<=SHARED_SLOTS && shared_frames[id].refs && shared_frames[id].pa==pa;
}
static bool last_reference(unsigned id,uint64_t pa);
bool vm_space_futex_pin(const struct vm_space *s,uint64_t address,unsigned *id,uint64_t *pa) {
    const uint64_t base=USER_BASE+ANON_FIRST*4096ULL;
    if(!id || !pa || (address&3U) || address<base ||
       address>=base+ANON_COUNT*4096ULL || !vm_space_check(s,address,4,false))return false;
    unsigned page=(unsigned)((address-base)/4096ULL);
    unsigned slot=s->shared[page];
    uint64_t frame=s->owned[ANON_FIRST+page];
    if(!share_valid(slot,frame) || shared_frames[slot].refs==UINT32_MAX)return false;
    shared_frames[slot].refs++;
    *id=slot;*pa=frame;
    return true;
}
unsigned vm_shared_cache_create(uint64_t pa) {
    if(!pa || !page_is_allocated(pa) || !page_is_mapped(pa))return 0;
    return share_create(pa);
}
unsigned vm_shared_cache_references(unsigned id,uint64_t pa) {
    return share_valid(id,pa)?shared_frames[id].refs:0;
}
bool vm_shared_cache_release(unsigned id,uint64_t pa) {
    if(!share_valid(id,pa))return false;
    if(!last_reference(id,pa))return true;
    if(page_is_mapped(pa))(void)page_release_mapping(pa);
    if(!page_is_mapped(pa))(void)page_free(pa);
    return true;
}
static bool last_reference(unsigned id,uint64_t pa) {
    if(!id)return true;
    if(!share_valid(id,pa) || --shared_frames[id].refs)return false;
    shared_frames[id].pa=0;
    return true;
}
void vm_space_destroy(struct vm_space *space) {
    if(!space) return;
    if(active_space==space) vm_space_activate(NULL);
    /* The owner ledger, rather than potentially corrupted PTE contents,
     * determines which physical frames this address space may release.
     * A damaged leaf can no longer free another process's page. */
    /* The ledger remains authoritative even if a table is inaccessible. */
    for(unsigned i=0;i<USER_PAGES;i++) if(space->owned[i]) {
        uint64_t pa=space->owned[i];
        space->owned[i]=0;

        /* Do not free a paging structure if a damaged leaf ledger aliases
         * one of this space's table frames. Normal mappings reject this. */
        bool table=pa==space->pml4 || pa==space->pdpt || pa==space->pd;
        for(unsigned j=0;j<VM_PT_COUNT;j++)if(pa==space->pts[j])table=true;
        if(table)continue;
        if(space->cow[i]) {
            if(!last_reference(space->cow[i],pa))continue;
        } else if(i>=ANON_FIRST && i<ANON_FIRST+ANON_COUNT &&
                  !last_reference(space->shared[i-ANON_FIRST],pa))continue;
        /* The owner ledger is authoritative even if a fault or a test has
         * already damaged the mapping bit.  Releasing an absent mapping is
         * harmless; page_free() then also reclaims an allocated-but-unmarked
         * frame instead of leaking it during rollback. */
        if(page_is_mapped(pa))(void)page_release_mapping(pa);
        if(!page_is_mapped(pa))(void)page_free(pa);
    }
    uint64_t tables[VM_PT_COUNT+3];
    for(unsigned i=0;i<VM_PT_COUNT;i++)tables[i]=space->pts[i];
    tables[VM_PT_COUNT]=space->pd;tables[VM_PT_COUNT+1]=space->pdpt;
    tables[VM_PT_COUNT+2]=space->pml4;
    for(unsigned i=0;i<VM_PT_COUNT+3;i++) {
        uint64_t pa=tables[i];
        if(!pa || !page_is_allocated(pa) || page_is_mapped(pa))continue;
        bool duplicate=false;
        for(unsigned j=0;j<i;j++)if(tables[j]==pa)duplicate=true;
        if(!duplicate)(void)page_free(pa);
    }
    /* A vm_space is hundreds of KiB. A compound literal may materialize
     * a temporary of that size on the kernel stack with an unoptimized
     * compiler. Clear the destination directly. */
    (void)memset(space,0,sizeof(*space));
}
/* Page-table pages are ordinary recycled physical pages, never implicitly
 * zero. Initialize each table immediately after allocation: on failure,
 * destroy() must not interpret stale leaf bits as owned user mappings. */
static bool vm_new_table(uint64_t *out) {
    uint64_t pa=page_alloc();
    if(!pa)return false;
    uint64_t *table=pt_phys(pa);
    if(!table) { (void)page_free(pa); return false; }
    zero_pt(table);
    *out=pa;
    return true;
}
bool vm_space_create(struct vm_space *space) {
    if(!space || !user_ready) return false;
    if(space->pml4 || space->pdpt || space->pd || space->pt)return false;
    (void)memset(space,0,sizeof(*space));
    if(!vm_new_table(&space->pml4) || !vm_new_table(&space->pdpt) ||
       !vm_new_table(&space->pd))goto fail;
    for(unsigned i=0;i<VM_PT_COUNT;i++)if(!vm_new_table(&space->pts[i]))goto fail;
    uint64_t *original=pt_phys(kernel_cr3);
    /* Fail closed if the saved bootstrap directory is malformed. */
    if(!original || !(original[0]&P) || (original[0]&HUGE) ||
       !original[0] || !(original[0]&ADDR))goto fail;
    uint64_t *original_pdpt=pt_phys(original[0]&ADDR);
    if(!original_pdpt || !(original_pdpt[0]&P) || (original_pdpt[0]&HUGE) ||
       !(original_pdpt[0]&ADDR))goto fail;
    uint64_t *original_pd=pt_phys(original_pdpt[0]&ADDR);
    uint64_t *pml4=pt_phys(space->pml4),*pdpt=pt_phys(space->pdpt);
    uint64_t *pd=pt_phys(space->pd);
    if(!original_pd || !pml4 || !pdpt || !pd)goto fail;
    /* Limine may mark an HHDM root entry user-accessible even though the
     * mapping is only used by the kernel.  Never carry that privilege into a
     * process CR3: supervisor code can still use the mapping with U cleared,
     * while Ring 3 cannot reach the HHDM. */
    for(unsigned i=0;i<512;i++)pml4[i]=original[i]&~U;
    for(unsigned i=0;i<512;i++)pd[i]=original_pd[i];
    for(unsigned i=1;i<512;i++)pdpt[i]=original_pdpt[i];
    /* The private user PDE may only be installed over a supervisor mapping. */
    for(unsigned i=0;i<VM_PT_COUNT;i++) {
        unsigned d=(USER_BASE>>21)+i;
        if((pd[d]&U) || !(pd[d]&P))goto fail;
    }
    pml4[0]=space->pdpt|P|W|U;
    pdpt[0]=space->pd|P|W|U;
    for(unsigned i=0;i<VM_PT_COUNT;i++)pd[(USER_BASE>>21)+i]=space->pts[i]|P|W|U;
    return true;
fail:
    vm_space_destroy(space);
    return false;
}
void vm_space_activate(struct vm_space *space) {
    uint64_t value=space?space->pml4:kernel_cr3;
    if(!value) return;
#ifdef KILONS_HOST_TEST
    host_cr3=value;
#else
    __asm__ volatile("mov %0,%%cr3" :: "r"(value) : "memory");
#endif
    active_space=space;
    if(smp_set_active_cr3)smp_set_active_cr3(value);
}
uint64_t vm_space_cr3(const struct vm_space *space) { return space?space->pml4:0; }
/* Validate a private address space before a destructive operation or fork.
 * The page-table chain itself must be intact; leaf PTEs must be owned,
 * non-aliased, and W^X. This is a bounded 512-entry audit, NOT performed on
 * every byte copied through a user pointer. */
static bool vm_space_chain_ok(const struct vm_space *s) {
    if(!s || !s->pml4 || !s->pdpt || !s->pd ||
       s->pml4==s->pdpt || s->pml4==s->pd || s->pdpt==s->pd)return false;
    uint64_t frames[VM_PT_COUNT+3];
    frames[0]=s->pml4;frames[1]=s->pdpt;frames[2]=s->pd;
    for(unsigned i=0;i<VM_PT_COUNT;i++)frames[i+3]=s->pts[i];
#ifdef KILONS_HOST_TEST
    if(!page_tables_valid) {
        for(unsigned i=0;i<VM_PT_COUNT+3;i++)
            if(!page_is_allocated(frames[i]) || page_is_mapped(frames[i]))return false;
    } else
#endif
    if(!page_tables_valid(frames,VM_PT_COUNT+3))return false;
    const uint64_t *pml4=pt_phys(s->pml4),*pdpt=pt_phys(s->pdpt);
    const uint64_t *pd=pt_phys(s->pd),*kernel=pt_phys(kernel_cr3);
    if(!pml4 || !pdpt || !pd || !kernel)return false;
    /* A small open-addressed set detects duplicated table frames in linear
     * expected time, including aliases of the upper-level tables. */
    uint64_t unique[256]={0};
    _Static_assert(VM_PT_COUNT+3<128,"table set must remain below half full");
    for(unsigned i=0;i<VM_PT_COUNT+3;i++) {
        uint64_t pa=frames[i];
        unsigned slot=(unsigned)(((pa>>12)*UINT64_C(11400714819323198485))>>56);
        while(unique[slot] && unique[slot]!=pa)slot=(slot+1U)&255U;
        if(unique[slot])return false;
        unique[slot]=pa;
    }
    for(unsigned i=0;i<VM_PT_COUNT;i++) {
        uint64_t pa=s->pts[i];
        if(!pt_phys(pa) || (pd[(USER_BASE>>21)+i]&~ACCESSED)!=(pa|P|W|U))return false;
    }
    for(unsigned i=1;i<512;i++)
        if((pml4[i]&~(ACCESSED|U))!=(kernel[i]&~(ACCESSED|U)) || (pml4[i]&U))return false;
    return (pml4[0]&~ACCESSED)==(s->pdpt|P|W|U) &&
           (pdpt[0]&~ACCESSED)==(s->pd|P|W|U);
}
/* Hash set used only during the interrupt-serialized address-space audit. */
#define AUDIT_SLOTS 65536U
static uint64_t audit_frames[AUDIT_SLOTS];
static uint16_t audit_shared_ids[AUDIT_SLOTS];
static bool audit_frame_insert(uint64_t pa,unsigned shared_id) {
    unsigned slot=(unsigned)(((pa>>12)*UINT64_C(11400714819323198485))>>(64-16));
    for(unsigned n=0;n<AUDIT_SLOTS;n++,slot=(slot+1U)&(AUDIT_SLOTS-1U)) {
        if(audit_frames[slot]==pa)
            return shared_id && audit_shared_ids[slot]==shared_id;
        if(!audit_frames[slot]){
            audit_frames[slot]=pa;audit_shared_ids[slot]=(uint16_t)shared_id;return true;
        }
    }
    return false;
}
static bool vm_space_validate_inner(const struct vm_space *s) {
    if (!vm_space_chain_ok(s))return false;
    for(unsigned i=0;i<AUDIT_SLOTS;i++)audit_frames[i]=0;
    /* A stray U/S bit in a different PDE would expose supervisor identity
     * mappings directly to Ring 3 even though syscall ranges are checked.
     * Audit the entire private hierarchy before first dispatch / fork. */
    const uint64_t *pdpt=pt_phys(s->pdpt);
    const uint64_t *pd=pt_phys(s->pd);
    for(unsigned i=1;i<512;i++) if(pdpt[i]&U)return false;
    for(unsigned i=0;i<512;i++) {
        if((i<(USER_BASE>>21) || i>=(USER_BASE>>21)+VM_PT_COUNT) && (pd[i]&U))return false;
    }
    const uint64_t leaf_flags=P|W|U|ACCESSED|DIRTY|(1ULL<<63);
    for(unsigned i=0;i<VM_PT_COUNT*512U;i++) {
        const uint64_t *ptr=&pt_phys(s->pts[i/512U])[i%512U];
        uint64_t e=*ptr;
        if(i>=USER_PAGES) {if(e)return false;continue;}
        if(i==VM_STACK_FIRST-1 && e)return false;
        if(!(e&P)) {
            unsigned deferred=deferred_prot(s,i);
            if(e || s->owned[i] || s->cow[i] || cow_writable(s,i) ||
               (deferred && (deferred>8 || !anon_used(s,i-ANON_FIRST) ||
                s->shared[i-ANON_FIRST] || ((deferred-1)&6U)==6U)))return false;
            continue;
        }
        if(deferred_prot(s,i))return false;
        bool anonymous=i>=ANON_FIRST && i<ANON_FIRST+ANON_COUNT;
        /* A PROT_NONE anonymous frame is present for ownership, with no
         * user access, no write permission and execute disabled. */
        if((!(e&U) && (!anonymous || (e&W) || !(e&VM_NX))) ||
           (e&~(ADDR|leaf_flags)) ||
           ((e&W) && !(e&(1ULL<<63))) ||
           !s->owned[i] || s->owned[i]!=(e&ADDR) ||
           !page_is_mapped(e&ADDR))return false;
        if(anonymous && !anon_used(s,i-ANON_FIRST))return false;
        if(s->cow[i] && ((e&W) || !share_valid(s->cow[i],e&ADDR) ||
           (cow_writable(s,i) && (!(e&U) || !(e&VM_NX)))))return false;
        if(!s->cow[i] && cow_writable(s,i))return false;
        unsigned shared_id=anonymous?s->shared[i-ANON_FIRST]:0;
        /* Two MAP_SHARED views may alias the same frame in one process.
         * Only the same live shared-cache identity may authorize an alias. */
        if(shared_id && (s->cow[i] || !share_valid(shared_id,e&ADDR)))return false;
        if(!audit_frame_insert(e&ADDR,shared_id))return false;
    }
    for(unsigned j=0;j<ANON_COUNT;j++) {
        uint64_t entry=LEAF(s,ANON_FIRST+j);
        if(anon_used(s,j) && !(entry&P) && !s->deferred[j])return false;
        if(!anon_used(s,j) && (s->deferred[j] || zero_used(s,j)))return false;
        if(s->deferred[j] && !zero_used(s,j))return false;
        if(zero_used(s,j) && s->shared[j])return false;
        if(s->shared[j] && (!(entry&VM_NX) || !share_valid(s->shared[j],entry&ADDR)))return false;
    }
    return true;
}
bool vm_space_validate(const struct vm_space *s) {
    /* Page-table operations and the shared audit set run on one CPU. */
    return vm_space_validate_inner(s);
}
/* The ELF loader owns this new address space exclusively until publication.
 * Validate the page-table chain once. Per-page validation would recheck
 * every table and issue redundant TLB shootdowns for an inactive CR3. */
bool vm_space_load_image(struct vm_space *space,const uint8_t *used,
                         const uint8_t *writable,const uint8_t *executable) {
    if(!used || !writable || !executable || !vm_space_chain_ok(space) ||
       active_space==space)return false;
    for(unsigned i=0;i<VM_IMAGE_PAGES;i++)
        if(used[i] && ((writable[i] && executable[i]) || LEAF(space,i) ||
                       space->owned[i]))return false;
    for(unsigned i=0;i<VM_IMAGE_PAGES;i++)if(used[i]) {
        uint64_t pa=page_alloc();
        if(!pa)return false;
        uint8_t *ptr=phys_ptr(pa);
        if(!ptr || !page_claim_mapping(pa)){(void)page_free(pa);return false;}
        for(unsigned k=0;k<4096;k++)ptr[k]=0;
        space->owned[i]=pa;
        LEAF(space,i)=pa|P|U|(writable[i]?W:0)|(executable[i]?0:VM_NX);
    }
    return true;
}
bool vm_space_map(struct vm_space *space,unsigned index,uint64_t pa,bool writable,bool executable) {
    if(!vm_space_chain_ok(space) || index>=USER_PAGES || index==VM_STACK_FIRST-1 || !pa || (pa&4095) ||
       (writable&&executable) || !page_is_allocated(pa) ||
       pa==space->pml4 || pa==space->pdpt || pa==space->pd)return false;
    for(unsigned i=0;i<VM_PT_COUNT;i++)if(pa==space->pts[i])return false;
    if(LEAF(space,index) || space->owned[index] || deferred_prot(space,index))return false; /* Reject stale non-present PTE metadata. */
    /* The physical allocator rejects a second mapping claim, including
     * claims held by other address spaces. */
    if(!page_claim_mapping(pa))return false;
    space->owned[index]=pa;
    LEAF(space,index)=pa|P|U|(writable?W:0)|((nx_available&&!executable)?(1ULL<<63):0);
    invalidate_space(space,USER_BASE+(uint64_t)index*4096);
    return true;
}
bool vm_space_check(const struct vm_space *space,uint64_t address,uint64_t length,bool writable) {
    if(!vm_space_chain_ok(space) || address<USER_BASE || address>=USER_BASE+USER_PAGES*4096ULL ||
       length>USER_BASE+USER_PAGES*4096ULL-address) return false;
    if(!length)return true;
    unsigned first=(unsigned)((address-USER_BASE)>>12);
    unsigned last=(unsigned)((address+length-1-USER_BASE)>>12);
    const uint64_t allowed=P|W|U|ACCESSED|DIRTY|(1ULL<<63);
    for(unsigned i=first;i<=last;i++) {
        uint64_t e=LEAF(space,i);
        unsigned deferred=deferred_prot(space,i);
        if(!e && deferred) {
            unsigned prot=deferred-1;
            if(!prot || (writable && !(prot&2U)))return false;
            continue;
        }
        if(!(e&P) || !(e&U) || (e&~(ADDR|allowed)) ||
           space->owned[i]!=(e&ADDR) ||
           !page_is_mapped(e&ADDR) ||
           ((e&W) && !(e&(1ULL<<63))) ||
           (writable && !(e&W) && !(space->cow[i] && cow_writable(space,i) &&
                                    (e&VM_NX) && share_valid(space->cow[i],e&ADDR))))return false;
    }
    return true;
}
bool vm_space_check_execute(const struct vm_space *space,uint64_t address,uint64_t length) {
    if(!vm_space_check(space,address,length,false))return false;
    if(!length)return true;
    unsigned first=(unsigned)((address-USER_BASE)>>12);
    unsigned last=(unsigned)((address+length-1-USER_BASE)>>12);
    for(unsigned i=first;i<=last;i++) {
        unsigned deferred=deferred_prot(space,i);
        if(deferred ? !((deferred-1)&4U) : !!(LEAF(space,i)&VM_NX))return false;
    }
    return true;
}
bool vm_user_check(uint64_t address,uint64_t length,bool writable) {
    if(!vm_space_check(active_space,address,length,writable))return false;
    if(writable)return prepare_write_valid(active_space,address,length);
    return prepare_read_valid(active_space,address,length);
}
/* Inspect the same active address space as vm_user_check(). This is only
 * diagnostic reporting: the actual read/write path still uses vm_user_check.
 * No physical addresses or privileged mappings are copied to user mode. */
int vm_user_check_reason(uint64_t address,uint64_t length,bool writable) {
    const struct vm_space *s=active_space;
    if(address<USER_BASE || address>=USER_BASE+USER_PAGES*4096ULL ||
       length>USER_BASE+USER_PAGES*4096ULL-address)return 1;
    if(!vm_space_chain_ok(s))return 2;
    if(!length)return 0;
    unsigned first=(unsigned)((address-USER_BASE)>>12);
    unsigned last=(unsigned)((address+length-1-USER_BASE)>>12);
    for(unsigned i=first;i<=last;i++) {
        uint64_t e=LEAF(s,i);
        if(!(e&P)) {
            unsigned deferred=deferred_prot(s,i);
            if(!e && deferred && (deferred-1) && (!writable || ((deferred-1)&2U)))continue;
            return 3;
        }
        if(e&~(ADDR|P|W|U|ACCESSED|DIRTY|(1ULL<<63)))return 2;
        if(!(e&U))return 4;
        if(!page_is_mapped(e&ADDR))return 5;
        if((e&W) && !(e&(1ULL<<63)))return 6;
        if(writable && !(e&W) && !(s->cow[i] && cow_writable(s,i) &&
                                      share_valid(s->cow[i],e&ADDR)))return 7;
        if(!s->owned[i] || s->owned[i]!=(e&ADDR))return 9;
    }
    return 0;
}

/* Boot-time address-space regression. Each test must restore free-page
 * accounting even on failure. This is a deterministic smoke test, not a
 * substitute for stress/fault-injection testing on a running system. */
bool vm_space_selftest(void) {
    /* The bootloader stack need not accommodate three complete VM maps. */
    static struct vm_space first,second,clone;
    uint32_t before=memory_free_pages();
    uint64_t a=0,b=0,anon=0;
    bool ok=false;
    if(!vm_space_create(&first) || !vm_space_create(&second))goto out;
    a=page_alloc();b=page_alloc();
    if(!a || !b || a==b)goto out;
    if(!vm_space_map(&first,0,a,true,false))goto out;
    a=0;
    if(!vm_space_map(&second,0,b,true,false))goto out;
    b=0;
    uint64_t *fa=pt_phys(first.pt),*fb=pt_phys(second.pt);
    uint64_t *pda=pt_phys(first.pd),*pdb=pt_phys(second.pd);
    if(first.pml4==second.pml4 || (fa[0]&ADDR)==(fb[0]&ADDR) ||
       (pda[0]&U) || (pdb[0]&U) ||
       !vm_space_check(&first,VM_USER_BASE,8,true) ||
       !vm_space_check(&second,VM_USER_BASE,8,true) ||
       vm_space_check(&first,VM_USER_BASE-1,2,false) ||
       vm_space_check(&first,VM_USER_BASE+4095,2,false) ||
       vm_space_check(&first,0x100000,8,false) ||
       vm_space_map(&first,1,fa[0]&ADDR,true,false))goto out;
    uint64_t sample=0x5a39b42ce7296810ULL,read_back=0;
    if(!vm_space_copyout(&first,VM_USER_BASE+64,&sample,sizeof sample) ||
       !vm_space_copyin(&first,&read_back,VM_USER_BASE+64,sizeof read_back) ||
       read_back!=sample || !vm_space_clone(&clone,&first) ||
       vm_space_clone(&clone,&first) || vm_space_clone(&first,&first))goto out;
    read_back=0;
    if(!vm_space_copyin(&clone,&read_back,VM_USER_BASE+64,sizeof read_back) ||
       read_back!=sample || (pt_phys(clone.pt)[0]&ADDR)!=(fa[0]&ADDR) ||
       (fa[0]&W) || (pt_phys(clone.pt)[0]&W))goto out;
    read_back=~sample;
    if(!vm_space_copyout(&clone,VM_USER_BASE+64,&read_back,sizeof read_back) ||
       (pt_phys(clone.pt)[0]&ADDR)==(fa[0]&ADDR))goto out;
    read_back=0;
    if(!vm_space_copyin(&first,&read_back,VM_USER_BASE+64,sizeof read_back) ||
       read_back!=sample)goto out;
    anon=vm_space_anonymous(&first,2);
    if(!anon || !vm_space_check(&first,anon,8192,true) ||
       !vm_space_protect_anonymous(&first,anon,1,false) ||
       vm_space_check(&first,anon,1,true) ||
       !vm_space_check(&first,anon,1,false) ||
       !vm_space_protect_anonymous(&first,anon,1,true) ||
       !vm_space_unmap_anonymous(&first,anon,2) ||
       vm_space_check(&first,anon,1,false) ||
       !vm_space_unmap_anonymous(&first,anon,2))goto out;
    ok=true;
out:
    if(a)(void)page_free(a);
    if(b)(void)page_free(b);
    vm_space_destroy(&clone);
    vm_space_destroy(&first);
    vm_space_destroy(&second);
    return ok && before==memory_free_pages();
}

/* Copy jobs only touch their assigned destination pages and immutable
 * source pages. Allocation, ownership and PTE publication stay on the
 * dispatcher. Clone is serialized by the current user dispatcher. */
struct clone_copy {uint64_t *dst;const uint64_t *src;};
static struct clone_copy clone_copies[USER_PAGES];
static void copy_clone_range(void *arg,unsigned first,unsigned count) {
    (void)arg;
    for(unsigned i=first;i<first+count;i++)
        for(unsigned j=0;j<512;j++)clone_copies[i].dst[j]=clone_copies[i].src[j];
}
static void copy_clone_pages(unsigned count) {
    if(smp_parallel_for && count>=8)smp_parallel_for(count,4,copy_clone_range,0);
    else copy_clone_range(0,0,count);
}
/* Fork shares writable private frames read-only. Parent PTEs are changed
 * only after the child has been completely constructed. Read-only private
 * pages are copied, so a later permission change cannot affect another task.
 * MAP_SHARED pages retain their existing shared ownership and permissions. */
bool vm_space_clone(struct vm_space *dst,struct vm_space *src) {
    if(!dst || !src || dst==src || !vm_space_validate(src) ||
       !vm_space_create(dst))return false;
    /* Clone is serialized in the kernel dispatcher. */
    static uint16_t created[USER_PAGES];
    unsigned copy_count=0;
    for(unsigned i=0;i<USER_PAGES;i++)created[i]=0;
    for(unsigned i=0;i<USER_PAGES;i++)if(LEAF(src,i)&P) {
        uint64_t pa=LEAF(src,i)&ADDR;
        if(!page_is_allocated(pa))goto fail;
        if(i>=ANON_FIRST && i<ANON_FIRST+ANON_COUNT && src->shared[i-ANON_FIRST]) {
            unsigned id=src->shared[i-ANON_FIRST];
            if(!share_valid(id,pa) || shared_frames[id].refs==UINT32_MAX)goto fail;
            shared_frames[id].refs++;
            dst->shared[i-ANON_FIRST]=(uint16_t)id;
            dst->owned[i]=pa;LEAF(dst,i)=LEAF(src,i);
        } else if(src->cow[i] || (LEAF(src,i)&W)) {
            unsigned id=src->cow[i];
            if(!id) {
                id=share_create(pa);
                if(!id)goto fail;
                created[i]=(uint16_t)id;
            }
            if(!share_valid(id,pa) || shared_frames[id].refs==UINT32_MAX)goto fail;
            shared_frames[id].refs++;
            dst->cow[i]=(uint16_t)id;
            cow_set_write(dst,i,src->cow[i]?cow_writable(src,i):true);
            dst->owned[i]=pa;LEAF(dst,i)=LEAF(src,i)&~W;
        } else {
            uint64_t copy=page_alloc();
            if(!copy)goto fail;
            uint64_t *a=pt_phys(pa),*b=pt_phys(copy);
            if(!a || !b || !page_claim_mapping(copy)) {
                (void)page_free(copy);goto fail;
            }
            clone_copies[copy_count++]=(struct clone_copy){b,a};
            dst->owned[i]=copy;LEAF(dst,i)=copy|(LEAF(src,i)&~ADDR);
        }
    }
    copy_clone_pages(copy_count);
    for(unsigned i=0;i<VM_ANON_BITMAP_WORDS;i++) {
        dst->anon_pages[i]=src->anon_pages[i];dst->zero_pages[i]=src->zero_pages[i];
    }
    for(unsigned i=0;i<ANON_COUNT;i++)dst->deferred[i]=src->deferred[i];
    for(unsigned i=0;i<USER_PAGES;i++)if(created[i]) {
        src->cow[i]=created[i];cow_set_write(src,i,true);LEAF(src,i)&=~W;
        invalidate_space(src,USER_BASE+(uint64_t)i*4096);
    }
    return true;
fail:
    vm_space_destroy(dst);
    /* The parent still owns each newly registered frame. */
    for(unsigned i=0;i<USER_PAGES;i++)if(created[i])
        (void)last_reference(created[i],src->owned[i]);
    return false;
}
static bool cow_resolve(struct vm_space *space,unsigned i) {
    unsigned id=space->cow[i];
    uint64_t old=space->owned[i];
    if(!id || !cow_writable(space,i) || !share_valid(id,old) ||
       (LEAF(space,i)&ADDR)!=old || !(LEAF(space,i)&U) || (LEAF(space,i)&W))return false;
    uint64_t replacement=old;
    if(shared_frames[id].refs>1) {
        replacement=page_alloc();
        if(!replacement)return false;
        const uint64_t *src=pt_phys(old);
        uint64_t *dst=pt_phys(replacement);
        if(!src || !dst || !page_claim_mapping(replacement)) {
            (void)page_free(replacement);return false;
        }
        for(unsigned j=0;j<512;j++)dst[j]=src[j];
        fault_stats.cow_copies++;
    }
    space->owned[i]=replacement;
    LEAF(space,i)=(LEAF(space,i)&~ADDR)|replacement|W;
    space->cow[i]=0;cow_set_write(space,i,false);
    invalidate_space(space,USER_BASE+(uint64_t)i*4096);
    /* Keep the original physical claim when this was the last reference. */
    bool last=last_reference(id,old);
    if(last && replacement!=old) {
        (void)page_release_mapping(old);(void)page_free(old);
    }
    return true;
}
/* Install a zero-filled private page only after all allocations and
 * ownership checks succeed. The deferred reservation survives failure. */
static bool materialize(struct vm_space *space,unsigned i) {
    unsigned deferred=deferred_prot(space,i);
    if(!deferred || LEAF(space,i) || space->owned[i])return false;
    uint64_t pa=page_alloc();
    if(!pa)return false;
    uint64_t *data=pt_phys(pa);
    if(!data || !page_claim_mapping(pa)) {(void)page_free(pa);return false;}
    for(unsigned j=0;j<512;j++)data[j]=0;
    unsigned prot=deferred-1;
    space->owned[i]=pa;
    LEAF(space,i)=pa|P|(prot?U:0)|(prot&2U?W:0)|(prot&4U?0:VM_NX);
    space->deferred[i-ANON_FIRST]=0;
    fault_stats.demand_pages++;
    invalidate_space(space,USER_BASE+(uint64_t)i*4096);
    return true;
}
static bool prepare_read_valid(struct vm_space *space,uint64_t address,uint64_t length) {
    if(!length)return true;
    unsigned first=(unsigned)((address-USER_BASE)>>12);
    unsigned last=(unsigned)((address+length-1-USER_BASE)>>12);
    for(unsigned i=first;i<=last;i++)
        if(deferred_prot(space,i) && !materialize(space,i))return false;
    return true;
}
static bool prepare_read(struct vm_space *space,uint64_t address,uint64_t length) {
    return vm_space_check(space,address,length,false) &&
           prepare_read_valid(space,address,length);
}
static bool prepare_write_valid(struct vm_space *space,uint64_t address,uint64_t length) {
    if(!length)return true;
    unsigned first=(unsigned)((address-USER_BASE)>>12);
    unsigned last=(unsigned)((address+length-1-USER_BASE)>>12);
    for(unsigned i=first;i<=last;i++) {
        if(deferred_prot(space,i) && !materialize(space,i))return false;
        if(space->cow[i] && !cow_resolve(space,i))return false;
    }
    return true;
}
bool vm_space_prepare_write(struct vm_space *space,uint64_t address,uint64_t length) {
    return vm_space_check(space,address,length,true) &&
           prepare_write_valid(space,address,length);
}
bool vm_handle_cow_fault(uint64_t address,uint64_t error) {
    if((error&0x1fU)!=7U || !active_space || address<USER_BASE ||
       address>=USER_BASE+USER_PAGES*4096ULL)return false;
    unsigned i=(unsigned)((address-USER_BASE)>>12);
    if(!vm_space_chain_ok(active_space) || !active_space->cow[i] || !(LEAF(active_space,i)&P))return false;
    bool ok=cow_resolve(active_space,i);
    if(ok)fault_stats.cow_faults++;
    return ok;
}
bool vm_handle_page_fault(uint64_t address,uint64_t error) {
    if(error&1U)return vm_handle_cow_fault(address,error);
    /* Only user-mode non-present faults are eligible. Reject reserved-bit
     * faults and unknown error bits rather than treating them as demand. */
    if(!active_space || (error&~UINT64_C(0x16)) || !(error&4U) ||
       address<USER_BASE || address>=USER_BASE+USER_PAGES*4096ULL ||
       !vm_space_chain_ok(active_space))return false;
    unsigned i=(unsigned)((address-USER_BASE)>>12);
    unsigned deferred=deferred_prot(active_space,i);
    if(!deferred)return false;
    unsigned prot=deferred-1;
    if(!prot || ((error&2U) && !(prot&2U)) || ((error&16U) && !(prot&4U)))return false;
    return materialize(active_space,i);
}
static bool anon_address(uint64_t addr,unsigned pages,unsigned *first) {
    uint64_t base=USER_BASE+ANON_FIRST*4096ULL;
    if(!pages || pages>ANON_COUNT || (addr&4095) || addr<base ||
       addr>=base+ANON_COUNT*4096ULL)return false;
    unsigned index=(unsigned)((addr-base)/4096ULL);
    if(pages>ANON_COUNT-index)return false;
    *first=index;
    return true;
}
static void anon_release(struct vm_space *,unsigned);
static unsigned leaf_protection(const struct vm_space *space,unsigned i) {
    uint64_t e=LEAF(space,i);
    if(!(e&U))return 0;
    return 1U | (((e&W) || (space->cow[i] && cow_writable(space,i)))?2U:0U) |
           ((e&VM_NX)?0U:4U);
}
/* Snapshot residency without faulting in any data pages. The caller supplies
 * a byte per page. A reserved PROT_NONE page is still a valid mapping. */
int vm_space_mincore(const struct vm_space *space,uint64_t addr,unsigned pages,uint8_t *out) {
    unsigned first;
    if(!out || !anon_address(addr,pages,&first) || !vm_space_validate(space) ||
       !anon_range_is(space,first,pages,true))return -12;
    for(unsigned i=0;i<pages;i++)out[i]=(uint8_t)!!(LEAF(space,ANON_FIRST+first+i)&P);
    return 0;
}
/* Discard only private anonymous contents. File mappings cannot be reloaded
 * by this path, so reject the whole request before changing any page. */
int vm_space_discard(struct vm_space *space,uint64_t addr,unsigned pages) {
    unsigned first;
    if(!anon_address(addr,pages,&first) || !vm_space_validate(space) ||
       !anon_range_is(space,first,pages,true))return -12;
    for(unsigned j=0;j<pages;j++)if(!zero_used(space,first+j))return -95;
    for(unsigned j=0;j<pages;j++) {
        unsigned slot=first+j,index=ANON_FIRST+slot;
        if(space->deferred[slot])continue;
        unsigned prot=leaf_protection(space,index);
        anon_release(space,index);
        zero_mark(space,slot,true);
        space->deferred[slot]=(uint8_t)(prot+1);
    }
    return 0;
}
int vm_space_willneed(struct vm_space *space,uint64_t addr,unsigned pages) {
    unsigned first;
    if(!anon_address(addr,pages,&first) || !vm_space_validate(space) ||
       !anon_range_is(space,first,pages,true))return -12;
    for(unsigned j=0;j<pages;j++) {
        unsigned slot=first+j,index=ANON_FIRST+slot;
        if(space->deferred[slot]>1 && !materialize(space,index))return -12;
    }
    return 0;
}
bool vm_space_anon_range_mapped(struct vm_space *space,uint64_t addr,unsigned pages) {
    unsigned first;
    if(!anon_address(addr,pages,&first) || !vm_space_validate(space))return false;
    return anon_range_is(space,first,pages,true);
}
/* Mapping writeback is a kernel operation and must also work for PROT_NONE
 * pages. Validate the owner ledger and leaf PTEs, then copy through physical
 * aliases without granting user access or changing page permissions. */
bool vm_space_mapping_read(const struct vm_space *space,uint64_t addr,void *dst,size_t length) {
    const uint64_t base=USER_BASE+ANON_FIRST*4096ULL;
    const uint64_t limit=base+ANON_COUNT*4096ULL;
    if(!space || (!dst && length) || addr>UINT64_MAX-length)return false;
    if(!length)return true;
    uint64_t end=addr+length;
    if(addr<base || end>limit || !vm_space_chain_ok(space))return false;
    unsigned first=(unsigned)((addr-base)/4096ULL);
    unsigned last=(unsigned)((end-1-base)/4096ULL);
    unsigned pages=last-first+1;
    if(!anon_range_is(space,first,pages,true))return false;
    unsigned char *out=dst;
    size_t done=0;
    while(done<length) {
        uint64_t current=addr+done;
        unsigned page=(unsigned)((current-base)/4096ULL);
        unsigned index=ANON_FIRST+page;
        uint64_t pa=space->owned[index];
        uint64_t leaf=LEAF(space,index);
        unsigned id=space->shared[page];
        if(!pa || !(leaf&P) || (leaf&ADDR)!=(pa&ADDR) || !page_is_mapped(pa) ||
           (id && !share_valid(id,pa)))return false;
        size_t offset=(size_t)(current&4095ULL),count=4096-offset;
        if(count>length-done)count=length-done;
        const unsigned char *src=(const unsigned char *)phys_ptr((pa&ADDR)+offset);
        if(!src)return false;
        for(size_t i=0;i<count;i++)out[done+i]=src[i];
        done+=count;
    }
    return true;
}
static void release_region_page(uint64_t pa,unsigned id) {
    if(!last_reference(id,pa))return;
    (void)page_release_mapping(pa);
    (void)page_free(pa);
}
static void anon_release(struct vm_space *space,unsigned index) {
    uint64_t pa=space->owned[index];
    unsigned id=space->cow[index]?space->cow[index]:space->shared[index-ANON_FIRST];
    space->cow[index]=0;cow_set_write(space,index,false);
    space->shared[index-ANON_FIRST]=0;
    space->deferred[index-ANON_FIRST]=0;
    zero_mark(space,index-ANON_FIRST,false);
    space->owned[index]=0;
    LEAF(space,index)=0;
    invalidate_space(space,USER_BASE+index*4096ULL);
    if(pa)release_region_page(pa,id);
}
static uint64_t region_flags(unsigned prot) {
    return (prot?U:0)|(prot&2U?W:0)|(prot&4U?0:VM_NX);
}
/* Stage all reads, allocations and mapping claims before replacing any PTE.
 * A failed MAP_FIXED therefore leaves the entire previous range intact. */
int64_t vm_space_map_region(struct vm_space *space,unsigned pages,uint64_t hint,
                            bool fixed,bool shared,unsigned prot,vm_populate_fn populate,void *ctx) {
    if(!space || !pages || pages>ANON_COUNT || (prot&~7U) || !vm_space_validate(space))return -22;
    if((prot&4) && (shared || (prot&2)))return -13;
    unsigned start=0;
    if(fixed) {
        if(!anon_address(hint,pages,&start))return -22;
    } else if(!anon_address(hint&~4095ULL,pages,&start) || !anon_range_is(space,start,pages,false)) {
        if(!anon_find_free(space,pages,&start))return -12;
    }
    /* Serialized dispatcher scratch space, kept off the 32 KiB kernel stack. */
    static uint64_t staged[ANON_COUNT];
    static uint16_t ids[ANON_COUNT];
    unsigned n=0;
    int error=-12;
    while(n<pages) {
        uint64_t pa=page_alloc();
        if(!pa)goto fail;
        uint64_t *dst=pt_phys(pa);
        if(!dst || !page_claim_mapping(pa)) {
            (void)page_free(pa);
            goto fail;
        }
        staged[n]=pa;
        ids[n]=shared?share_create(pa):0;
        n++;
        if(shared && !ids[n-1])goto fail;
        for(unsigned j=0;j<512;j++)dst[j]=0;
        if(populate) {
            int result=populate(ctx,n-1,dst);
            if(result<0){error=result;goto fail;}
        }
    }
    for(unsigned i=0;i<pages;i++) {
        unsigned index=ANON_FIRST+start+i;
        if(space->owned[index] || space->deferred[start+i])anon_release(space,index);
        space->owned[index]=staged[i];
        space->shared[start+i]=ids[i];
        LEAF(space,index)=staged[i]|P|region_flags(prot);
        invalidate_space(space,USER_BASE+index*4096ULL);
    }
    anon_mark(space,start,pages,true);
    return USER_BASE+(ANON_FIRST+start)*4096ULL;
fail:
    while(n){n--;release_region_page(staged[n],ids[n]);}
    return error;
}
int64_t vm_space_map_shared_region(struct vm_space *space,unsigned pages,uint64_t hint,
                                   bool fixed,unsigned prot,const uint64_t *frames,
                                   const uint16_t *ids) {
    if(!space || !frames || !ids || !pages || pages>ANON_COUNT || (prot&~7U) ||
       ((prot&2U)&&(prot&4U)) || !vm_space_validate(space))return -22;
    unsigned start=0;
    if(fixed) {
        if(!anon_address(hint,pages,&start))return -22;
    } else if(!anon_address(hint&~4095ULL,pages,&start) ||
              !anon_range_is(space,start,pages,false)) {
        if(!anon_find_free(space,pages,&start))return -12;
    }
    for(unsigned i=0;i<pages;i++) {
        uint64_t pa=frames[i]&ADDR;
        unsigned id=ids[i];
        if(!pa || !page_is_allocated(pa) || !page_is_mapped(pa) || !share_valid(id,pa))return -12;
        /* At most pages references can be added for any one frame. */
        if(shared_frames[id].refs>UINT32_MAX-pages)return -12;
    }
    for(unsigned i=0;i<pages;i++) {
        unsigned index=ANON_FIRST+start+i;
        unsigned id=ids[i];
        shared_frames[id].refs++;
        if(space->owned[index] || space->deferred[start+i])anon_release(space,index);
        space->owned[index]=frames[i]&ADDR;
        space->shared[start+i]=(uint16_t)id;
        LEAF(space,index)=(frames[i]&ADDR)|P|region_flags(prot);
        invalidate_space(space,USER_BASE+index*4096ULL);
    }
    anon_mark(space,start,pages,true);
    return USER_BASE+(ANON_FIRST+start)*4096ULL;
}
/* Reserve virtual space without allocating data frames. MAP_SHARED and
 * file-backed mappings use their existing eager paths so their identity and
 * writeback rules remain unchanged. */
int64_t vm_space_map_zero(struct vm_space *space,unsigned pages,uint64_t hint,bool fixed,unsigned prot) {
    if(!space || !pages || pages>ANON_COUNT || (prot&~7U) || !vm_space_validate(space))return -22;
    if((prot&6U)==6U)return -13;
    unsigned start=0;
    if(fixed) {
        if(!anon_address(hint,pages,&start))return -22;
    } else if(!anon_address(hint&~4095ULL,pages,&start) || !anon_range_is(space,start,pages,false)) {
        if(!anon_find_free(space,pages,&start))return -12;
    }
    for(unsigned i=0;i<pages;i++) {
        unsigned index=ANON_FIRST+start+i;
        if(space->owned[index] || space->deferred[start+i])anon_release(space,index);
        space->deferred[start+i]=(uint8_t)(prot+1);
        zero_mark(space,start+i,true);
    }
    anon_mark(space,start,pages,true);
    return USER_BASE+(ANON_FIRST+start)*4096ULL;
}
uint64_t vm_space_anonymous_hint(struct vm_space *space,unsigned pages,uint64_t hint) {
    int64_t result=vm_space_map_region(space,pages,hint,false,false,3,NULL,NULL);
    return result<0?0:(uint64_t)result;
}
uint64_t vm_space_anonymous(struct vm_space *space,unsigned pages) {
    return vm_space_anonymous_hint(space,pages,0);
}
bool vm_space_unmap_anonymous(struct vm_space *space,uint64_t addr,unsigned pages) {
    unsigned first;
    if(!anon_address(addr,pages,&first) || !vm_space_validate(space))return false;
    for(unsigned i=0;i<pages;i++)
        if(anon_used(space,first+i))
            anon_release(space,ANON_FIRST+first+i);
    anon_mark(space,first,pages,false);
    return true;
}
int vm_space_anon_protection(struct vm_space *space,uint64_t addr,unsigned pages,unsigned protection) {
    unsigned first;
    if(protection&~7U)return -22;
    if((protection&2U) && (protection&4U))return -13;
    if(!anon_address(addr,pages,&first) || !vm_space_validate(space))return -12;
    if(!anon_range_is(space,first,pages,true))return -12;
    if(protection&4U)for(unsigned i=0;i<pages;i++)if(space->shared[first+i])return -13;
    uint64_t flags=region_flags(protection);
    for(unsigned i=0;i<pages;i++) {
        unsigned index=ANON_FIRST+first+i;
        if(space->deferred[first+i]) {
            space->deferred[first+i]=(uint8_t)(protection+1);
            continue;
        }
        if(space->cow[index]) {
            cow_set_write(space,index,(protection&2U)!=0);
            LEAF(space,index)=(LEAF(space,index)&~(W|U|VM_NX))|(flags&~W);
        } else LEAF(space,index)=(LEAF(space,index)&~(W|U|VM_NX))|flags;
        invalidate_space(space,USER_BASE+index*4096ULL);
    }
    return 0;
}
bool vm_space_protect_anonymous(struct vm_space *space,uint64_t addr,unsigned pages,bool writable) {
    return vm_space_anon_protection(space,addr,pages,writable?3U:1U)==0;
}

static bool vm_space_transfer(const struct vm_space *space,uint64_t user,void *buffer,
                              size_t length,bool to_user) {
    if(to_user ? !vm_space_prepare_write((struct vm_space *)space,user,length) :
                 !prepare_read((struct vm_space *)space,user,length))return false;
    /* Resolve every physical alias before copying. An inaccessible frame
     * must not turn a valid cross-page request into a partial transfer. */
    if(length) {
        unsigned first=(unsigned)((user-USER_BASE)>>12);
        unsigned last=(unsigned)((user+length-1-USER_BASE)>>12);
        for(unsigned i=first;i<=last;i++)if(!phys_ptr(LEAF(space,i)&ADDR))return false;
    }
    uint8_t *bytes=buffer;
    size_t done=0;
    while(done<length) {
        uint64_t addr=user+done;
        unsigned page=(unsigned)((addr-USER_BASE)>>12);
        size_t offset=(size_t)(addr&4095ULL),n=4096-offset;
        if(n>length-done)n=length-done;
        uint8_t *mapped=(uint8_t *)phys_ptr((LEAF(space,page)&ADDR)+offset);
        if(!mapped)return false;
        for(size_t i=0;i<n;i++) {
            if(to_user)mapped[i]=bytes[done+i];
            else bytes[done+i]=mapped[i];
        }
        done+=n;
    }
    return true;
}
bool vm_space_copyin(const struct vm_space *space,void *dst,uint64_t src,size_t n) {
    return dst && vm_space_transfer(space,src,dst,n,false);
}
bool vm_space_copyout(const struct vm_space *space,uint64_t dst,const void *src,size_t n) {
    if(!src)return false;
    return vm_space_transfer(space,dst,(void *)src,n,true);
}
