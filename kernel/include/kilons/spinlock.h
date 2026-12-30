#ifndef KILONS_SPINLOCK_H
#define KILONS_SPINLOCK_H
#include <stdint.h>
#include <kilons/irq_guard.h>
/* Locks may be used from interrupt context. Restore the original IF on exit.
 * Locks are nonrecursive and must never be held across a blocking operation. */
typedef struct { unsigned value; } kilons_spinlock_t;
#define KILONS_SPINLOCK_INIT {0}
static inline uint64_t kilons_spin_lock_irqsave(kilons_spinlock_t *lock) {
    uint64_t flags=kilons_irq_save();
    while(__atomic_exchange_n(&lock->value,1,__ATOMIC_ACQUIRE))
        while(__atomic_load_n(&lock->value,__ATOMIC_RELAXED)) {
#ifndef KILONS_HOST_TEST
            __asm__ volatile("pause");
#endif
        }
    return flags;
}
static inline void kilons_spin_unlock_irqrestore(kilons_spinlock_t *lock,uint64_t flags) {
    __atomic_store_n(&lock->value,0,__ATOMIC_RELEASE);
    kilons_irq_restore(flags);
}
#endif
