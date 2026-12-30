#include <kilons/smp.h>
#include <kilons/limine.h>
#include <kilons/smp_topology.h>

/* One BSP, one independent mailbox per AP. Jobs execute with interrupts
 * disabled and the kernel CR3. No shared UP-only scheduler state is touched. */
#define WORKERS SMP_MAX_CPUS
#define START_SPINS 50000000U
enum { OFFLINE, STARTING, IDLE, RESERVED, QUEUED, RUNNING, DONE };
struct worker {
    unsigned state;
    uint32_t apic_id;
    uint64_t kernel_cr3;
    smp_work_fn fn;
    void *argument;
};
static struct worker workers[WORKERS];
static unsigned worker_count;
static bool started;
static unsigned load(const unsigned *p){return __atomic_load_n(p,__ATOMIC_ACQUIRE);}
static void store(unsigned *p,unsigned value){__atomic_store_n(p,value,__ATOMIC_RELEASE);}
#ifndef KILONS_SMP_TEST
static void pause_cpu(void) {
    __asm__ volatile("pause" ::: "memory");
}
#endif
static bool run_one(struct worker *w) {
    unsigned expected=QUEUED;
    if(!__atomic_compare_exchange_n(&w->state,&expected,RUNNING,false,
                                    __ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return false;
    w->fn(w->argument);
    store(&w->state,DONE);
    return true;
}
#ifndef KILONS_SMP_TEST
static __attribute__((noreturn)) void ap_entry(struct limine_mp_info *info) {
    __asm__ volatile("cli; cld" ::: "memory");
    struct worker *w=(struct worker *)(uintptr_t)info->extra_argument;
    uint64_t cr3=w->kernel_cr3;
    __asm__ volatile("mov %0,%%cr3" :: "r"(cr3) : "memory");
    store(&w->state,IDLE);
    for(;;) {
        if(!run_one(w))pause_cpu();
    }
}
void smp_start(void) {
    if(started)return;
    started=true;
    struct limine_mp_response *mp=limine_mp_response();
    if(!mp || !mp->cpus || !mp->cpu_count || mp->cpu_count>WORKERS)return;
    uint64_t cr3;
    __asm__ volatile("mov %%cr3,%0":"=r"(cr3));
    /* Validate the complete list before releasing any CPU. */
    for(uint64_t i=0;i<mp->cpu_count;i++) {
        struct limine_mp_info *p=mp->cpus[i];
        if(!p || p->goto_address)return;
        for(uint64_t j=0;j<i;j++)
            if(mp->cpus[j]->lapic_id==p->lapic_id)return;
    }
    for(uint64_t i=0;i<mp->cpu_count && worker_count<WORKERS;i++) {
        struct limine_mp_info *p=mp->cpus[i];
        if(p->lapic_id==mp->bsp_lapic_id)continue;
        struct worker *w=&workers[worker_count++];
        w->apic_id=p->lapic_id;w->kernel_cr3=cr3;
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
    worker_count=0;started=false;
}
#endif
unsigned smp_online_cpus(void) {
    unsigned count=1;
    for(unsigned i=0;i<worker_count;i++)if(load(&workers[i].state)>=IDLE)count++;
    return count;
}
int smp_work_submit(smp_work_fn fn,void *argument) {
    if(!fn)return -1;
    for(unsigned i=0;i<worker_count;i++) {
        struct worker *w=&workers[i];unsigned expected=IDLE;
        if(!__atomic_compare_exchange_n(&w->state,&expected,RESERVED,false,
                                          __ATOMIC_ACQUIRE,__ATOMIC_RELAXED))continue;
        w->fn=fn;w->argument=argument;store(&w->state,QUEUED);
        return (int)i+1;
    }
    return -1;
}
bool smp_work_finished(int ticket) {
    if(ticket<1 || (unsigned)ticket>worker_count)return false;
    struct worker *w=&workers[ticket-1];
    if(load(&w->state)!=DONE)return false;
    store(&w->state,IDLE);return true;
}
