#ifndef KILONS_RESOURCE_ABI_H
#define KILONS_RESOURCE_ABI_H
#include <stdint.h>
#define KILONS_SYS_GETRLIMIT 513
#define KILONS_SYS_SETRLIMIT 514
#define KILONS_RLIMIT_NOFILE 0
#define KILONS_RLIMIT_FSIZE 1
struct kilons_rlimit { uint64_t cur,max; };
#endif
