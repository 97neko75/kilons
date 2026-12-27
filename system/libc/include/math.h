#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_MATH_H
#define KILONS_MATH_H
/* C floating-point facilities for the AMD64 ABI. */
#define HUGE_VAL (__builtin_huge_val())
#define HUGE_VALF (__builtin_huge_valf())
#define HUGE_VALL (__builtin_huge_vall())
#define INFINITY (__builtin_inff())
#define NAN (__builtin_nanf(""))
#define FP_NAN 0
#define FP_INFINITE 1
#define FP_ZERO 2
#define FP_SUBNORMAL 3
#define FP_NORMAL 4
#define FP_ILOGB0 (-__INT_MAX__-1)
#define FP_ILOGBNAN __INT_MAX__
#define MATH_ERRNO 1
#define MATH_ERREXCEPT 2
#define math_errhandling (MATH_ERRNO|MATH_ERREXCEPT)
#define fpclassify(x) __builtin_fpclassify(FP_NAN,FP_INFINITE,FP_NORMAL,FP_SUBNORMAL,FP_ZERO,(x))
#define isfinite(x) __builtin_isfinite(x)
#define isinf(x) __builtin_isinf_sign(x)
#define isnan(x) __builtin_isnan(x)
#define isnormal(x) __builtin_isnormal(x)
#define signbit(x) __builtin_signbit(x)
#define isgreater(x,y) __builtin_isgreater((x),(y))
#define isgreaterequal(x,y) __builtin_isgreaterequal((x),(y))
#define isless(x,y) __builtin_isless((x),(y))
#define islessequal(x,y) __builtin_islessequal((x),(y))
#define islessgreater(x,y) __builtin_islessgreater((x),(y))
#define isunordered(x,y) __builtin_isunordered((x),(y))
#define KILONS_MATH_UNARY(name) double name(double); float name##f(float); long double name##l(long double)
KILONS_MATH_UNARY(sqrt);
KILONS_MATH_UNARY(fabs);
KILONS_MATH_UNARY(ceil);
KILONS_MATH_UNARY(floor);
KILONS_MATH_UNARY(trunc);
KILONS_MATH_UNARY(round);
KILONS_MATH_UNARY(rint);
KILONS_MATH_UNARY(nearbyint);
#undef KILONS_MATH_UNARY
#define KILONS_MATH_BINARY(name) double name(double,double); float name##f(float,float); long double name##l(long double,long double)
KILONS_MATH_BINARY(copysign);
KILONS_MATH_BINARY(fmod);
KILONS_MATH_BINARY(remainder);
KILONS_MATH_BINARY(nextafter);
#undef KILONS_MATH_BINARY
double frexp(double,int *); float frexpf(float,int *); long double frexpl(long double,int *);
double modf(double,double *); float modff(float,float *); long double modfl(long double,long double *);
double ldexp(double,int); float ldexpf(float,int); long double ldexpl(long double,int);
double scalbn(double,int); float scalbnf(float,int); long double scalbnl(long double,int);
long lrint(double); long lrintf(float); long lrintl(long double);
long lround(double); long lroundf(float); long lroundl(long double);
long long llrint(double); long long llrintf(float); long long llrintl(long double);
long long llround(double); long long llroundf(float); long long llroundl(long double);
#endif

#ifdef __cplusplus
}
#endif
