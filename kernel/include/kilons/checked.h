#ifndef KILONS_CHECKED_H
#define KILONS_CHECKED_H
#include <stddef.h>
#include <stdint.h>
static inline int kilons_mul_size(size_t a,size_t b,size_t *out) {
    *out=a*b;
    return b && a>SIZE_MAX/b;
}
static inline int kilons_add_i64(int64_t a,int64_t b,int64_t *out) {
    *out=(int64_t)((uint64_t)a+(uint64_t)b);
    return (b>0 && a>INT64_MAX-b) || (b<0 && a<INT64_MIN-b);
}
#endif
