#include <kilons/smp.h>
#include <kilons/limine.h>
#include <kilons/smp_topology.h>
#include <kilons/amd64_smp.h>
#include <kilons/tss.h>
#include <kilons/fpu.h>

/* One BSP and an independent mailbox per CPU. Boot jobs run with interrupts
 * disabled; user dispatch uses per-CPU state and the kernel dispatcher lock. */
/* First two offsets are also used by ring3.S. GS is kernel-owned. */
struct cpu_local {
    uint64_t launcher_rsp,launcher_fpu;
    uint32_t index;
    uint32_t pad;
    uint64_t active_cr3,request,ack,address,target;
    bool online;
} __attribute__((aligned(64)));
static struct cpu_local cpus[SMP_MAX_CPUS];
_Static_assert(offsetof(struct cpu_local,index)==16,"GS index offset");
static bool users_enabled;
/* FIFO tickets also let waiters service TLB requests while interrupts are masked. */
static uint32_t kernel_next,kernel_serving;
#ifndef KILONS_SMP_TEST
static bool lapic_ready;
static uint64_t shoot_sequence;
static uint32_t cpu_apic[SMP_MAX_CPUS];
#endif
#ifndef KILONS_SMP_TEST
static void set_local(unsigned index) {
    cpus[index].index=index;
    uint64_t p=(uint64_t)(uintptr_t)&cpus[index];
    __asm__ volatile("wrmsr"::"c"(0xc0000101U),"a"((uint32_t)p),"d"((uint32_t)(p>>32)):"memory");
    __asm__ volatile("wrmsr"::"c"(0xc0000102U),"a"(0U),"d"(0U):"memory");
    /* Users must not be able to modify the kernel GS base. */
    uint64_t cr4;__asm__ volatile("mov %%cr4,%0":"=r"(cr4));
    cr4&=~(UINT64_C(1)<<16);
    __asm__ volatile("mov %0,%%cr4"::"r"(cr4):"memory");
}
unsigned smp_cpu_index(void) {
    unsigned i;__asm__ volatile("movl %%gs:16,%0":"=r"(i));return i;
}
void smp_local_init_bsp(void){set_local(0);cpus[0].online=true;}
#else
unsigned smp_cpu_index(void){return 0;}
void smp_local_init_bsp(void){}
#endif
bool smp_is_secondary(void){return smp_cpu_index()!=0;}
void smp_set_active_cr3(uint64_t value){cpus[smp_cpu_index()].active_cr3=value;}
#ifndef KILONS_SMP_TEST
static void poll_shootdown(void) {
    struct cpu_local *c=&cpus[smp_cpu_index()];
    uint64_t request=__atomic_load_n(&c->request,__ATOMIC_ACQUIRE);
    if(request==__atomic_load_n(&c->ack,__ATOMIC_RELAXED))return;
    uint64_t cr3;__asm__ volatile("mov %%cr3,%0":"=r"(cr3));
    if(!c->target || (cr3&~4095ULL)==c->target) {
        if(c->address==UINT64_MAX) __asm__ volatile("mov %0,%%cr3"::"r"(cr3):"memory");
        else __asm__ volatile("invlpg (%0)"::"r"(c->address):"memory");
    }
    __atomic_store_n(&c->ack,request,__ATOMIC_RELEASE);
}
#else
static void poll_shootdown(void){}
#endif
void smp_poll_tlb(void) {poll_shootdown();}
void smp_tlb_interrupt(void) {
    poll_shootdown();
#ifndef KILONS_SMP_TEST
    lapic_eoi();
#endif
}
void smp_timer_interrupt(void){
#ifndef KILONS_SMP_TEST
    lapic_eoi();
#endif
}
bool smp_timer_slice(void){return true;}
void smp_kernel_lock(void) {
#ifndef KILONS_SMP_TEST
    __asm__ volatile("cli":::"memory");
#endif
    uint32_t ticket=__atomic_fetch_add(&kernel_next,1,__ATOMIC_RELAXED);
    while(__atomic_load_n(&kernel_serving,__ATOMIC_ACQUIRE)!=ticket) {
        poll_shootdown();
        __asm__ volatile("pause":::"memory");
    }
}
void smp_kernel_unlock(void){__atomic_fetch_add(&kernel_serving,1,__ATOMIC_RELEASE);}
void smp_enable_users(void){__atomic_store_n(&users_enabled,true,__ATOMIC_RELEASE);}
#define WORKERS SMP_MAX_CPUS
#define START_SPINS 50000000U
enum { OFFLINE, STARTING, IDLE, RESERVED, QUEUED, RUNNING, DONE };
struct worker {
    uint64_t state;
    uint32_t apic_id;
    uint64_t kernel_cr3;
    smp_work_fn fn;
    void *argument;
};
static struct worker workers[WORKERS];
static unsigned worker_count;
static bool started;
static uint64_t completed_jobs;
void smp_tlb_broadcast(uint64_t target,uint64_t address) {
#ifndef KILONS_SMP_TEST
    if(!lapic_ready || !__atomic_load_n(&users_enabled,__ATOMIC_ACQUIRE))return;
    /* The caller serializes page-table mutations under the kernel lock.
     * A CPU spinning for that lock also services its mailbox. */
    unsigned self=smp_cpu_index();
    uint64_t seq=++shoot_sequence;
    if(!seq)seq=++shoot_sequence;
    for(unsigned index=0;index<=worker_count;index++) {
        if(index==self || !__atomic_load_n(&cpus[index].online,__ATOMIC_ACQUIRE))continue;
        struct cpu_local *c=&cpus[index];c->target=target;c->address=address;
        __atomic_store_n(&c->request,seq,__ATOMIC_RELEASE);
        if(!lapic_send(cpu_apic[index],0xf1))for(;;)__asm__ volatile("cli; hlt");
    }
    for(unsigned i=0;i<=worker_count;i++) {
        if(i==self || !__atomic_load_n(&cpus[i].online,__ATOMIC_ACQUIRE))continue;
        while(__atomic_load_n(&cpus[i].ack,__ATOMIC_ACQUIRE)!=seq)__asm__ volatile("pause":::"memory");
    }
#else
    (void)target;(void)address;
#endif
}
#define STATE_MASK UINT64_C(7)
#define SLOT_BITS 9U
#define SLOT_MASK ((1U<<SLOT_BITS)-1U)
#define MAX_GENERATION (INT32_MAX>>SLOT_BITS)
static uint64_t load(const uint64_t *p){return __atomic_load_n(p,__ATOMIC_ACQUIRE);}
static void store(uint64_t *p,uint64_t value){__atomic_store_n(p,value,__ATOMIC_RELEASE);}
static bool change_state(struct worker *w,uint64_t *expected,uint64_t next) {
    return __atomic_compare_exchange_n(&w->state,expected,next,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
#ifndef KILONS_SMP_TEST
static void pause_cpu(void) {
    __asm__ volatile("pause" ::: "memory");
}
#endif
static bool run_one(struct worker *w) {
    uint64_t expected=load(&w->state);
    if((expected&STATE_MASK)!=QUEUED)return false;
    uint64_t generation=expected&~STATE_MASK;
    if(!change_state(w,&expected,generation|RUNNING))return false;
    w->fn(w->argument);
    __atomic_add_fetch(&completed_jobs,1,__ATOMIC_RELAXED);
    store(&w->state,generation|DONE);
    return true;
}
#ifndef KILONS_SMP_TEST
static __attribute__((noreturn)) void ap_entry(struct limine_mp_info *info) {
    __asm__ volatile("cli; cld" ::: "memory");
    struct worker *w=(struct worker *)(uintptr_t)info->extra_argument;
    unsigned index=(unsigned)(w-workers)+1;
    set_local(index);
    uint64_t cr3=w->kernel_cr3;
    __asm__ volatile("mov %0,%%cr3" :: "r"(cr3) : "memory");
    cpus[index].active_cr3=cr3;
    tss_init_cpu(index);
    interrupt_load_cpu();
    struct fpu_state initial;fpu_init(&initial);
    if(lapic_ready)lapic_init_cpu(false);
    __atomic_store_n(&cpus[index].online,true,__ATOMIC_RELEASE);
    store(&w->state,IDLE);
    for(;;) {
        poll_shootdown();
        if(__atomic_load_n(&users_enabled,__ATOMIC_ACQUIRE))ring3_secondary_loop();
        if(!run_one(w))pause_cpu();
    }
}
void smp_start(void) {
    if(started)return;
    started=true;
    lapic_ready=lapic_prepare();
    if(lapic_ready)lapic_init_cpu(true);
    struct limine_mp_response *mp=limine_mp_response();
    if(!mp || !mp->cpus || !mp->cpu_count || mp->cpu_count>WORKERS)return;
    cpu_apic[0]=mp->bsp_lapic_id;
    uint64_t cr3;
    __asm__ volatile("mov %%cr3,%0":"=r"(cr3));
    /* Validate the complete list before releasing any CPU. */
    for(uint64_t i=0;i<mp->cpu_count;i++) {
        struct limine_mp_info *p=mp->cpus[i];
        if(!p || p->goto_address || p->lapic_id>255)return;
        for(uint64_t j=0;j<i;j++)
            if(mp->cpus[j]->lapic_id==p->lapic_id)return;
    }
    for(uint64_t i=0;i<mp->cpu_count && worker_count<WORKERS;i++) {
        struct limine_mp_info *p=mp->cpus[i];
        if(p->lapic_id==mp->bsp_lapic_id)continue;
        struct worker *w=&workers[worker_count++];
        if(!lapic_ready || !tss_prepare(worker_count)){worker_count--;break;}
        w->apic_id=p->lapic_id;cpu_apic[worker_count]=p->lapic_id;w->kernel_cr3=cr3;
        store(&w->state,STARTING);
        p->extra_argument=(uintptr_t)w;
        /* Limine observes this atomic store and releases the parked CPU. */
        __atomic_store_n(&p->goto_address,ap_entry,__ATOMIC_RELEASE);
    }
    /* A late AP can still come online after the wait. Its mailbox is static. */
    for(unsigned n=0;n<START_SPINS;n++) {
        bool waiting=false;
        for(unsigned i=0;i<worker_count;i++)if(load(&workers[i].state)==STARTING)waiting=true;
        if(!waiting)break;
        pause_cpu();
    }
}
#else
void smp_start(void) {started=true;}
bool smp_test_add_worker(void) {
    if(worker_count==WORKERS)return false;
    store(&workers[worker_count++].state,IDLE);return true;
}
bool smp_test_step(unsigned slot) {return slot<worker_count && run_one(&workers[slot]);}
void smp_test_reset(void) {
    for(unsigned i=0;i<worker_count;i++)store(&workers[i].state,OFFLINE);
    worker_count=0;started=false;__atomic_store_n(&completed_jobs,0,__ATOMIC_RELAXED);
}
#endif
unsigned smp_online_cpus(void) {
    unsigned count=1;
    for(unsigned i=0;i<worker_count;i++)if((load(&workers[i].state)&STATE_MASK)>=IDLE)count++;
    return count;
}
uint64_t smp_worker_jobs(void) {
    return __atomic_load_n(&completed_jobs,__ATOMIC_RELAXED);
}
int smp_work_submit(smp_work_fn fn,void *argument) {
    if(!fn || __atomic_load_n(&users_enabled,__ATOMIC_ACQUIRE))return -1;
    for(unsigned i=0;i<worker_count;i++) {
        struct worker *w=&workers[i];
        uint64_t expected=load(&w->state);
        if((expected&STATE_MASK)!=IDLE)continue;
        uint64_t generation=expected>>3;
        /* Retire a slot rather than allow an old ticket to alias a new job. */
        if(generation>=MAX_GENERATION)continue;
        generation++;
        uint64_t control=generation<<3;
        if(!change_state(w,&expected,control|RESERVED))continue;
        w->fn=fn;w->argument=argument;store(&w->state,control|QUEUED);
        return (int)((generation<<SLOT_BITS)|(i+1));
    }
    return -1;
}
bool smp_work_finished(int ticket) {
    if(ticket<=0)return false;
    unsigned slot=(unsigned)ticket&SLOT_MASK;
    uint64_t generation=(unsigned)ticket>>SLOT_BITS;
    if(!slot || slot>worker_count || !generation)return false;
    struct worker *w=&workers[slot-1];
    uint64_t expected=(generation<<3)|DONE;
    return change_state(w,&expected,(generation<<3)|IDLE);
}

struct parallel_work {
    unsigned next,total,grain;
    smp_range_fn fn;
    void *context;
};
static void parallel_worker(void *arg) {
    struct parallel_work *w=arg;
    unsigned first=__atomic_load_n(&w->next,__ATOMIC_RELAXED);
    while(first<w->total) {
        unsigned n=w->total-first;
        if(n>w->grain)n=w->grain;
        unsigned end=first+n;
        if(__atomic_compare_exchange_n(&w->next,&first,end,false,
                                       __ATOMIC_RELAXED,__ATOMIC_RELAXED)) {
            w->fn(w->context,first,n);
            first=__atomic_load_n(&w->next,__ATOMIC_RELAXED);
        }
    }
}
void smp_parallel_for(unsigned count,unsigned grain,smp_range_fn fn,void *context) {
    if(!count || !grain || !fn)return;
    struct parallel_work work={0,count,grain,fn,context};
    if(__atomic_load_n(&users_enabled,__ATOMIC_ACQUIRE)){parallel_worker(&work);return;}
    int tickets[16];unsigned submitted=0;
    unsigned cpus=smp_online_cpus();
    unsigned workers=cpus>1?cpus-1:0;
    if(workers>16)workers=16;
    if(workers>(count-1)/grain)workers=(count-1)/grain;
    for(unsigned i=0;i<workers;i++) {
        int ticket=smp_work_submit(parallel_worker,&work);
        if(ticket<0)break;
        tickets[submitted++]=ticket;
    }
    parallel_worker(&work);
    /* A worker may still be running after the last range was claimed. */
    for(unsigned i=0;i<submitted;i++)
        while(!smp_work_finished(tickets[i]))__asm__ volatile("pause" ::: "memory");
}
static void selftest_signal(void *arg) {
    __atomic_store_n((unsigned *)arg,1,__ATOMIC_RELEASE);
}
static void selftest_ranges(void *arg,unsigned first,unsigned count) {
    unsigned *values=arg;
    for(unsigned i=first;i<first+count;i++)
        __atomic_add_fetch(&values[i],1,__ATOMIC_RELAXED);
}
bool smp_worker_selftest(void) {
    unsigned values[64]={0},signal=0;
    if(smp_online_cpus()>1) {
        int ticket=smp_work_submit(selftest_signal,&signal);
        if(ticket<0)return false;
        while(!smp_work_finished(ticket))__asm__ volatile("pause" ::: "memory");
        if(!__atomic_load_n(&signal,__ATOMIC_ACQUIRE))return false;
    }
    smp_parallel_for(64,2,selftest_ranges,values);
    for(unsigned i=0;i<64;i++)if(values[i]!=1)return false;
    return true;
}
