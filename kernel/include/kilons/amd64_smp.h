#ifndef KILONS_AMD64_SMP_H
#define KILONS_AMD64_SMP_H
#include <stdbool.h>
#include <stdint.h>
/* Called after the shared IDT and supervisor page tables are initialized. */
bool lapic_prepare(void);
void lapic_init_cpu(bool bootstrap);
bool lapic_send(uint32_t id,unsigned vector);
void lapic_eoi(void);
void interrupt_load_cpu(void);
void ring3_secondary_loop(void) __attribute__((noreturn));
void ring3_enter_kernel(void);
#endif
