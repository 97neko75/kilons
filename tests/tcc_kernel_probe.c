/* Compiled by the freestanding compiler and called from a hosted test. */
#include <kilons/checked.h>
#include <stdint.h>
_Static_assert(sizeof(void *) == 8, "AMD64 pointer width");
struct aligned_probe { _Alignas(16) unsigned char bytes[16]; };
_Static_assert(_Alignof(struct aligned_probe) == 16, "alignment");
int tcc_probe(void) {
    uint8_t a=1,ea=1; uint16_t b=2,eb=2;
    uint32_t c=3,ec=3; uint64_t d=4,ed=4;
    _Static_assert(sizeof(c)==4, "32 bit scalar");
    if(!__atomic_compare_exchange_n(&a,&ea,5,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST) || a!=5)return 1;
    if(!__atomic_compare_exchange_n(&b,&eb,6,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST) || b!=6)return 2;
    if(!__atomic_compare_exchange_n(&c,&ec,7,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST) || c!=7)return 3;
    if(!__atomic_compare_exchange_n(&d,&ed,8,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST) || d!=8)return 4;
    if(__atomic_compare_exchange_n(&d,&ed,9,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST) || ed!=8)return 5;
    if(__atomic_fetch_add(&a,2,__ATOMIC_RELAXED)!=5 || a!=7)return 6;
    if(__atomic_fetch_sub(&b,2,__ATOMIC_RELAXED)!=6 || b!=4)return 7;
    if(__atomic_exchange_n(&c,11,__ATOMIC_ACQ_REL)!=7 || c!=11)return 8;
    __atomic_store_n(&d,12,__ATOMIC_RELEASE);
    if(__atomic_load_n(&d,__ATOMIC_ACQUIRE)!=12)return 9;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    size_t n; int64_t v;
    if(!kilons_mul_size(SIZE_MAX,2,&n) || n!=SIZE_MAX-1 || kilons_mul_size(4,8,&n) || n!=32)return 10;
    if(!kilons_add_i64(INT64_MAX,1,&v) || kilons_add_i64(-10,3,&v) || v!=-7)return 11;
    return 0;
}
