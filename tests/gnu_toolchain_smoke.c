#include <stdio.h>

/* The division forces GCC to link its 128-bit arithmetic support. */
static volatile unsigned __int128 numerator = (unsigned __int128)1 << 100;
static volatile unsigned __int128 denominator = (unsigned __int128)1 << 70;

int main(void)
{
    if (numerator / denominator != ((unsigned __int128)1 << 30))
        return 1;
    puts("GNU cross C arithmetic and libc PASS");
    return 0;
}
