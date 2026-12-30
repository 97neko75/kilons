#ifndef KILONS_CANCEL_INTERNAL_H
#define KILONS_CANCEL_INTERNAL_H
#include "syscall_internal.h"
#include "../../include/tls_abi.h"
#include <pthread.h>
static inline void k_cancel_enter(void) {
    if(k_syscall3(KILONS_SYS_CANCEL_CONTROL,3,0,0)>0)pthread_testcancel();
}
static inline void k_cancel_leave(void) {
    if(k_syscall3(KILONS_SYS_CANCEL_CONTROL,4,0,0)>0)pthread_testcancel();
}
static inline void k_cancel_unmark(void) {
    (void)k_syscall3(KILONS_SYS_CANCEL_CONTROL,4,0,0);
}
#endif
