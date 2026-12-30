#include <assert.h>
#include <errno.h>
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
_Thread_local int errno;
int main(void)
{
    assert(FLT_RADIX==2 && DBL_MANT_DIG==53 && LDBL_MANT_DIG==64);
    assert(sqrt(4)==2 && sqrtf(9)==3 && sqrtl(16)==4);
    assert(signbit(fabsl(-0.0L))==0 && signbit(copysign(0.0,-1.0)));
    assert(ceil(-1.5)==-1 && floor(-1.5)==-2 && trunc(-1.5)==-1);
    assert(round(-2.5)==-3 && round(2.5)==3);
    assert(!fesetround(FE_DOWNWARD) && rint(1.75)==1 && FLT_ROUNDS==3);
    assert(!fesetround(FE_UPWARD) && nearbyint(1.25)==2);
    assert(!fesetround(FE_TONEAREST));
    assert(fmod(7,2)==1 && remainder(7,2)==-1 && fmodl(-7,2)==-1);
    assert(fmodl(0x1p100L,3)==1 && remainderl(0x1p100L,3)==1);
    int e;assert(frexp(12,&e)==0.75 && e==4);
    assert(scalbn(0.75,4)==12 && ldexpl(0.5L,3)==4);
    double whole;assert(modf(-3.25,&whole)==-0.25 && whole==-3);
    assert(nextafter(1,2)==1+DBL_EPSILON && nextafterl(1,2)==1+LDBL_EPSILON);
    assert(nextafterf(1,2)==1+FLT_EPSILON);
    puts("AMD64 scalar math and rounding PASS");
    return 0;
}
