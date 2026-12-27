/* AMD64 scalar floating-point operations. Rounding control is shared with
 * fenv.c. Use SSE2 for binary32/64 square roots and x87 for extended values. */
#include <math.h>
#include <fenv.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>

double sqrt(double x) {
    if(x<0){errno=EDOM;feraiseexcept(FE_INVALID);return NAN;}
    __asm__ volatile("sqrtsd %0,%0":"+x"(x));return x;
}
float sqrtf(float x) {
    if(x<0){errno=EDOM;feraiseexcept(FE_INVALID);return NAN;}
    __asm__ volatile("sqrtss %0,%0":"+x"(x));return x;
}
long double sqrtl(long double x) {
    if(x<0){errno=EDOM;feraiseexcept(FE_INVALID);return NAN;}
    __asm__ volatile("fsqrt":"+t"(x));return x;
}
double fabs(double x) {union {double f;uint64_t u;} v={.f=x};v.u&=0x7fffffffffffffffULL;return v.f;}
float fabsf(float x) {union {float f;uint32_t u;} v={.f=x};v.u&=0x7fffffffU;return v.f;}
long double fabsl(long double x) {__asm__ volatile("fabs":"+t"(x));return x;}
double copysign(double x,double y) {
    union {double f;uint64_t u;} a={.f=x},b={.f=y};
    a.u=(a.u&0x7fffffffffffffffULL)|(b.u&0x8000000000000000ULL);return a.f;
}
float copysignf(float x,float y) {
    union {float f;uint32_t u;} a={.f=x},b={.f=y};
    a.u=(a.u&0x7fffffffU)|(b.u&0x80000000U);return a.f;
}
long double copysignl(long double x,long double y) {
    union {long double f;unsigned char b[16];} a={.f=x},b={.f=y};
    a.b[9]=(unsigned char)((a.b[9]&127)|(b.b[9]&128));return a.f;
}
static long double round_mode(long double x,unsigned short mode,int quiet)
{
    unsigned short old,cw;
    __asm__ volatile("fnstcw %0":"=m"(old));
    cw=(unsigned short)((old&~0xc00U)|mode);
    fexcept_t flags=0;
    if(quiet)fegetexceptflag(&flags,FE_INEXACT);
    __asm__ volatile("fldcw %1; frndint; fldcw %2":"+t"(x):"m"(cw),"m"(old):"memory");
    if(quiet)fesetexceptflag(&flags,FE_INEXACT);
    return x;
}
#define ROUNDING(name,mode,quiet) \
long double name##l(long double x){return round_mode(x,mode,quiet);} \
double name(double x){return (double)round_mode(x,mode,quiet);} \
float name##f(float x){return (float)round_mode(x,mode,quiet);}
ROUNDING(ceil,0x800,0)
ROUNDING(floor,0x400,0)
ROUNDING(trunc,0xc00,0)
#undef ROUNDING
long double rintl(long double x){return round_mode(x,(unsigned short)fegetround(),0);}
double rint(double x){return (double)rintl(x);}
float rintf(float x){return (float)rintl(x);}
long double nearbyintl(long double x){return round_mode(x,(unsigned short)fegetround(),1);}
double nearbyint(double x){return (double)nearbyintl(x);}
float nearbyintf(float x){return (float)nearbyintl(x);}
long double roundl(long double x)
{
    if(!isfinite(x))return x;
    long double whole=round_mode(x,0xc00,0),part=x-whole;
    if(part>=0.5L)whole+=1;
    else if(part<=-0.5L)whole-=1;
    return whole;
}
double round(double x){return (double)roundl(x);}
float roundf(float x){return (float)roundl(x);}
static long double remop(long double x,long double y,int nearest)
{
    if(isnan(x)||isnan(y))return x+y;
    if(isinf(x) || y==0){errno=EDOM;feraiseexcept(FE_INVALID);return NAN;}
    if(isinf(y) || x==0)return x;
    long double result;
    if(nearest) {
        __asm__ volatile("fldt %2; fldt %1; 1: fprem1; fnstsw %%ax; testw $0x400,%%ax; jnz 1b; fstpt %0; fstp %%st(0)"
            :"=m"(result):"m"(x),"m"(y):"ax","cc","memory");
    } else {
        __asm__ volatile("fldt %2; fldt %1; 1: fprem; fnstsw %%ax; testw $0x400,%%ax; jnz 1b; fstpt %0; fstp %%st(0)"
            :"=m"(result):"m"(x),"m"(y):"ax","cc","memory");
    }
    return result;
}
long double fmodl(long double x,long double y){return remop(x,y,0);}
double fmod(double x,double y){return (double)remop(x,y,0);}
float fmodf(float x,float y){return (float)remop(x,y,0);}
long double remainderl(long double x,long double y){return remop(x,y,1);}
double remainder(double x,double y){return (double)remop(x,y,1);}
float remainderf(float x,float y){return (float)remop(x,y,1);}

