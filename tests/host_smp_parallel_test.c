#include <kilons/smp.h>
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>

static pthread_t caller,threads[3];
static unsigned stopping,seen[257],remote;
static void *worker(void *arg) {
    unsigned slot=(unsigned)(uintptr_t)arg;
    while(!__atomic_load_n(&stopping,__ATOMIC_ACQUIRE))
        if(!smp_test_step(slot))sched_yield();
    return 0;
}
static void visit(void *arg,unsigned first,unsigned count) {
    (void)arg;
    assert(first<257 && count && count<=257-first);
    if(!pthread_equal(pthread_self(),caller))
        __atomic_store_n(&remote,1,__ATOMIC_RELEASE);
    else {
        /* Ensure this test actually exercises a remote CPU. */
        while(!__atomic_load_n(&remote,__ATOMIC_ACQUIRE))sched_yield();
    }
    for(unsigned i=first;i<first+count;i++)
        assert(__atomic_fetch_add(&seen[i],1,__ATOMIC_RELAXED)==0);
}
int main(void) {
    smp_test_reset();caller=pthread_self();
    for(unsigned i=0;i<3;i++)assert(smp_test_add_worker());
    for(unsigned i=0;i<3;i++)assert(!pthread_create(&threads[i],0,worker,(void *)(uintptr_t)i));
    for(unsigned round=0;round<200;round++) {
        memset(seen,0,sizeof seen);__atomic_store_n(&remote,0,__ATOMIC_RELEASE);
        smp_parallel_for(257,1+round%11,visit,0);
        for(unsigned i=0;i<257;i++)assert(seen[i]==1);
    }
    smp_parallel_for(0,1,visit,0);
    __atomic_store_n(&stopping,1,__ATOMIC_RELEASE);
    for(unsigned i=0;i<3;i++)assert(!pthread_join(threads[i],0));
    smp_test_reset();puts("SMP parallel ranges / join / concurrent mailbox PASS");
}
