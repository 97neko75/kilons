/* Exercise the same growing process table with real concurrent host threads. */
#include <kilons/process.h>
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <threads.h>

void *kmalloc(size_t n){return malloc(n);}
bool kfree(void *p){free(p);return true;}
static int worker(void *arg) {
    unsigned id=(unsigned)(uintptr_t)arg;
    for(unsigned i=0;i<400;i++) {
        uint32_t pid=1000+id*1000+i;
        assert(process_create_child(pid,1));
        assert(process_start(pid));
        process_account_tick(pid,false);
        assert(process_exit(pid,42));
        int status=0;
        assert(process_collect(1,pid,&status) && status==42);
    }
    return 0;
}
static unsigned callbacks;
static int reader(void *unused) {
    (void)unused;
    for(unsigned i=0;i<1200;i++) {
        assert(process_state_of(1)==PROCESS_RUNNING);
        struct kilons_proc_info info;
        int snap=process_snapshot(0,&info);
        if(snap<=0 || info.pid!=1) {
            fprintf(stderr,"snapshot failure: result=%d pid=%u iteration=%u\n",snap,info.pid,i);
            abort();
        }
        assert(process_parent_of(2)==1);
    }
    return 0;
}
static void signal_callback(uint32_t pid,int sig) {
    assert(pid==2 && sig==18);
    /* Signal delivery is allowed to reenter the process table. */
    assert(process_state_of(pid)==PROCESS_READY);
    callbacks++;
}
int main(void) {
    assert(process_create_child(1,0) && process_start(1));
    process_set_reaper(1);
    process_set_name(1,"parent-survives-growth");
    /* Force multiple expansions with a parent in the old allocation. */
    for(uint32_t i=2;i<150;i++)assert(process_create_child(i,1));
    struct kilons_proc_info info;
    assert(process_snapshot(0,&info)>0);
    unsigned n=0;
    const char *name="parent-survives-growth";
    while(name[n]){assert(info.name[n]==name[n]);n++;}
    assert(process_send_signal(1,2,18,0,0,signal_callback)==0 && callbacks==1);
    thrd_t threads[4],readers[2];
    for(unsigned i=0;i<2;i++)assert(thrd_create(&readers[i],reader,NULL)==thrd_success);
    for(unsigned i=0;i<4;i++)assert(thrd_create(&threads[i],worker,(void *)(uintptr_t)i)==thrd_success);
    for(unsigned i=0;i<4;i++){int rc;assert(thrd_join(threads[i],&rc)==thrd_success && !rc);}
    for(unsigned i=0;i<2;i++){int rc;assert(thrd_join(readers[i],&rc)==thrd_success && !rc);}
    assert(process_validate());
    puts("Process table concurrent growth, lifecycle and signal callbacks PASS");
}
