#ifndef KILONS_UNWIND_INTERNAL_H
#define KILONS_UNWIND_INTERNAL_H
#include <link.h>
struct kilons_find_object {
    unsigned long long flags;
    void *start,*end;
    struct link_map *map;
    void *eh_frame;
    unsigned long long reserved[7];
};
#endif
