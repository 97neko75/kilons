#ifndef KILONS_TCC_KERNEL_H
#define KILONS_TCC_KERNEL_H
/* Included only by the experimental freestanding TinyCC kernel build.
 * All operations use the sequentially consistent AMD64 implementation.
 * The stronger ordering also covers acquire, release and relaxed requests.
 */
#ifdef __TINYC__
#include <stddef.h>
#include <stdint.h>
#define __ATOMIC_RELAXED 0
#define __ATOMIC_ACQUIRE 2
#define __ATOMIC_RELEASE 3
#define __ATOMIC_ACQ_REL 4
#define __ATOMIC_SEQ_CST 5
uint64_t kilons_tcc_atomic_load(const volatile void *,size_t);
void kilons_tcc_atomic_store(volatile void *,uint64_t,size_t);
uint64_t kilons_tcc_atomic_exchange(volatile void *,uint64_t,size_t);
uint64_t kilons_tcc_atomic_add(volatile void *,uint64_t,size_t);
int kilons_tcc_atomic_cas(volatile void *,void *,uint64_t,size_t);
void kilons_tcc_atomic_fence(void);
#define __atomic_load_n(p,order) ((void)(order),(__typeof__(*(p)))kilons_tcc_atomic_load((p),sizeof(*(p))))
#define __atomic_store_n(p,v,order) ((void)(order),kilons_tcc_atomic_store((p),(uint64_t)(v),sizeof(*(p))))
#define __atomic_exchange_n(p,v,order) ((void)(order),(__typeof__(*(p)))kilons_tcc_atomic_exchange((p),(uint64_t)(v),sizeof(*(p))))
#define __atomic_fetch_add(p,v,order) ((void)(order),(__typeof__(*(p)))kilons_tcc_atomic_add((p),(uint64_t)(v),sizeof(*(p))))
#define __atomic_fetch_sub(p,v,order) ((void)(order),(__typeof__(*(p)))kilons_tcc_atomic_add((p),0ULL-(uint64_t)(v),sizeof(*(p))))
#define __atomic_add_fetch(p,v,order) __extension__ ({ __typeof__(p) kp_=(p); __typeof__(*kp_) kv_=(v); (__typeof__(*kp_))(__atomic_fetch_add(kp_,kv_,order)+kv_); })
#define __atomic_compare_exchange_n(p,e,v,weak,success,failure) \
    ((void)(weak),(void)(success),(void)(failure),kilons_tcc_atomic_cas((p),(e),(uint64_t)(v),sizeof(*(p))))
#define __atomic_thread_fence(order) ((void)(order),kilons_tcc_atomic_fence())
#endif
#endif
