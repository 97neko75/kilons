#include <fenv.h>
#include <stdint.h>
#include <string.h>
static unsigned short control(void){unsigned short v;__asm__ volatile("fnstcw %0":"=m"(v));return v;}
static unsigned short status(void){unsigned short v;__asm__ volatile("fnstsw %0":"=am"(v));return v;}
static unsigned mxget(void){unsigned v;__asm__ volatile("stmxcsr %0":"=m"(v));return v;}
static void mxset(unsigned v){__asm__ volatile("ldmxcsr %0"::"m"(v));}
static int mask_ok(int m){return !(m&~FE_ALL_EXCEPT);}
int fegetenv(fenv_t *env){
    __asm__ volatile("fnstenv %0; fldenv %0":"=m"(env->x87)::"memory");
    env->mxcsr=mxget();return 0;
}
int fesetenv(const fenv_t *env){
    if(env==FE_DFL_ENV) {
        unsigned mx=0x1f80;
        __asm__ volatile("fninit":::"memory");mxset(mx);return 0;
    }
    __asm__ volatile("fldenv %0"::"m"(env->x87):"memory");
    mxset(env->mxcsr);return 0;
}
int fetestexcept(int mask){return (status()|mxget())&mask&FE_ALL_EXCEPT;}
int fegetexceptflag(fexcept_t *flag,int mask){if(!mask_ok(mask))return -1;*flag=(fexcept_t)fetestexcept(mask);return 0;}
int fesetexceptflag(const fexcept_t *flag,int mask){
    if(!mask_ok(mask))return -1;
    fenv_t env;fegetenv(&env);
    unsigned short sw;memcpy(&sw,env.x87+4,2);
    sw=(unsigned short)((sw&~mask)|(*flag&mask));
    memcpy(env.x87+4,&sw,2);
    env.mxcsr=(env.mxcsr&~(unsigned)mask)|(*flag&mask);
    return fesetenv(&env);
}
int feclearexcept(int mask){fexcept_t zero=0;return fesetexceptflag(&zero,mask);}
int feraiseexcept(int mask){
    if(!mask_ok(mask))return -1;
    /* Trigger each requested exception through x87 so unmasked traps occur. */
    if(mask&FE_INVALID)__asm__ volatile("fldz; fldz; fdivp; fstp %%st(0); fwait":::"memory");
    if(mask&FE_DIVBYZERO)__asm__ volatile("fld1; fldz; fdivp; fstp %%st(0); fwait":::"memory");
    if(mask&(FE_OVERFLOW|FE_UNDERFLOW|FE_INEXACT)) {
        fexcept_t flags=(fexcept_t)(fetestexcept(FE_ALL_EXCEPT)|mask);
        fesetexceptflag(&flags,mask);
    }
    return 0;
}
int fegetround(void){return control()&0xc00;}
int fesetround(int mode){
    if(mode!=FE_TONEAREST && mode!=FE_DOWNWARD && mode!=FE_UPWARD && mode!=FE_TOWARDZERO)return -1;
    unsigned short cw=(unsigned short)((control()&~0xc00)|mode);
    unsigned mx=(mxget()&~0x6000U)|((unsigned)mode<<3);
    __asm__ volatile("fldcw %0"::"m"(cw):"memory");mxset(mx);return 0;
}
int feholdexcept(fenv_t *env){
    fegetenv(env);
    unsigned short cw=control()|0x3f;unsigned mx=(mxget()|0x1f80U)&~0x3fU;
    __asm__ volatile("fnclex; fldcw %0"::"m"(cw):"memory");mxset(mx);return 0;
}
int feupdateenv(const fenv_t *env){int flags=fetestexcept(FE_ALL_EXCEPT);fesetenv(env);return feraiseexcept(flags);}
