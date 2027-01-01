#ifndef KILONS_RWLOCK_H
#define KILONS_RWLOCK_H
#include <kilons/spinlock.h>

/* FIFO reader/writer lock. A reader holds the ticket gate only while
 * registering. A writer retains it until all earlier readers have left.
 * IRQ state must be restored on the acquiring CPU. No sleeping, upgrades,
 * recursive acquisition or nested acquisition of the same lock. */
typedef struct {
    kilons_spinlock_t gate;
    uint32_t readers;
} kilons_rwlock_t;
#define KILONS_RWLOCK_INIT { KILONS_SPINLOCK_INIT, 0 }

static inline uint64_t kilons_read_lock_irqsave(kilons_rwlock_t *lock) {
    uint64_t flags=kilons_spin_lock_irqsave(&lock->gate);
    __atomic_fetch_add(&lock->readers,1,__ATOMIC_ACQUIRE);
    kilons_spin_unlock_irqrestore(&lock->gate,0);
    return flags;
}
static inline void kilons_read_unlock_irqrestore(kilons_rwlock_t *lock,uint64_t flags) {
    __atomic_fetch_sub(&lock->readers,1,__ATOMIC_RELEASE);
    kilons_irq_restore(flags);
}
static inline uint64_t kilons_write_lock_irqsave(kilons_rwlock_t *lock) {
    uint64_t flags=kilons_spin_lock_irqsave(&lock->gate);
    while(__atomic_load_n(&lock->readers,__ATOMIC_ACQUIRE)) {
#ifndef KILONS_HOST_TEST
        if(smp_poll_tlb)smp_poll_tlb();
#else
        const struct timespec delay={0,50000};
        (void)thrd_sleep(&delay,NULL);
#endif
        kilons_cpu_relax();
    }
    return flags;
}
static inline void kilons_write_unlock_irqrestore(kilons_rwlock_t *lock,uint64_t flags) {
    kilons_spin_unlock_irqrestore(&lock->gate,flags);
}
#endif
