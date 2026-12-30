/* AMD64 GCC complex arithmetic runtime, using scalar operations only. */
#include <complex.h>
#include <math.h>
#define COMPLEX_MUL(NAME,T,CT,MAKE,ABS,COPY,INF) \
CT NAME(T a,T b,T c,T d) { \
    T ac=a*c,bd=b*d,ad=a*d,bc=b*c,x=ac-bd,y=ad+bc; \
    if(isnan(x) && isnan(y)) { \
        int fix=0; \
        if(isinf(a)||isinf(b)) { \
            a=COPY(isinf(a)?(T)1:(T)0,a); b=COPY(isinf(b)?(T)1:(T)0,b); \
            if(isnan(c)){c=COPY((T)0,c);} if(isnan(d)){d=COPY((T)0,d);} fix=1; \
        } \
        if(isinf(c)||isinf(d)) { \
            c=COPY(isinf(c)?(T)1:(T)0,c); d=COPY(isinf(d)?(T)1:(T)0,d); \
            if(isnan(a)){a=COPY((T)0,a);} if(isnan(b)){b=COPY((T)0,b);} fix=1; \
        } \
        if(!fix && (isinf(ac)||isinf(bd)||isinf(ad)||isinf(bc))) { \
            if(isnan(a)){a=COPY((T)0,a);} if(isnan(b)){b=COPY((T)0,b);} \
            if(isnan(c)){c=COPY((T)0,c);} if(isnan(d)){d=COPY((T)0,d);} fix=1; \
        } \
        if(fix){x=(T)(INF)*(a*c-b*d);y=(T)(INF)*(a*d+b*c);} \
    } \
    return MAKE(x,y); \
}
COMPLEX_MUL(__mulsc3,float,float complex,CMPLXF,fabsf,copysignf,INFINITY)
COMPLEX_MUL(__muldc3,double,double complex,CMPLX,fabs,copysign,INFINITY)
COMPLEX_MUL(__mulxc3,long double,long double complex,CMPLXL,fabsl,copysignl,INFINITY)
