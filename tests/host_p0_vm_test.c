/* Host execution of the REAL VM implementation using synthetic physical
 * memory and a test-only CR3 substitute. This covers error rollback without
 * making host tests execute privileged MOV CR3 / INVLPG / RDMSR instructions. */
#define _GNU_SOURCE
#include <kilons/vm.h>
#include <kilons/user_signal.h>
#include "../include/ucontext_abi.h"
#include <kilons/memory.h>
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define POOL_BASE 0x08000000ULL
#define POOL_FRAMES 2048U
#define PAGE 4096ULL
static uint8_t taken[POOL_FRAMES];
static uint8_t mapped[POOL_FRAMES];
static unsigned remaining=POOL_FRAMES;
static unsigned alloc_calls;
static unsigned fail_nth;
static void fail_after(unsigned nth) {fail_nth=nth;alloc_calls=0;}
static uint64_t free_frame_at(unsigned ordinal) {
    for(unsigned i=0;i<POOL_FRAMES;i++)if(!taken[i] && --ordinal==0)
        return POOL_BASE+(uint64_t)i*PAGE;
    assert(0 && "test physical pool exhausted");
    return 0;
}
uint64_t page_alloc(void) {
    if(fail_nth && ++alloc_calls==fail_nth)return 0;
    for(unsigned i=0;i<POOL_FRAMES;i++)if(!taken[i]) {
        taken[i]=1;remaining--;
        /* Real recycled physical frames retain stale page-table entries. */
        memset((void *)(uintptr_t)(POOL_BASE+(uint64_t)i*PAGE),0xa5,PAGE);
        return POOL_BASE+(uint64_t)i*PAGE;
    }
    return 0;
}
bool page_free(uint64_t pa) {
    if(pa<POOL_BASE || pa>=POOL_BASE+POOL_FRAMES*PAGE || (pa&(PAGE-1)))return false;
    unsigned i=(unsigned)((pa-POOL_BASE)/PAGE);
    if(!taken[i] || mapped[i])return false;
    taken[i]=0;remaining++;
    return true;
}
bool page_is_allocated(uint64_t pa) {
    return pa>=POOL_BASE && pa<POOL_BASE+POOL_FRAMES*PAGE && !(pa&(PAGE-1)) &&
           taken[(pa-POOL_BASE)/PAGE];
}
bool page_claim_mapping(uint64_t pa) {
    if(!page_is_allocated(pa))return false;
    unsigned i=(unsigned)((pa-POOL_BASE)/PAGE);
    if(mapped[i])return false;
    mapped[i]=1;return true;
}
bool page_release_mapping(uint64_t pa) {
    if(!page_is_allocated(pa))return false;
    unsigned i=(unsigned)((pa-POOL_BASE)/PAGE);
    if(!mapped[i])return false;
    mapped[i]=0;return true;
}
bool page_is_mapped(uint64_t pa) {
    return page_is_allocated(pa) && mapped[(pa-POOL_BASE)/PAGE];
}
uint32_t memory_free_pages(void){return remaining;}
static uint64_t *words(uint64_t pa){return (uint64_t *)(uintptr_t)pa;}
static void boot_tables(void){
    uint64_t a=page_alloc(),b=page_alloc(),c=page_alloc();
    assert(a && b && c);
    memset(words(a),0,4096);memset(words(b),0,4096);
    for(unsigned i=0;i<512;i++)words(c)[i]=(uint64_t)i*0x200000ULL|0x83ULL;
    words(a)[0]=b|3ULL;words(b)[0]=c|3ULL;
    vm_host_set_cr3(a);
}
static bool anon_empty(const struct vm_space *s) {
    for(unsigned i=0;i<VM_ANON_BITMAP_WORDS;i++)if(s->anon_pages[i])return false;
    return true;
}
static void check_demand_memory(void) {
    static struct vm_space parent,child;
    const uint64_t base=VM_USER_BASE+VM_ANON_FIRST*PAGE;
    unsigned before=remaining;
    uint8_t resident[4]={9,9,9,9},value=0x5a,readback=0xff;
    struct vm_fault_stats old,now;
    vm_get_fault_stats(&old);
    assert(vm_space_create(&parent));
    unsigned tables=remaining;
    assert(vm_space_map_zero(&parent,4,base,true,3)==(int64_t)base);
    assert(remaining==tables && vm_space_validate(&parent));
    assert(vm_space_mincore(&parent,base,4,resident)==0);
    for(unsigned i=0;i<4;i++)assert(!resident[i]);
    assert(vm_space_anon_protection(&parent,base+PAGE,1,0)==0);
    vm_space_activate(&parent);
    assert(!vm_handle_page_fault(base+PAGE,6)); /* PROT_NONE */
    assert(!vm_handle_page_fault(base,4|8)); /* reserved bit */
    fail_after(1);
    assert(!vm_handle_page_fault(base,6) && remaining==tables);
    fail_after(0);
    assert(vm_handle_page_fault(base,6));
    assert(vm_space_copyout(&parent,base,&value,1));
    assert(vm_space_mincore(&parent,base,4,resident)==0 && resident[0] && !resident[1]);
    assert(vm_space_clone(&child,&parent));
    vm_space_activate(&child);
    assert(vm_handle_page_fault(base,7)); /* private write after fork */
    value=0xa5;
    assert(vm_space_copyout(&child,base,&value,1));
    assert(vm_space_copyin(&parent,&readback,base,1) && readback==0x5a);
    assert(vm_space_discard(&child,base,1)==0);
    assert(vm_space_mincore(&child,base,4,resident)==0 && !resident[0]);
    assert(vm_space_copyin(&child,&readback,base,1) && readback==0);
    assert(vm_space_anon_protection(&child,base+PAGE,1,1)==0);
    assert(vm_handle_page_fault(base+PAGE,4));
    assert(vm_space_willneed(&child,base+2*PAGE,2)==0);
    assert(vm_space_mincore(&child,base,4,resident)==0);
    for(unsigned i=0;i<4;i++)assert(resident[i]);
    assert(vm_space_map_zero(&child,1,base,true,7)==-13);
    /* Reserve beyond the old 32 MiB limit without consuming data frames. */
    uint64_t large=base+4*PAGE;
    assert(vm_space_map_zero(&child,8193,large,true,3)==(int64_t)large);
    assert(vm_space_mincore(&child,large+8192*PAGE,1,resident)==0 && !resident[0]);
    assert(vm_space_copyout(&child,large+8192*PAGE,&value,1));
    assert(vm_space_mincore(&child,large+8192*PAGE,1,resident)==0 && resident[0]);
    assert(vm_space_unmap_anonymous(&child,large,8193));
    assert(vm_space_validate(&child) && vm_space_validate(&parent));
    assert(vm_space_unmap_anonymous(&child,base,4));
    vm_space_activate(NULL);
    vm_space_destroy(&child);vm_space_destroy(&parent);
    assert(remaining==before);
    vm_get_fault_stats(&now);
    assert(now.demand_pages>old.demand_pages && now.cow_faults>old.cow_faults &&
           now.cow_copies>old.cow_copies);
}
static void check_image_mapping(void) {
    static struct vm_space space;
    static uint8_t used[VM_IMAGE_PAGES],writable[VM_IMAGE_PAGES],executable[VM_IMAGE_PAGES];
    unsigned before=remaining;
    used[0]=used[1]=1;
    executable[0]=1;writable[1]=1;
    assert(vm_space_create(&space));
    writable[0]=1;
    unsigned tables=remaining;
    assert(!vm_space_load_image(&space,used,writable,executable) && remaining==tables);
    writable[0]=0;
    vm_space_activate(&space);
    assert(!vm_space_load_image(&space,used,writable,executable));
    vm_space_activate(NULL);
    fail_after(2);
    assert(!vm_space_load_image(&space,used,writable,executable));
    assert(space.owned[0] && !space.owned[1] && remaining==tables-1);
    fail_after(0);
    vm_space_destroy(&space);
    assert(remaining==before);
    assert(vm_space_create(&space));
    assert(vm_space_load_image(&space,used,writable,executable));
    assert(vm_space_validate(&space));
    assert(vm_space_check_execute(&space,VM_USER_BASE,1));
    assert(!vm_space_check_execute(&space,VM_USER_BASE+PAGE,1));
    assert(!vm_space_check(&space,VM_USER_BASE,1,true));
    assert(vm_space_check(&space,VM_USER_BASE+PAGE,1,true));
    uint8_t byte=0xff;
    assert(vm_space_copyin(&space,&byte,VM_USER_BASE,1) && byte==0);
    assert(!vm_space_load_image(&space,used,writable,executable));
    vm_space_destroy(&space);
    assert(remaining==before);
    puts("ELF batch mapping permissions / allocation failure / release PASS");
}
static void check_signal_frames(void) {
    static struct vm_space vm;
    memset(&vm,0,sizeof vm);
    assert(vm_space_create(&vm));
    uint64_t code=page_alloc();
    assert(code);
    static const uint8_t restorer[KILONS_SIGNAL_RESTORER_BYTES]={
        0xb8,0x0f,0x00,0x00,0x00,0xcd,0x80
    };
    memcpy((void *)(uintptr_t)(code+64),restorer,sizeof restorer);
    assert(vm_space_map(&vm,0,code,false,true));
    assert(vm_space_map(&vm,1,page_alloc(),true,false));
    assert(vm_space_check_execute(&vm,VM_USER_BASE,1));
    assert(!vm_space_check_execute(&vm,VM_USER_BASE+PAGE,1));
    uint64_t data=VM_USER_BASE+PAGE,trampoline=VM_USER_BASE+64;
    struct user_action action={.handler=VM_USER_BASE,.mask=1UL<<SIGUSR2,.flags=SA_RESTART};
    assert(vm_space_copyout(&vm,data,&action,sizeof action));
    struct user_context call={.rdi=SIGUSR1,.rsi=data,.r10=trampoline};
    struct user_signals state={0};
    assert(signal_action(&state,&vm,&call)==0);
    call.r10=trampoline+16;
    assert(signal_action(&state,&vm,&call)==-14);
    call.r10=trampoline;
    struct user_context interrupted={.rsp=data+PAGE,.rip=VM_USER_BASE+128,.rax=(uint64_t)-4,.flags=0x602,.cs=0x2b,.ss=0x33};
    struct user_context live=interrupted;
    assert(signal_enter(&state,&vm,&live,SIGUSR1));
    assert(live.rip==action.handler && live.rdi==SIGUSR1 && live.rsp%16==8 && !(live.flags&0x400));
    uint64_t ret=0;
    assert(vm_space_copyin(&vm,&ret,live.rsp,sizeof ret) && ret==trampoline);
    signal_queue(&state,SIGUSR2);
    assert(!signal_ready(&state));
    live.rip=action.handler+2;
    assert(!signal_return(&state,&vm,&live) && state.depth==1);
    live.rip=trampoline+KILONS_SIGNAL_RESTORER_BYTES;
    assert(signal_return(&state,&vm,&live) && !memcmp(&live,&interrupted,sizeof live));
    assert(signal_ready(&state)==SIGUSR2 && !signal_return(&state,&vm,&live));
    live.rsp=VM_USER_BASE+16;
    assert(!signal_enter(&state,&vm,&live,SIGUSR1) && !state.depth);
    live.rsp=0;
    assert(!signal_enter(&state,&vm,&live,SIGUSR1) && !state.depth);
    signal_after_exec(&state);
    assert(!state.actions[SIGUSR1].handler && signal_ready(&state)==SIGUSR2);
    signal_discard(&state,SIGUSR2);
    action.flags=KILONS_SA_SIGINFO;
    action.mask=0;
    assert(vm_space_copyout(&vm,data,&action,sizeof action));
    assert(signal_action(&state,&vm,&call)==0);
    struct kilons_siginfo queued={.si_signo=SIGUSR1,.si_code=KILONS_SI_QUEUE,.si_value={.sival_int=123}};
    assert(!signal_queue_info(&state,SIGUSR1,&queued,true));
    queued.si_value.sival_int=456;
    assert(!signal_queue_info(&state,SIGUSR1,&queued,true));
    assert(signal_take(&state,SIGUSR1,&queued) && queued.si_value.sival_int==123);
    assert(signal_take(&state,SIGUSR1,&queued) && queued.si_value.sival_int==456);
    assert(!signal_take(&state,SIGUSR1,&queued));
    state.delivery=queued;
    live=interrupted;
    assert(signal_enter(&state,&vm,&live,SIGUSR1) && live.rdx && live.rsi);
    kilons_ucontext_t context;
    assert(vm_space_copyin(&vm,&context,live.rdx,sizeof context));
    assert(context.uc_mcontext.gregs[16]==interrupted.rip && context.uc_mcontext.gregs[15]==interrupted.rsp);
    uint32_t info_words[8];
    assert(vm_space_copyin(&vm,info_words,live.rsi,sizeof info_words) && info_words[6]==456);
    context.uc_mcontext.gregs[13]=12345;
    context.uc_sigmask[0]=1UL<<(SIGUSR2-1);
    assert(vm_space_copyout(&vm,live.rdx,&context,sizeof context));
    live.rip=trampoline+KILONS_SIGNAL_RESTORER_BYTES;
    interrupted.rax=12345;
    assert(signal_return(&state,&vm,&live) && !memcmp(&live,&interrupted,sizeof live));
    assert(state.mask==(1UL<<SIGUSR2));
    vm_space_destroy(&vm);
}
int main(void){
    void *pool=mmap((void *)(uintptr_t)POOL_BASE,POOL_FRAMES*PAGE,PROT_READ|PROT_WRITE,
                    MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
    if(pool==MAP_FAILED){puts("low-address test memory unavailable");return 77;}
    boot_tables();
    assert(vm_init() && vm_user_init());
    check_demand_memory();
    check_image_mapping();
    /* Device mappings may be unaligned, must not alias, and must be unmapped
     * with the exact original span. They never claim allocator-owned pages. */
    assert(!vm_ioremap(0x1000,4096) && !vm_ioremap(UINT64_MAX,2));
    void *mmio=vm_ioremap(0xfebf0123ULL,6000);
    assert(mmio && vm_translate((uintptr_t)mmio)==0xfebf0123ULL);
    assert(vm_translate((uintptr_t)mmio+5999)==0xfebf0123ULL+5999);
    assert(!vm_ioremap(0xfebf1000ULL,4096));
    assert(!vm_iounmap(mmio,5999) && vm_iounmap(mmio,6000));
    assert(!vm_translate((uintptr_t)mmio) && !vm_iounmap(mmio,6000));
    check_signal_frames();
    assert(vm_space_selftest()); /* Includes clone/private copy and anonymous mapping */
    /* Every step of address-space creation must unwind partial allocations. */
    for(unsigned failure=1;failure<=4;failure++) {
        static struct vm_space s;
        memset(&s,0,sizeof s);unsigned before=remaining;
        fail_after(failure);
        assert(!vm_space_create(&s));
        assert(!s.pml4 && !s.pdpt && !s.pd && !s.pt);
        assert(remaining==before);
    }
    fail_after(0);
    /* Inaccessible physical aliases at every page-table allocation point
     * must free the failed frame and all earlier table pages. */
    for(unsigned failure=1;failure<=4;failure++) {
        static struct vm_space s;
        memset(&s,0,sizeof s);unsigned before=remaining;
        vm_host_fail_phys_access_for(free_frame_at(failure));
        assert(!vm_space_create(&s));
        assert(!s.pml4 && !s.pdpt && !s.pd && !s.pt);
        assert(remaining==before);
    }
    static struct vm_space source;
    memset(&source,0,sizeof source);
    assert(vm_space_create(&source));
    for(unsigned i=0;i<2;i++) {
        uint64_t pa=page_alloc();assert(pa && vm_space_map(&source,i,pa,true,false));
        memset((void *)(uintptr_t)pa,(int)(i+1),4096);
    }
    /* Simulate the CPU's A/D updates after the first user-mode instruction.
     * The original P0 chain equality incorrectly treated valid hardware
     * state as corruption and caused write(1, ...) to return EFAULT. */
    uint64_t *user_pml4=words(source.pml4);
    uint64_t *user_pdpt=words(source.pdpt);
    uint64_t *user_pd=words(source.pd);
    uint64_t *user_pt=words(source.pt);
    user_pml4[0]|=1ULL<<5;
    user_pdpt[0]|=1ULL<<5;
    user_pd[VM_USER_BASE>>21]|=1ULL<<5;
    user_pt[0]|=(1ULL<<5)|(1ULL<<6);
    user_pt[1]|=(1ULL<<5)|(1ULL<<6);
    assert(vm_space_validate(&source));
    assert(vm_space_check(&source,VM_USER_BASE+8,32,false));
    vm_space_activate(&source);
    assert(vm_user_check(VM_USER_BASE+8,32,false));
    assert(vm_user_check_reason(VM_USER_BASE+8,32,false)==0);
    vm_space_activate(NULL);
    /* Unsupported flag changes still fail closed. */
    user_pml4[0]|=1ULL<<4;
    assert(!vm_space_validate(&source));
    assert(!vm_space_check(&source,VM_USER_BASE,1,false));
    user_pml4[0]&=~(1ULL<<4);
    user_pt[0]|=1ULL<<4;
    assert(!vm_space_validate(&source));
    user_pt[0]&=~(1ULL<<4);
    assert(vm_space_validate(&source));
    /* A malformed but present leaf must never pass a syscall pointer check. */
    user_pt[0]|=1ULL<<4;
    assert(!vm_space_check(&source,VM_USER_BASE+8,1,false));
    vm_space_activate(&source);
    assert(!vm_user_check(VM_USER_BASE+8,1,false));
    assert(vm_user_check_reason(VM_USER_BASE+8,1,false)==2);
    vm_space_activate(NULL);
    user_pt[0]&=~(1ULL<<4);
    /* Reject a stale non-present PTE rather than overwriting metadata. */
    user_pt[3]=1ULL<<5;
    uint64_t unused=page_alloc();assert(unused);
    assert(!vm_space_map(&source,3,unused,true,false));
    assert(page_free(unused));
    user_pt[3]=0;
    /* Privilege escalation in a second PDE or PML4 slot is not part of the
     * user region, but still grants the CPU access if it goes unnoticed. */
    {
        uint64_t old_pd_other=user_pd[17];
        user_pd[17]|=4ULL;
        assert(!vm_space_validate(&source));
        user_pd[17]=old_pd_other;
        user_pml4[1]=user_pml4[0];
        assert(!vm_space_validate(&source));
        user_pml4[1]=0;
        assert(vm_space_validate(&source));
    }
    static struct vm_space post_access_clone;
    memset(&post_access_clone,0,sizeof post_access_clone);
    assert(vm_space_clone(&post_access_clone,&source));
    assert(vm_space_validate(&post_access_clone));
    vm_space_destroy(&post_access_clone);
    static struct vm_space alias;
    memset(&alias,0,sizeof alias);
    assert(vm_space_create(&alias));
    uint64_t owned_alias=words(source.pt)[0]&0x000ffffffffff000ULL;
    assert(!vm_space_map(&alias,0,owned_alias,true,false));
    assert(!page_free(owned_alias));
    vm_space_destroy(&alias);
    uint64_t owned=words(source.pt)[0]&0x000ffffffffff000ULL;
    assert(vm_space_map(&source,2,owned,true,false)==false); /* no aliases */
    assert(!vm_space_map(&source,2,POOL_BASE+5000*PAGE,true,false));
    for(unsigned failure=1;failure<=4;failure++) {
        static struct vm_space dst;
        memset(&dst,0,sizeof dst);unsigned before=remaining;
        uint64_t old0=words(source.pt)[0],old1=words(source.pt)[1];
        fail_after(failure);
        assert(!vm_space_clone(&dst,&source));
        assert(!dst.pml4 && !dst.pt && remaining==before);
        assert(words(source.pt)[0]==old0 && words(source.pt)[1]==old1);
        assert(vm_space_validate(&source));
    }
    fail_after(0);
    /* Read-only pages are copied eagerly. A failure while copying one
     * must also roll back any COW registrations made earlier. */
    {
        static struct vm_space ro,dst;
        memset(&ro,0,sizeof ro);
        memset(&dst,0,sizeof dst);
        assert(vm_space_create(&ro));
        uint64_t frame=page_alloc();assert(frame && vm_space_map(&ro,0,frame,false,true));
        unsigned before=remaining;
        vm_host_fail_phys_access_for(frame);
        assert(!vm_space_clone(&dst,&ro) && remaining==before);
        assert(vm_space_validate(&ro));
        fail_after(5);
        assert(!vm_space_clone(&dst,&ro) && remaining==before);
        fail_after(0);
        vm_space_destroy(&ro);
    }
    static struct vm_space cloned;
    memset(&cloned,0,sizeof cloned);
    assert(vm_space_clone(&cloned,&source));
    uint8_t change=99,read_back=0;
    assert((words(cloned.pt)[0]&0x000ffffffffff000ULL)==
           (words(source.pt)[0]&0x000ffffffffff000ULL));
    assert(!(words(cloned.pt)[0]&2) && !(words(source.pt)[0]&2));
    vm_space_activate(&cloned);
    assert(!vm_handle_cow_fault(VM_USER_BASE,5)); /* read fault */
    fail_after(1);
    assert(!vm_handle_cow_fault(VM_USER_BASE,7)); /* allocation failed */
    assert(vm_space_validate(&cloned));
    fail_after(0);
    assert(vm_handle_cow_fault(VM_USER_BASE,7));
    assert(!vm_handle_cow_fault(VM_USER_BASE,7));
    vm_space_activate(NULL);
    assert(vm_space_copyout(&cloned,VM_USER_BASE+1,&change,1));
    assert(vm_space_copyin(&source,&read_back,VM_USER_BASE+1,1) && read_back==1);
    vm_space_destroy(&cloned);
    /* Anonymous mapping failure must not leak any partial mappings/frames. */
    for(unsigned failure=1;failure<=8;failure++) {
        unsigned before=remaining;
        fail_after(failure);
        assert(!vm_space_anonymous(&source,8));
        assert(anon_empty(&source) && remaining==before);
        assert(vm_space_validate(&source));
    }
    fail_after(0);
    {
        unsigned before=remaining;
        vm_host_fail_phys_access_for(free_frame_at(1));
        assert(!vm_space_anonymous(&source,1));
        assert(anon_empty(&source) && remaining==before);
        assert(vm_space_validate(&source));
    }
    uint64_t anon=vm_space_anonymous(&source,2);
    assert(anon);
    uint64_t *leaves=words(source.pt);
    unsigned first=(unsigned)((anon-VM_USER_BASE)/PAGE);
    uint64_t saved=leaves[first+1];
    leaves[first+1]=0; /* deliberately corrupt one leaf in the test fixture */
    assert(!vm_space_unmap_anonymous(&source,anon,2));
    assert(!vm_space_protect_anonymous(&source,anon,2,false));
    assert(leaves[first]!=0); /* no partial destructive operation */
    leaves[first+1]=saved;
    assert(vm_space_protect_anonymous(&source,anon,2,false));
    assert(!vm_space_copyout(&source,anon,&change,1));
    assert(vm_space_copyin(&source,&read_back,anon,1) && read_back==0);
    assert(vm_space_unmap_anonymous(&source,anon,2));
    /* Partial unmap leaves a reusable hole; filling it must keep the
     * surrounding anonymous pages and ownership bitmap intact. */
    unsigned before_fragment=remaining;
    uint64_t arena=vm_space_anonymous(&source,8);
    assert(arena && vm_space_validate(&source));
    assert(vm_space_unmap_anonymous(&source,arena+3*PAGE,1));
    uint64_t refill=vm_space_anonymous(&source,1);
    assert(refill==arena+3*PAGE && vm_space_validate(&source));
    assert(vm_space_unmap_anonymous(&source,arena,8));
    assert(remaining==before_fragment && vm_space_validate(&source));
    {
        static struct vm_space other;
        memset(&other,0,sizeof other);
        int64_t location=vm_space_map_region(&source,2,0,false,true,3,NULL,NULL);
        assert(location>0);
        uint64_t base=(uint64_t)location;
        unsigned char byte=19,seen=0;
        assert(vm_space_copyout(&source,base,&byte,1));
        assert(vm_space_clone(&other,&source));
        assert(vm_space_copyin(&other,&seen,base,1) && seen==19);
        byte=75;
        assert(vm_space_copyout(&other,base,&byte,1));
        assert(vm_space_copyin(&source,&seen,base,1) && seen==75);
        assert(vm_space_anon_protection(&other,base,1,0)==0);
        assert(!vm_space_check(&other,base,1,false) && vm_space_check(&source,base,1,true));
        assert(vm_space_anon_protection(&source,base,1,5)==-13);
        unsigned saved=remaining;
        fail_after(2);
        assert(vm_space_map_region(&source,2,base,true,true,1,NULL,NULL)==-12);
        fail_after(0);
        assert(remaining==saved && vm_space_check(&source,base,2*PAGE,true));
        assert(vm_space_copyin(&source,&seen,base,1) && seen==75);
        assert(vm_space_map_region(&source,1,base,true,false,3,NULL,NULL)==location);
        assert(vm_space_copyin(&source,&seen,base,1) && seen==0);
        assert(vm_space_unmap_anonymous(&source,base,2));
        assert(vm_space_anon_protection(&other,base,1,1)==0);
        assert(vm_space_copyin(&other,&seen,base,1) && seen==75);
        vm_space_destroy(&other);
        assert(remaining==before_fragment && vm_space_validate(&source));
    }
    /* A partially invalid cross-page range must not modify its first page.
     * The copy routine validates the COMPLETE destination before copying. */
    uint64_t a=page_alloc();assert(a && vm_space_map(&source,4,a,true,false));
    assert(vm_space_validate(&source));
    uint8_t cross[32];memset(cross,0xe7,sizeof cross);
    uint8_t read_one=0;
    assert(!vm_space_copyout(&source,VM_USER_BASE+5*PAGE-8,cross,sizeof cross));
    assert(vm_space_copyin(&source,&read_one,VM_USER_BASE+5*PAGE-8,1) && read_one==0xa5);
    uint64_t second=page_alloc();assert(second && vm_space_map(&source,5,second,true,false));
    vm_host_fail_phys_access_for(second);
    assert(!vm_space_copyout(&source,VM_USER_BASE+5*PAGE-8,cross,sizeof cross));
    uint8_t untouched[8];memset(untouched,0,sizeof untouched);
    assert(vm_space_copyin(&source,untouched,VM_USER_BASE+5*PAGE-8,sizeof untouched));
    for(unsigned i=0;i<sizeof untouched;i++)assert(untouched[i]==0xa5);
    assert(page_release_mapping(second) && page_free(second));
    words(source.pt)[5]=0;
    source.owned[5]=0;
    /* A page-table page cannot be aliased into userspace. */
    assert(!vm_space_map(&source,5,source.pt,true,false));
    assert(!vm_space_map(&source,5,source.pml4,true,false));
    uint64_t *source_pt=words(source.pt);
    uint64_t saved_pte=source_pt[0];
    /* W+X after corrupting an NX bit is rejected even for read-only access. */
    source_pt[0]&=~(1ULL<<63);
    assert(!vm_space_validate(&source));
    assert(!vm_space_check(&source,VM_USER_BASE,1,true));
    source_pt[0]=saved_pte;
    assert(vm_space_validate(&source));
    /* An ownership-preserving alias nevertheless violates the 1-owner PTE
     * invariant. It must not be cloned or silently accepted. */
    saved_pte=source_pt[4];
    source_pt[5]=saved_pte;
    unsigned before_clone_fail=remaining;
    static struct vm_space invalid_clone;
    memset(&invalid_clone,0,sizeof invalid_clone);
    assert(!vm_space_validate(&source));
    assert(!vm_space_clone(&invalid_clone,&source));
    assert(remaining==before_clone_fail);
    source_pt[5]=0;
    assert(vm_space_validate(&source));
    /* Damage a page-table link; user-pointer checks must fail closed. */
    uint64_t *pd=words(source.pd),old_pd=pd[VM_USER_BASE>>21];
    pd[VM_USER_BASE>>21]=0;
    assert(!vm_space_validate(&source));
    assert(!vm_space_check(&source,VM_USER_BASE,1,false));
    pd[VM_USER_BASE>>21]=old_pd;
    assert(vm_space_validate(&source));
    /* Repeat fork and anonymous map/release and verify no frames are
     * lost. This remains a deterministic host stress, not real CR3/IRQ. */
    for(unsigned repeat=0;repeat<2000;repeat++) {
        static struct vm_space attempt;
        memset(&attempt,0,sizeof attempt);
        unsigned before_cycle=remaining;
        assert(vm_space_clone(&attempt,&source));
        assert(vm_space_validate(&attempt));
        uint64_t slot=vm_space_anonymous(&attempt,3);
        assert(slot);
        assert(vm_space_validate(&attempt));
        assert(vm_space_protect_anonymous(&attempt,slot,3,false));
        assert(!vm_space_copyout(&attempt,slot,cross,1));
        assert(vm_space_unmap_anonymous(&attempt,slot,3));
        vm_space_destroy(&attempt);
        assert(remaining==before_cycle);
    }
    vm_space_destroy(&source);
    /* A PTE pointing to another process's perfectly valid mapped frame
     * used to pass the global bitmap test. It must now fail OWNER checks.
     * Destruction must free only its original frame, not the victim's. */
    {
        unsigned before=remaining;
        static struct vm_space attacker,victim;
        memset(&attacker,0,sizeof attacker);
        memset(&victim,0,sizeof victim);
        assert(vm_space_create(&attacker) && vm_space_create(&victim));
        uint64_t left=page_alloc(),right=page_alloc();
        assert(left && right && left!=right);
        assert(vm_space_map(&attacker,0,left,true,false));
        assert(vm_space_map(&victim,0,right,true,false));
        assert(vm_space_validate(&attacker) && vm_space_validate(&victim));
        uint64_t old=words(attacker.pt)[0];
        words(attacker.pt)[0]=(old&~0x000ffffffffff000ULL)|right;
        assert(!vm_space_validate(&attacker));
        assert(!vm_space_check(&attacker,VM_USER_BASE,1,false));
        vm_space_activate(&attacker);
        assert(!vm_user_check(VM_USER_BASE,1,false));
        assert(vm_user_check_reason(VM_USER_BASE,1,false)==9);
        vm_space_activate(NULL);
        vm_space_destroy(&attacker);
        assert(!page_is_allocated(left));
        assert(page_is_allocated(right) && page_is_mapped(right));
        assert(vm_space_validate(&victim));
        uint64_t byte=0x7f,got=0;
        assert(vm_space_copyout(&victim,VM_USER_BASE,&byte,1));
        assert(vm_space_copyin(&victim,&got,VM_USER_BASE,1) && got==byte);
        vm_space_destroy(&victim);
        assert(remaining==before);
    }
    /* Non-present but nonzero leaf flags are corruption, not a free slot. */
    {
        unsigned before=remaining;
        static struct vm_space target;
        memset(&target,0,sizeof target);
        assert(vm_space_create(&target));
        uint64_t *leaves=words(target.pt);
        leaves[0]=2;
        uint64_t frame=page_alloc();assert(frame);
        assert(!vm_space_map(&target,0,frame,true,false));
        assert(!vm_space_validate(&target));
        assert(!page_is_mapped(frame));
        leaves[0]=0;
        assert(page_free(frame));
        vm_space_destroy(&target);
        assert(remaining==before);
    }
    /* Exercise mappings across bitmap words, including holes and clone. */
    /* Multiple mappings of the same file page must remain valid aliases
     * within one address space and across fork. Private aliases are forbidden. */
    {
        unsigned before=remaining;
        static struct vm_space target,copy;
        memset(&target,0,sizeof target);
        memset(&copy,0,sizeof copy);
        assert(vm_space_create(&target));
        uint64_t frame=page_alloc();
        assert(frame && page_claim_mapping(frame));
        memset((void *)(uintptr_t)frame,0,PAGE);
        unsigned id=vm_shared_cache_create(frame);
        assert(id);
        uint16_t ids[]={(uint16_t)id};
        uint64_t frames[]={frame};
        int64_t a=vm_space_map_shared_region(&target,1,0,false,3,frames,ids);
        int64_t b=vm_space_map_shared_region(&target,1,0,false,3,frames,ids);
        assert(a>0 && b>0 && a!=b && vm_space_validate(&target));
        unsigned char value=0x5a,got=0;
        assert(vm_space_copyout(&target,(uint64_t)a,&value,1));
        assert(vm_space_copyin(&target,&got,(uint64_t)b,1) && got==value);
        assert(vm_space_clone(&copy,&target) && vm_space_validate(&copy));
        assert(vm_space_anon_protection(&copy,(uint64_t)b,1,0)==0);
        assert(!vm_space_check(&copy,(uint64_t)b,1,false));
        assert(vm_space_mapping_read(&copy,(uint64_t)b,&got,1) && got==value);
        assert(vm_space_unmap_anonymous(&target,(uint64_t)a,1));
        assert(vm_space_unmap_anonymous(&target,(uint64_t)b,1));
        vm_space_destroy(&copy);vm_space_destroy(&target);
        assert(vm_shared_cache_references(id,frame)==1);
        assert(vm_shared_cache_release(id,frame) && remaining==before);
    }
    {
        unsigned before=remaining;
        static struct vm_space target,copy;
        memset(&target,0,sizeof target);
        memset(&copy,0,sizeof copy);
        assert(vm_space_create(&target));
        uint64_t start=vm_space_anonymous(&target,130);
        assert(start && vm_space_anon_range_mapped(&target,start,130));
        unsigned char value=0x73,got=0;
        assert(vm_space_copyout(&target,start+65*PAGE,&value,1));
        assert(vm_space_unmap_anonymous(&target,start+63*PAGE,3));
        assert(!vm_space_anon_range_mapped(&target,start,130));
        assert(vm_space_map_region(&target,3,start+63*PAGE,true,false,3,NULL,NULL)==
               (int64_t)(start+63*PAGE));
        assert(vm_space_validate(&target) && vm_space_clone(&copy,&target));
        assert(vm_space_copyin(&copy,&got,start+65*PAGE,1) && got==0);
        assert(vm_space_unmap_anonymous(&copy,start,130));
        vm_space_destroy(&copy);vm_space_destroy(&target);
        assert(remaining==before);
    }
    /* A corrupted anonymous mapping is refused before any page is freed. */
    {
        unsigned before=remaining;
        static struct vm_space target;
        memset(&target,0,sizeof target);
        assert(vm_space_create(&target));
        uint64_t start=vm_space_anonymous(&target,2);
        assert(start);
        assert(!vm_space_unmap_anonymous(&target,start+PAGE,UINT32_MAX));
        assert(!vm_space_protect_anonymous(&target,start+PAGE,UINT32_MAX,false));
        unsigned first=(unsigned)((start-VM_USER_BASE)/PAGE);
        uint64_t saved=target.owned[first+1];
        target.owned[first+1]=0;
        assert(!vm_space_protect_anonymous(&target,start,2,false));
        assert(!vm_space_unmap_anonymous(&target,start,2));
        target.owned[first+1]=saved;
        assert(vm_space_validate(&target));
        assert(vm_space_unmap_anonymous(&target,start,2));
        vm_space_destroy(&target);
        assert(remaining==before);
    }
    /* Cross two leaf tables, fork, change protections and reclaim. */
    {
        unsigned before=remaining;
        static struct vm_space large,copy;
        memset(&large,0,sizeof large);
        memset(&copy,0,sizeof copy);
        assert(vm_space_create(&large));
        uint64_t base=vm_space_anonymous(&large,600);
        assert(base && vm_space_validate(&large));
        uint64_t crossing=base+512*PAGE-1;
        unsigned char data[2]={17,29},got[2]={0};
        assert(vm_space_copyout(&large,crossing,data,2));
        assert(vm_space_clone(&copy,&large));
        data[0]=42;data[1]=43;
        assert(vm_space_copyout(&copy,crossing,data,2));
        assert(vm_space_copyin(&large,got,crossing,2) && got[0]==17 && got[1]==29);
        assert(vm_space_protect_anonymous(&copy,base+511*PAGE,4,false));
        assert(!vm_space_copyout(&copy,crossing,data,2));
        assert(vm_space_unmap_anonymous(&copy,base+511*PAGE,4));
        vm_space_destroy(&copy);vm_space_destroy(&large);
        assert(remaining==before);
    }
    /* A corrupted source PTE must not turn into an invalid copied mapping. */
    static struct vm_space bad,badcopy;
    memset(&bad,0,sizeof bad);
    memset(&badcopy,0,sizeof badcopy);
    assert(vm_space_create(&bad));
    uint64_t phys=page_alloc();assert(phys);
    assert(vm_space_map(&bad,0,phys,true,false));
    uint64_t pte=words(bad.pt)[0];
    words(bad.pt)[0]=(pte&~0x000ffffffffff000ULL)|(POOL_BASE+5000*PAGE);
    unsigned before_bad=remaining;
    assert(!vm_space_clone(&badcopy,&bad) && remaining==before_bad);
    assert(!vm_space_check(&bad,VM_USER_BASE,1,false));
    words(bad.pt)[0]=pte;
    vm_space_destroy(&bad);
    /* 3 bootstrap pages, 2 test/heap PTs and 8 device-window PTs. */
    assert(remaining==POOL_FRAMES-13);
    assert(munmap(pool,POOL_FRAMES*PAGE)==0);
    puts("P0 VM poison-frame / table failure / clone rollback / ownership PASS");
    return 0;
}
