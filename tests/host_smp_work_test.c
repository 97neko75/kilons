#include <kilons/smp.h>
#include <assert.h>
#include <stdio.h>
static void add(void *p){(*(int *)p)++;}
int main(void) {
    int value=0;
    smp_test_reset();smp_start();assert(smp_online_cpus()==1);
    assert(smp_work_submit(add,&value)<0);
    assert(smp_test_add_worker() && smp_test_add_worker());
    assert(smp_online_cpus()==3);
    int a=smp_work_submit(add,&value),b=smp_work_submit(add,&value);
    assert(a>0 && b>0 && a!=b && smp_work_submit(add,&value)<0);
    assert(!smp_work_finished(a) && !smp_test_step(2));
    assert(smp_test_step(0) && value==1 && !smp_test_step(0));
    assert(smp_work_finished(a) && !smp_work_finished(a));
    assert(smp_test_step(1) && value==2 && smp_work_finished(b));
    int c=smp_work_submit(add,&value);
    assert(c>0 && c!=a && smp_test_step(0));
    assert(!smp_work_finished(a) && smp_work_finished(c));
    smp_test_reset();assert(smp_online_cpus()==1);
    puts("SMP worker mailbox lifecycle PASS");
}
