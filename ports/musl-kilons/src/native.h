#ifndef KILONS_MUSL_NATIVE_H
#define KILONS_MUSL_NATIVE_H
#include <stdint.h>
#include <stddef.h>
static inline long kilons_raw(long n,long a,long b,long c,long d,long e,long f)
{
    register long r10 __asm__("r10")=d;
    register long r8 __asm__("r8")=e;
    register long r9 __asm__("r9")=f;
    __asm__ volatile("int $0x80" : "+a"(n) : "D"(a),"S"(b),"d"(c),"r"(r10),"r"(r8),"r"(r9) : "rcx","r11","memory","cc");
    return n;
}
struct kilons_native_stat {
    unsigned long mode;
    long size;
    unsigned long ino;
    unsigned uid,gid;
    unsigned long dev,nlink,rdev;
    long blksize,blocks;
    struct {long sec,nsec;} atim,mtim,ctim;
};
#endif
