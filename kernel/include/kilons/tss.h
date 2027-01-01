#ifndef KILONS_TSS_H
#define KILONS_TSS_H
#include <stdint.h>
#include <stdbool.h>
void tss_init(void);
bool tss_prepare(unsigned cpu);
void tss_init_cpu(unsigned cpu);
void tss_set_rsp0(uint64_t top);
#endif
