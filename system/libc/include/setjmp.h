#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SETJMP_H
#define KILONS_SETJMP_H
#include <stdint.h>
#include <signal.h>
/* AMD64 register save area. Only the functions below interpret its fields. */
typedef struct {
    uint64_t registers[8];
    unsigned short control,padding;
    unsigned mxcsr,mask_saved,padding2;
    sigset_t mask;
} jmp_buf[1];
typedef jmp_buf sigjmp_buf;
int setjmp(jmp_buf) __attribute__((returns_twice));
int _setjmp(jmp_buf) __attribute__((returns_twice));
int sigsetjmp(sigjmp_buf,int) __attribute__((returns_twice));
__attribute__((noreturn)) void longjmp(jmp_buf,int);
__attribute__((noreturn)) void _longjmp(jmp_buf,int);
__attribute__((noreturn)) void siglongjmp(sigjmp_buf,int);
#endif

#ifdef __cplusplus
}
#endif
