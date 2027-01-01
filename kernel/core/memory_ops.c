/* Freestanding amd64 support for compiler-generated memory operations.
 * REP string instructions avoid SIMD state in the kernel. The ABI requires
 * the direction flag to be clear on entry and return. */
#include <stddef.h>
#include <stdint.h>

void *memset(void *dst,int value,size_t n) {
    void *result=dst;
    uint8_t byte=(uint8_t)value;
    uint64_t pattern=UINT64_C(0x0101010101010101)*byte;
    size_t words=n/8;
    __asm__ volatile("rep stosq" : "+D"(dst), "+c"(words) : "a"(pattern) : "memory");
    n%=8;
    __asm__ volatile("rep stosb" : "+D"(dst), "+c"(n) : "a"(byte) : "memory");
    return result;
}
void *memcpy(void *dst,const void *src,size_t n) {
    void *result=dst;
    size_t words=n/8;
    __asm__ volatile("rep movsq" : "+D"(dst), "+S"(src), "+c"(words) :: "memory");
    n%=8;
    __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(n) :: "memory");
    return result;
}
void *memmove(void *dst,const void *src,size_t n) {
    if((uintptr_t)dst<=(uintptr_t)src ||
       (uintptr_t)dst-(uintptr_t)src>=n)return memcpy(dst,src,n);
    /* Copy backwards without changing DF across an interrupt boundary. */
    unsigned char *d=dst;const unsigned char *s=src;
    while(n){n--;d[n]=s[n];}
    return dst;
}
