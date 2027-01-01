#ifndef KILONS_SPINLOCK_H
#define KILONS_SPINLOCK_H
#include <stdint.h>
#include <stdbool.h>
#include <kilons/irq_guard.h>
#include <kilons/smp.h>
#ifndef KILONS_HOST_TEST
/* Some hosted tests link only a subsystem. The kernel provides this hook. */
#pragma weak smp_poll_tlb
#endif
#ifdef KILONS_HOST_TEST
#include <threads.h>
#include <time.h>
#endif

/* FIFO ticket lock. Interrupt state belongs to the caller and must be
 * restored on the same CPU. Do not sleep or recursively acquire while held. */
struct kilons_spinlock { uint32_t next, serving; };
typedef struct kilons_spinlock kilons_spinlock_t;
#define KILONS_SPINLOCK_INIT {0}
static inline void kilons_cpu_relax(void) {
    __asm__ volatile("pause" ::: "memory");
}
static inline uint64_t kilons_spin_lock_irqsave(struct kilons_spinlock *lock) {
    uint64_t flags=kilons_irq_save();
    uint32_t ticket=__atomic_fetch_add(&lock->next,1,__ATOMIC_RELAXED);
#ifdef KILONS_HOST_TEST
    /* Host workers can be preempted while holding the lock or owning the
     * next ticket. Back off under contention so oversubscribed test runners
     * can schedule that worker. The kernel keeps interrupts disabled. */
    unsigned spins=0;
    while(__atomic_load_n(&lock->serving,__ATOMIC_ACQUIRE)!=ticket) {
        kilons_cpu_relax();
        if(++spins==64) {
            const struct timespec delay={0,50000};
            (void)thrd_sleep(&delay,NULL);
            spins=0;
        }
    }
#else
    while(__atomic_load_n(&lock->serving,__ATOMIC_ACQUIRE)!=ticket) {
        if(smp_poll_tlb)smp_poll_tlb();
        kilons_cpu_relax();
    }
#endif
    return flags;
}
static inline bool kilons_spin_trylock_irqsave(struct kilons_spinlock *lock,uint64_t *flags) {
    uint64_t saved=kilons_irq_save();
    uint32_t serving=__atomic_load_n(&lock->serving,__ATOMIC_ACQUIRE);
    uint32_t expected=serving;
    if(!__atomic_compare_exchange_n(&lock->next,&expected,serving+1,false,
                                     __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
        kilons_irq_restore(saved);return false;
    }
    *flags=saved;return true;
}
static inline void kilons_spin_unlock_irqrestore(struct kilons_spinlock *lock,uint64_t flags) {
    __atomic_fetch_add(&lock->serving,1,__ATOMIC_RELEASE);
    kilons_irq_restore(flags);
}
#endif
