#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
extern int tcc_probe(void);
extern uint64_t kilons_tcc_atomic_add(volatile void *,uint64_t,unsigned long);
static uint64_t counter;
static void *worker(void *unused) {
    (void)unused;
    for(unsigned i=0;i<100000;i++)(void)kilons_tcc_atomic_add(&counter,1,8);
    return NULL;
}
int main(void) {
    int result=tcc_probe();
    if(result){fprintf(stderr,"TinyCC kernel probe failed at %d\n",result);return 1;}
    pthread_t threads[4];
    for(unsigned i=0;i<4;i++)if(pthread_create(&threads[i],NULL,worker,NULL))return 2;
    for(unsigned i=0;i<4;i++)if(pthread_join(threads[i],NULL))return 3;
    if(counter!=400000){fprintf(stderr,"atomic counter: %llu\n",(unsigned long long)counter);return 4;}
    puts("TinyCC kernel C11 subset, atomic widths, overflow and concurrent add PASS");
    return 0;
}
