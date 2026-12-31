#ifndef KILONS_USAGE_ABI_H
#define KILONS_USAGE_ABI_H
#include <stdint.h>
/* Internal kernel/libc ABI. Values are in PIT ticks at KILONS_CPU_HZ. */
#define KILONS_SYS_CPU_TIMES 516
#define KILONS_CPU_HZ 100U
struct kilons_cpu_times {
    uint64_t user,system,children_user,children_system;
};
#endif
