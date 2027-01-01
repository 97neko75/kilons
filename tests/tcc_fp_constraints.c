/* Compiled by the bundled TinyCC and called from an independently built test. */
double fp_sqrt(double x) { double y; __asm__("sqrtsd %1,%0":"=x"(y):"x"(x)); return y; }
float fp_sqrtf(float x) { float y; __asm__("sqrtss %1,%0":"=x"(y):"x"(x)); return y; }
long fp_round(double x) { long y; __asm__("cvtsd2si %1,%0":"=r"(y):"x"(x)); return y; }
long double fp_sqrtl(long double x) { __asm__("fsqrt":"+t"(x)); return x; }
long double fp_rem(long double x,long double y) {
    unsigned short sw;
    do __asm__("fprem1; fnstsw %%ax":"+t"(x),"=a"(sw):"u"(y));
    while(sw&0x400);
    return x;
}
long fp_roundl(long double x) {
    long y;
    __asm__("fistpll %0":"=m"(y):"t"(x):"st");
    return y;
}
double fp_abs(double x) {
    double t;
    __asm__("pcmpeqd %0,%0":"=x"(t));
    __asm__("psrlq $1,%0":"+x"(t));
    __asm__("andps %1,%0":"+x"(x):"x"(t));
    return x;
}
