#include <kilons/process.h>
#include <assert.h>
#include <stdio.h>
int main(void) {
    assert(process_create_child(1,0));
    assert(process_create_child(2,1));
    assert(process_create_thread(3,2));
    assert(process_create_thread(4,3));
    assert(process_thread_group(4)==2 && process_thread_live_count(2)==3);
    assert(process_start(2) && process_start(3) && process_start(4));
    int status=0;uint64_t value=0;
    assert(process_wait_events(1,2,0,&status,false,0,1)==0);
    assert(process_thread_join(2,2,&value)==-35);
    assert(process_thread_join(2,3,&value)==0);
    assert(process_thread_join(4,3,&value)==-22);
    process_thread_exit(3,0x123456789ULL);
    assert(process_thread_join(2,3,&value)==1 && value==0x123456789ULL);
    assert(process_state_of(3)==PROCESS_FREE);
    assert(process_thread_detach(2,4)==0);
    process_thread_exit(4,42);
    assert(process_state_of(4)==PROCESS_FREE);
    process_leader_thread_exit(2,9);
    assert(process_thread_live_count(2)==0);
    assert(process_group_exit(2,7<<8));
    assert(process_wait_events(1,2,0,&status,false,0,1)==2 && status==(7<<8));
    assert(process_validate());
    puts("host_threads_test PASS");
    return 0;
}
