#ifndef KILONS_FP_ROUND_H
#define KILONS_FP_ROUND_H
#include <fenv.h>
/* Return whether to increase a positive magnitude after truncation.
 * cmp compares the discarded portion with half an ulp. */
static inline int fp_round_up(unsigned sign,int cmp,int odd,int inexact)
{
    unsigned short cw;
    __asm__ volatile("fnstcw %0":"=m"(cw));
    switch(cw&0xc00) {
    case FE_DOWNWARD:return !!sign && inexact;
    case FE_UPWARD:return !sign && inexact;
    case FE_TOWARDZERO:return 0;
    default:return cmp>0 || (cmp==0 && odd);
    }
}
static inline int fp_overflow_inf(unsigned sign)
{
    unsigned short cw;
    __asm__ volatile("fnstcw %0":"=m"(cw));
    return (cw&0xc00)==FE_TONEAREST ||
           ((cw&0xc00)==FE_DOWNWARD && sign) ||
           ((cw&0xc00)==FE_UPWARD && !sign);
}
static inline int fp_underflow_min(unsigned sign)
{
    return fp_round_up(sign,-1,0,1);
}
#endif
