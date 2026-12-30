/* Hosted process-table tests for the user-thread lifecycle. */
#include <kilons/process.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void) {
    uint64_t value=0;
    int status=0;
    assert(process_create_child(1,0) && process_start(1));
    assert(process_create_child(10,1) && process_start(10));
    assert(process_create_thread(11,10) && process_start(11));
    assert(process_create_thread(12,11) && process_start(12));
    assert(process_thread_group(12)==10 && process_thread_live_count(10)==3);
    assert(!process_is_child(10,11));
    assert(process_thread_join(11,11,&value)==-35);
    assert(process_thread_join(1,11,&value)==-3);
    assert(process_thread_join(11,12,&value)==0);
    assert(process_thread_join(10,12,&value)==-22);
    process_thread_join_cancel(10,12);
    assert(process_thread_join(10,12,&value)==-22);
    process_thread_join_cancel(11,12);
    assert(process_thread_join(10,12,&value)==0);
    process_thread_exit(12,UINT64_C(0x123456789abcdef0));
    assert(process_state_of(12)==PROCESS_ZOMBIE);
    assert(!process_collect(10,12,&status));
    assert(process_thread_join(10,12,&value)==1);
    assert(value==UINT64_C(0x123456789abcdef0) && process_state_of(12)==PROCESS_FREE);
    assert(process_thread_join(10,12,&value)==-3);
    assert(process_thread_detach(10,11)==0);
    assert(process_thread_detach(10,11)==-22);
    process_thread_exit(11,7);
    assert(process_state_of(11)==PROCESS_FREE && process_thread_live_count(10)==1);

    /* An exited leader may be joined while a worker keeps the process alive. */
    assert(process_create_thread(13,10) && process_start(13));
    process_leader_thread_exit(10,99);
    assert(process_thread_live_count(10)==1);
    assert(process_thread_join(13,10,&value)==1 && value==99);
    assert(process_thread_join(13,10,&value)==-22);
    assert(process_block(10));
    /* exec by a worker keeps the leader ID, drops siblings and wakes it. */
    assert(process_create_thread(14,13) && process_start(14));
    assert(process_thread_exec(13));
    assert(process_thread_group(10)==10 && process_state_of(10)==PROCESS_RUNNING);
    assert(process_state_of(13)==PROCESS_FREE && process_state_of(14)==PROCESS_FREE);
    assert(process_thread_live_count(10)==1);
    assert(!process_thread_exec(13));
    assert(process_group_exit(10,42));
    assert(process_collect(1,10,&status) && status==42);
    assert(process_validate());
    puts("thread join / detach / cancellation / leader exit / exec PASS");
    return 0;
}
