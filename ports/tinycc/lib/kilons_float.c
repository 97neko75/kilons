/* Compiler support for AMD64 unsigned integer to x87 extended precision.
 * Splitting into signed halves avoids recursively calling __floatundixf.
 * x87 extended precision represents every 64-bit integer exactly. */
long double __floatundixf(unsigned long long value) {
    long double high=(long long)(value>>32);
    long double low=(long long)(value&0xffffffffULL);
    return high*4294967296.0L+low;
}
