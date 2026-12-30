#ifndef KILONS_MATH_ATOMIC_H
#define KILONS_MATH_ATOMIC_H
static inline int a_clz_64(unsigned long long x) {return __builtin_clzll(x);}
#endif
