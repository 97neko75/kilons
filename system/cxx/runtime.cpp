/* Itanium C++ ABI primitives for static, exception-free kilons programs.
 * The full C++ standard library and exception unwinder are separate ports. */
#include <new>
#include <stdlib.h>
#include <stdint.h>
#include <sched.h>

namespace std { const nothrow_t nothrow{}; }

static void *allocate_aligned(size_t size,size_t alignment) noexcept {
    if(alignment<alignof(void *) || (alignment&(alignment-1)) ||
       alignment>SIZE_MAX-sizeof(void *) || size>SIZE_MAX-alignment-sizeof(void *))return nullptr;
    void *raw=malloc((size?size:1)+alignment-1+sizeof(void *));
    if(!raw)return nullptr;
    uintptr_t ptr=((uintptr_t)raw+sizeof(void *)+alignment-1)&~(uintptr_t)(alignment-1);
    ((void **)ptr)[-1]=raw;
    return (void *)ptr;
}
void *operator new(size_t n) {void *p=malloc(n?n:1);if(!p)abort();return p;}
void *operator new[](size_t n) {return ::operator new(n);}
void operator delete(void *p) noexcept {free(p);}
void operator delete[](void *p) noexcept {free(p);}
void operator delete(void *p,size_t) noexcept {free(p);}
void operator delete[](void *p,size_t) noexcept {free(p);}
void *operator new(size_t n,const std::nothrow_t &) noexcept {return malloc(n?n:1);}
void *operator new[](size_t n,const std::nothrow_t &) noexcept {return malloc(n?n:1);}
void operator delete(void *p,const std::nothrow_t &) noexcept {free(p);}
void operator delete[](void *p,const std::nothrow_t &) noexcept {free(p);}
void *operator new(size_t n,std::align_val_t a) {
    void *p=allocate_aligned(n,(size_t)a);if(!p)abort();return p;
}
void *operator new[](size_t n,std::align_val_t a) {return ::operator new(n,a);}
void operator delete(void *p,std::align_val_t) noexcept {if(p)free(((void **)p)[-1]);}
void operator delete[](void *p,std::align_val_t a) noexcept {::operator delete(p,a);}
void operator delete(void *p,size_t,std::align_val_t a) noexcept {::operator delete(p,a);}
void operator delete[](void *p,size_t,std::align_val_t a) noexcept {::operator delete(p,a);}
void *operator new(size_t,void *p) noexcept {return p;}
void *operator new[](size_t,void *p) noexcept {return p;}
void operator delete(void *,void *) noexcept {}
void operator delete[](void *,void *) noexcept {}

extern "C" {
#ifndef KILONS_CXX_HOST_TEST
void *__dso_handle=&__dso_handle;
#endif
void __cxa_pure_virtual(void) {abort();}
void __cxa_deleted_virtual(void) {abort();}
/* A guard's low byte is the initialized flag. Other bits serialize callers. */
int __cxa_guard_acquire(uint64_t *guard) {
    unsigned char *p=(unsigned char *)guard;
    for(;;) {
        if(__atomic_load_n(p,__ATOMIC_ACQUIRE))return 0;
        unsigned char expected=0;
        if(__atomic_compare_exchange_n(p+1,&expected,1,false,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
            if(__atomic_load_n(p,__ATOMIC_ACQUIRE)) {
                __atomic_store_n(p+1,0,__ATOMIC_RELEASE);return 0;
            }
            return 1;
        }
        sched_yield();
    }
}
void __cxa_guard_release(uint64_t *guard) {
    unsigned char *p=(unsigned char *)guard;
    __atomic_store_n(p,1,__ATOMIC_RELEASE);
    __atomic_store_n(p+1,0,__ATOMIC_RELEASE);
}
void __cxa_guard_abort(uint64_t *guard) {
    __atomic_store_n((unsigned char *)guard+1,0,__ATOMIC_RELEASE);
}
}
