#ifndef KILONS_PTHREAD_MUTEX_ABI_H
#define KILONS_PTHREAD_MUTEX_ABI_H
#include <stdint.h>
/* Shared by the libc mutex implementation and kernel owner-death cleanup. */
struct kilons_mutex_layout {
    uint32_t state,owner,depth;
    int32_t type,robust,recovery;
    uint64_t reserved;
    int32_t shared;
};
#endif
