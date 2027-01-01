#ifndef KILONS_VM_H
#define KILONS_VM_H
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
/* Bootstrap-only kernel mappings in the first GiB. */
#define VM_TEST_BASE 0x30000000ULL
#define VM_HEAP_BASE 0x2c000000ULL
#ifdef KILONS_HOST_TEST
#define VM_HEAP_PAGES 16U
#else
#define VM_HEAP_PAGES 16384U
#endif
#define VM_HEAP_SIZE ((uint64_t)VM_HEAP_PAGES * PAGE_SIZE)
bool vm_init(void);
#define VM_USER_BASE 0x32000000ULL
#define VM_IMAGE_PAGES 16384U
#define VM_ANON_FIRST VM_IMAGE_PAGES
#define VM_ANON_PAGES 16384U
#define VM_ANON_BITMAP_WORDS ((VM_ANON_PAGES+63U)/64U)
#define VM_STACK_FIRST (VM_ANON_FIRST+VM_ANON_PAGES+1U)
#define VM_STACK_PAGES 64U
#define VM_USER_PAGES (VM_STACK_FIRST+VM_STACK_PAGES)
#define VM_PT_COUNT ((VM_USER_PAGES+511U)/512U)
#define VM_USER_PROGRAM_BYTES (65536U*1024U)
/* owned[] is the authoritative frame ledger: a forged/corrupted PTE is
 * never sufficient grounds for releasing another address space's frame. */
struct vm_space {
    uint64_t pml4, pdpt, pd;
    union { uint64_t pt; uint64_t pts[VM_PT_COUNT]; };
    uint64_t owned[VM_USER_PAGES];
    uint64_t anon_pages[VM_ANON_BITMAP_WORDS];
    /* Zero means no deferred page. Otherwise this is (protection + 1).
     * Only private anonymous pages may be deferred. */
    uint8_t deferred[VM_ANON_PAGES];
    /* Identifies private anonymous reservations even after first touch. */
    uint64_t zero_pages[VM_ANON_BITMAP_WORDS];
    uint16_t shared[VM_ANON_PAGES]; /* MAP_SHARED pages */
    /* Private fork pages share a frame until a write. The bitmap records
     * logical write permission while the hardware PTE remains read-only. */
    uint16_t cow[VM_USER_PAGES];
    uint64_t cow_write[(VM_USER_PAGES+63U)/64U];
};
bool vm_user_init(void);
#ifdef KILONS_HOST_TEST
/* HOST TEST ONLY: emulate CR3 without privileged instructions. */
void vm_host_set_cr3(uint64_t phys);
/* Fail one host physical alias lookup to exercise rollback paths. */
void vm_host_fail_phys_access_for(uint64_t phys);
#endif
bool vm_space_selftest(void);
bool vm_space_create(struct vm_space *space);
bool vm_space_clone(struct vm_space *dst,struct vm_space *src);
/* Resolve a user-mode write-protection fault or prepare a checked kernel
 * write to a private copy-on-write mapping. */
bool vm_handle_cow_fault(uint64_t address,uint64_t error);
bool vm_handle_page_fault(uint64_t address,uint64_t error);
int64_t vm_space_map_zero(struct vm_space *,unsigned,uint64_t,bool,unsigned);
struct vm_fault_stats { uint64_t demand_pages, cow_faults, cow_copies; };
void vm_get_fault_stats(struct vm_fault_stats *);
int vm_space_mincore(const struct vm_space *,uint64_t,unsigned,uint8_t *);
int vm_space_discard(struct vm_space *,uint64_t,unsigned);
int vm_space_willneed(struct vm_space *,uint64_t,unsigned);
bool vm_space_prepare_write(struct vm_space *,uint64_t,uint64_t);
/* Bounded page-table/PTE ownership and W^X audit; useful before fork. */
bool vm_space_validate(const struct vm_space *space);
/* Populate an unpublished address space during ELF loading. On failure the
 * caller must destroy the space to release any pages already installed. */
bool vm_space_load_image(struct vm_space *,const uint8_t *,const uint8_t *,const uint8_t *);
typedef int (*vm_populate_fn)(void *,unsigned,void *);
int64_t vm_space_map_region(struct vm_space *,unsigned,uint64_t,bool,bool,unsigned,vm_populate_fn,void *);
int64_t vm_space_map_shared_region(struct vm_space *,unsigned,uint64_t,bool,unsigned,
                                   const uint64_t *,const uint16_t *);
/* Pin a shared mapping while a futex waiter refers to it. The identity is
 * stable until the matching release, even if all mappings are unmapped. */
bool vm_space_futex_pin(const struct vm_space *,uint64_t,unsigned *,uint64_t *);
unsigned vm_shared_cache_create(uint64_t);
unsigned vm_shared_cache_references(unsigned,uint64_t);
bool vm_shared_cache_release(unsigned,uint64_t);
uint64_t vm_space_anonymous(struct vm_space *space,unsigned pages);
uint64_t vm_space_anonymous_hint(struct vm_space *,unsigned,uint64_t);
bool vm_space_unmap_anonymous(struct vm_space *space,uint64_t addr,unsigned pages);
bool vm_space_anon_range_mapped(struct vm_space *space,uint64_t addr,unsigned pages);
bool vm_space_mapping_read(const struct vm_space *space,uint64_t addr,void *dst,size_t length);
bool vm_space_protect_anonymous(struct vm_space *space,uint64_t addr,unsigned pages,bool writable);
int vm_space_anon_protection(struct vm_space *,uint64_t,unsigned,unsigned);
void vm_space_destroy(struct vm_space *space);
void vm_space_activate(struct vm_space *space);
uint64_t vm_space_cr3(const struct vm_space *space);
bool vm_space_map(struct vm_space *space,unsigned index,uint64_t phys,bool writable,bool executable);
bool vm_space_check(const struct vm_space *space,uint64_t address,uint64_t length,bool writable);
bool vm_space_check_execute(const struct vm_space *space,uint64_t address,uint64_t length);
bool vm_user_check(uint64_t addr,uint64_t len,bool writable);
/* Debug-only classification of a rejected user memory range; never bypass checks.
 * 0=valid, 1=address/length, 2=page-table chain, 3=absent leaf,
 * 4=not user, 5=unmapped physical page, 6=W^X, 7=write forbidden,
 * 8=unknown PTE flags, 9=physical frame not owned by this VM space. */
int vm_user_check_reason(uint64_t addr,uint64_t len,bool writable);
/* Kernel reads/writes a user's private frames through their physical aliases. */
bool vm_space_copyin(const struct vm_space *space,void *dst,uint64_t src,size_t n);
bool vm_space_copyout(const struct vm_space *space,uint64_t dst,const void *src,size_t n);
bool vm_map(uint64_t virt, uint64_t phys, uint64_t flags);
bool vm_unmap(uint64_t virt);
uint64_t vm_translate(uint64_t virt);
/* Supervisor-only, uncached PCI BAR mappings. Call only for device memory,
 * never RAM. Mappings are shared by all address spaces on the bootstrap CPU.
 * Length may be unaligned. Unmap with the same pointer and length. */
void *vm_ioremap(uint64_t physical,size_t length);
bool vm_iounmap(void *address,size_t length);
#define VM_WRITABLE 2ULL
#define VM_NX (1ULL << 63)
#endif
