#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_MATH_H
#define KILONS_MATH_H
/* C floating-point facilities for the AMD64 ABI. */
#define HUGE_VAL (__builtin_huge_val())
#define M_E 2.7182818284590452354
#define M_LOG2E 1.4426950408889634074
#define M_LOG10E 0.43429448190325182765
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.78539816339744830962
#define M_1_PI 0.31830988618379067154
#define M_2_PI 0.63661977236758134308
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440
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
#define math_errhandling MATH_ERREXCEPT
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
#ifndef KILONS_MATH_EVAL_TYPES
#define KILONS_MATH_EVAL_TYPES
typedef float float_t;
typedef double double_t;
#endif
#define M_E 2.7182818284590452354
#define M_LOG2E 1.4426950408889634074
#define M_LOG10E 0.43429448190325182765
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.78539816339744830962
#define M_1_PI 0.31830988618379067154
#define M_2_PI 0.63661977236758134308
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440
#define HUGE_VALF (__builtin_huge_valf())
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
#define KILONS_MATH_EXTRA_UNARY(name) double name(double); float name##f(float); long double name##l(long double)
KILONS_MATH_EXTRA_UNARY(acos);
KILONS_MATH_EXTRA_UNARY(acosh);
KILONS_MATH_EXTRA_UNARY(asin);
KILONS_MATH_EXTRA_UNARY(asinh);
KILONS_MATH_EXTRA_UNARY(atan);
KILONS_MATH_EXTRA_UNARY(atanh);
KILONS_MATH_EXTRA_UNARY(cbrt);
KILONS_MATH_EXTRA_UNARY(cos);
KILONS_MATH_EXTRA_UNARY(cosh);
KILONS_MATH_EXTRA_UNARY(erf);
KILONS_MATH_EXTRA_UNARY(erfc);
KILONS_MATH_EXTRA_UNARY(exp);
KILONS_MATH_EXTRA_UNARY(exp2);
KILONS_MATH_EXTRA_UNARY(expm1);
KILONS_MATH_EXTRA_UNARY(log);
KILONS_MATH_EXTRA_UNARY(log10);
KILONS_MATH_EXTRA_UNARY(log1p);
KILONS_MATH_EXTRA_UNARY(log2);
KILONS_MATH_EXTRA_UNARY(logb);
KILONS_MATH_EXTRA_UNARY(sin);
KILONS_MATH_EXTRA_UNARY(sinh);
KILONS_MATH_EXTRA_UNARY(tan);
KILONS_MATH_EXTRA_UNARY(tanh);
KILONS_MATH_EXTRA_UNARY(tgamma);
KILONS_MATH_EXTRA_UNARY(lgamma);
#undef KILONS_MATH_EXTRA_UNARY
#define KILONS_MATH_BINARY(name) double name(double,double); float name##f(float,float); long double name##l(long double,long double)
KILONS_MATH_BINARY(copysign);
KILONS_MATH_BINARY(fmod);
KILONS_MATH_BINARY(remainder);
KILONS_MATH_BINARY(nextafter);
KILONS_MATH_BINARY(atan2);
KILONS_MATH_BINARY(pow);
KILONS_MATH_BINARY(hypot);
KILONS_MATH_BINARY(fdim);
KILONS_MATH_BINARY(fmax);
KILONS_MATH_BINARY(fmin);
#undef KILONS_MATH_BINARY
double fma(double,double,double); float fmaf(float,float,float); long double fmal(long double,long double,long double);
int ilogb(double); int ilogbf(float); int ilogbl(long double);
double scalbln(double,long); float scalblnf(float,long); long double scalblnl(long double,long);
double nexttoward(double,long double); float nexttowardf(float,long double); long double nexttowardl(long double,long double);
double nan(const char *); float nanf(const char *); long double nanl(const char *);
double remquo(double,double,int *); float remquof(float,float,int *); long double remquol(long double,long double,int *);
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