typedef union {long double f;unsigned char b[16];} ext;
static uint64_t significand(ext x) {
    uint64_t s=0;for(unsigned i=0;i<8;i++)s|=(uint64_t)x.b[i]<<(8*i);return s;
}
static unsigned exponent_bits(ext x){return (unsigned)(x.b[8]|(x.b[9]<<8))&32767U;}
static long double make_ext(uint64_t sig,unsigned exp,unsigned sign) {
    ext x={0};for(unsigned i=0;i<8;i++)x.b[i]=(unsigned char)(sig>>(8*i));
    x.b[8]=(unsigned char)exp;x.b[9]=(unsigned char)((exp>>8)|(sign<<7));return x.f;
}
long double frexpl(long double x,int *exponent) {
    ext v={.f=x};unsigned e=exponent_bits(v),sign=v.b[9]>>7;uint64_t sig=significand(v);
    *exponent=0;
    if(e==32767 || !sig)return x;
    if(!e) {
        unsigned shift=(unsigned)__builtin_clzll(sig);
        sig<<=shift;*exponent=1-16383+1-(int)shift;
    } else *exponent=(int)e-16383+1;
    return make_ext(sig,16382,sign);
}
double frexp(double x,int *e){return (double)frexpl((long double)x,e);}
float frexpf(float x,int *e){return (float)frexpl((long double)x,e);}
long double scalbnl(long double x,int n) {
    if(!isfinite(x) || x==0)return x;
    long double result;
    __asm__ volatile("fildl %2; fldt %1; fscale; fstpt %0; fstp %%st(0)"
        :"=m"(result):"m"(x),"m"(n):"memory");
    if(isinf(result) || result==0)errno=ERANGE;
    return result;
}
long double ldexpl(long double x,int n){return scalbnl(x,n);}
double scalbn(double x,int n) {
    long double r=scalbnl((long double)x,n);double v=(double)r;
    if(isfinite(x) && x!=0 && (isinf(v) || v==0))errno=ERANGE;
    return v;
}
float scalbnf(float x,int n) {
    long double r=scalbnl((long double)x,n);float v=(float)r;
    if(isfinite(x) && x!=0 && (isinf(v) || v==0))errno=ERANGE;
    return v;
}
double ldexp(double x,int n){return scalbn(x,n);}
float ldexpf(float x,int n){return scalbnf(x,n);}
long double modfl(long double x,long double *whole) {
    *whole=round_mode(x,0xc00,0);
    if(isinf(x))return copysignl(0.0L,x);
    long double part=x-*whole;
    return part==0?copysignl(0.0L,x):part;
}
double modf(double x,double *whole) {
    long double w,r=modfl((long double)x,&w);*whole=(double)w;return (double)r;
}
float modff(float x,float *whole) {
    long double w,r=modfl((long double)x,&w);*whole=(float)w;return (float)r;
}
/* Step the explicit x87 significand, including transitions between the
 * subnormal and normal ranges. */
long double nextafterl(long double x,long double y) {
    if(isnan(x)||isnan(y))return x+y;
    if(x==y)return y;
    ext v={.f=x};unsigned e=exponent_bits(v),sign=v.b[9]>>7;
    uint64_t sig=significand(v);
    if(!sig && !e)return make_ext(1,0,signbit(y)?1U:0U);
    int increase=(x<y) != !!sign;
    if(increase) {
        if(sig==UINT64_MAX){sig=1ULL<<63;e++;}
        else {sig++;if(!e && sig==(1ULL<<63))e=1;}
    } else {
        if(e && sig==(1ULL<<63)){e--;sig=e?UINT64_MAX:(1ULL<<63)-1;}
        else sig--;
    }
    if(e==32767 && isinf(make_ext(sig,e,sign))) {
        errno=ERANGE;feraiseexcept(FE_OVERFLOW|FE_INEXACT);
    } else if(!e){errno=ERANGE;feraiseexcept(FE_UNDERFLOW|FE_INEXACT);}
    return make_ext(sig,e,sign);
}
double nextafter(double x,double y) {
    if(isnan(x)||isnan(y))return x+y;
    if(x==y)return y;
    union {double f;uint64_t u;} v={.f=x};
    if(x==0){v.u=1ULL|((uint64_t)!!signbit(y)<<63);}
    else if((x<y) != !!signbit(x))v.u++;else v.u--;
    if(isinf(v.f) && !isinf(x)){errno=ERANGE;feraiseexcept(FE_OVERFLOW|FE_INEXACT);}
    else if(!isnormal(v.f) && !isinf(v.f)){errno=ERANGE;feraiseexcept(FE_UNDERFLOW|FE_INEXACT);}
    return v.f;
}
float nextafterf(float x,float y) {
    if(isnan(x)||isnan(y))return x+y;
    if(x==y)return y;
    union {float f;uint32_t u;} v={.f=x};
    if(x==0)v.u=1U|((uint32_t)!!signbit(y)<<31);
    else if((x<y) != !!signbit(x))v.u++;else v.u--;
    if(isinf(v.f) && !isinf(x)){errno=ERANGE;feraiseexcept(FE_OVERFLOW|FE_INEXACT);}
    else if(!isnormal(v.f) && !isinf(v.f)){errno=ERANGE;feraiseexcept(FE_UNDERFLOW|FE_INEXACT);}
    return v.f;
}
static long long integer_round(long double x,int nearest_away) {
    if(nearest_away)x=roundl(x);
    long long result;
    __asm__ volatile("fldt %1; fistpq %0":"=m"(result):"m"(x):"memory");
    return result;
}
long long llrintl(long double x){return integer_round(x,0);}
long long llrint(double x){return integer_round(x,0);}
long long llrintf(float x){return integer_round(x,0);}
long lrintl(long double x){return (long)integer_round(x,0);}
long lrint(double x){return (long)integer_round(x,0);}
long lrintf(float x){return (long)integer_round(x,0);}
long long llroundl(long double x){return integer_round(x,1);}
long long llround(double x){return integer_round(x,1);}
long long llroundf(float x){return integer_round(x,1);}
long lroundl(long double x){return (long)integer_round(x,1);}
long lround(double x){return (long)integer_round(x,1);}
long lroundf(float x){return (long)integer_round(x,1);}
