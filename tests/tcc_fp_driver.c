#include <stdio.h>
extern double fp_sqrt(double), fp_abs(double);
extern float fp_sqrtf(float);
extern long fp_round(double), fp_roundl(long double);
extern long double fp_sqrtl(long double),fp_rem(long double,long double);
int main(void) {
    if(fp_sqrt(81)!=9 || fp_sqrtf(49)!=7 || fp_round(3.7)!=4 ||
       fp_sqrtl(25)!=5 || fp_rem(7,3)!=1 || fp_roundl(3.7L)!=4 ||
       fp_abs(-3.5)!=3.5 || fp_rem(11,4)!=-1) {
        puts("TCC floating assembly: FAIL");return 1;
    }
    puts("TCC floating assembly: PASS");return 0;
}
