#include <assert.h>
#include <errno.h>
#include <fenv.h>
#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
_Thread_local int errno;
int main(void)
{
    char *end;
    assert(strtod("  -0x1.8p+2tail",&end)==-6.0 && !strcmp(end,"tail"));
    assert(strtod("1.25e2!",&end)==125.0 && *end=='!');
    assert(strtod("1e+",&end)==1.0 && *end=='e');
    assert(strtod("nan(payload)",&end)!=strtod("nan",NULL) && !*end);
    assert(strtof("0.125",NULL)==0.125f);
    long double ld=strtold("0x1.0000000000000002p+0!",&end);
    assert(ld==1.0L+0x1p-63L && *end=='!');
    assert(snprintf(NULL,0,"%.21Lg",ld)>0);
    char extended[100];
    assert(snprintf(extended,sizeof extended,"%.21Lg",ld)>0);
    assert(strtold(extended,NULL)==ld);
    long double scanned=0;
    assert(sscanf(extended,"%Lf",&scanned)==1 && scanned==ld);
    assert(strtold("1e4933",NULL)>1e4000L);

    errno=0;assert(strtod("1e9999",NULL)>1e300 && errno==ERANGE);
    char out[128];
    assert(snprintf(out,sizeof out,"%+.2f %#.0e %.4g %a",1.25,2.0,0.0000125,1.5)>0);
    assert(!strcmp(out,"+1.25 2.e+00 1.25e-05 0x1.8p+0"));
    double d=0;float f=0;int n=0;
    assert(sscanf("-1.25e2 0x1.8p+1!", "%lf %f%n",&d,&f,&n)==2);
    assert(d==-125.0 && f==3.0f && n==16);
    assert(!fesetround(FE_DOWNWARD) && fegetround()==FE_DOWNWARD);
    assert(strtod("1.0000000000000001",NULL)==1.0);
    assert(strtod("-1.0000000000000001",NULL)==-0x1.0000000000001p0);
    assert(snprintf(out,sizeof out,"%.1f %.1Lf",1.25,-1.25L)>0);
    assert(!strcmp(out,"1.2 -1.3"));
    assert(!fesetround(FE_UPWARD));
    assert(strtod("1.0000000000000001",NULL)==0x1.0000000000001p0);
    assert(strtod("-1.0000000000000001",NULL)==-1.0);
    assert(snprintf(out,sizeof out,"%.1f %.1Lf",1.25,-1.25L)>0);
    assert(!strcmp(out,"1.3 -1.2"));
    assert(!fesetround(FE_TOWARDZERO));
    assert(strtod("1e9999",NULL)==DBL_MAX);
    assert(!fesetround(FE_UPWARD));
    assert(strtod("1e-9999",NULL)==DBL_TRUE_MIN);
    assert(!fesetround(FE_TONEAREST));
    assert(!feclearexcept(FE_ALL_EXCEPT) && !fetestexcept(FE_ALL_EXCEPT));
    volatile double one=1.0,zero=0.0,result=one/zero;
    (void)result;
    assert(fetestexcept(FE_DIVBYZERO));
    fenv_t env;assert(!feholdexcept(&env));
    assert(!fetestexcept(FE_ALL_EXCEPT));
    assert(!fesetenv(&env) && fetestexcept(FE_DIVBYZERO));
    assert(!fesetenv(FE_DFL_ENV));
    puts("Floating conversion, formatting, scanning and FPU environment PASS");
    return 0;
}
int kilons_unget_bytes(const unsigned char *p,size_t n,FILE *f)
{(void)p;(void)n;(void)f;return -1;}
