#ifndef KILONS_SMP_H
#define KILONS_SMP_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
/* Local state is addressed through GS on AMD64. User TLS uses FS. */
unsigned smp_cpu_index(void);
void smp_local_init_bsp(void);
void smp_start(void);
unsigned smp_online_cpus(void);
uint64_t smp_worker_jobs(void);
bool smp_worker_selftest(void);
typedef void (*smp_work_fn)(void *);
int smp_work_submit(smp_work_fn,void *);
bool smp_work_finished(int);
typedef void (*smp_range_fn)(void *,unsigned,unsigned);
void smp_parallel_for(unsigned,unsigned,smp_range_fn,void *);
/* The dispatcher holds this lock on kernel entry, and releases it before
 * returning to user mode. The lock is nonrecursive and masks interrupts. */
void smp_kernel_lock(void);
void smp_kernel_unlock(void);
void smp_enable_users(void);
void smp_set_active_cr3(uint64_t);
void smp_tlb_broadcast(uint64_t cr3,uint64_t address);
/* Service a pending shootdown while waiting for an IRQ-masked lock. */
void smp_poll_tlb(void);
void smp_tlb_interrupt(void);
void smp_timer_interrupt(void);
bool smp_is_secondary(void);
bool smp_timer_slice(void);
#ifdef KILONS_SMP_TEST
bool smp_test_add_worker(void);
bool smp_test_step(unsigned);
void smp_test_reset(void);
#endif
#endif
