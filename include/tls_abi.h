#ifndef KILONS_TLS_ABI_H
#define KILONS_TLS_ABI_H
#include <stdint.h>
#define KILONS_TLS_MODULES 64
/* AMD64 variant II TLS places the static TLS block immediately before
 * the thread pointer. The first word is available at %fs:0. */
struct kilons_tcb {
    uint64_t self;
    int32_t errno_value;
    uint32_t reserved;
    uint64_t dtv[KILONS_TLS_MODULES];
};
struct kilons_tls_index { uint64_t module,offset; };
#define KILONS_SYS_THREAD_CREATE 600
#define KILONS_SYS_THREAD_EXIT 601
#define KILONS_SYS_THREAD_JOIN 602
#define KILONS_SYS_THREAD_DETACH 603
#define KILONS_SYS_THREAD_SELF 604
#define KILONS_SYS_THREAD_KILL 605
#define KILONS_SYS_FUTEX_WAIT 606
#define KILONS_SYS_FUTEX_WAKE 607
/* Internal libc resolver transport. Public callers use getaddrinfo. */
#define KILONS_SYS_RESOLVE 608
#define KILONS_SYS_FUTEX_WAIT_TIMED 609
#define KILONS_SYS_THREAD_CANCEL 615
#define KILONS_SYS_CANCEL_CONTROL 616
#define KILONS_SYS_ROBUST_MUTEX 619
#endif
