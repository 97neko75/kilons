#ifndef KILONS_SMP_H
#define KILONS_SMP_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Start Limine-parked APs as interrupt-disabled kernel workers. No user tasks,
 * blocking calls, allocation, or non-reentrant kernel services on workers.
 * Worker arguments must remain valid until smp_work_finished succeeds.
 * The BSP owns submission and completion; each ticket is consumed once. */
typedef void (*smp_work_fn)(void *);
void smp_start(void);
unsigned smp_online_cpus(void);
int smp_work_submit(smp_work_fn fn,void *argument);
bool smp_work_finished(int ticket);
#ifdef KILONS_SMP_TEST
bool smp_test_add_worker(void);
bool smp_test_step(unsigned slot);
void smp_test_reset(void);
#endif
#endif
