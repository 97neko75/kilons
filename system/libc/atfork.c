#include <pthread.h>
#include <errno.h>
#include "atfork_internal.h"

static struct kilons_atfork_set registered;
static unsigned busy;
static void lock(void) {
    while(__atomic_exchange_n(&busy,1,__ATOMIC_ACQUIRE)) {
        /* The lock protects only a bounded in-memory copy. */
        __asm__ volatile("pause" ::: "memory");
    }
}
static void unlock(void){__atomic_store_n(&busy,0,__ATOMIC_RELEASE);}
int pthread_atfork(void (*prepare)(void),void (*parent)(void),void (*child)(void))
{
    lock();
    if(registered.count==KILONS_ATFORK_MAX){unlock();return ENOMEM;}
    registered.entries[registered.count++]=(struct kilons_atfork_entry){prepare,parent,child};
    unlock();return 0;
}
void k_atfork_prepare(struct kilons_atfork_set *set)
{
    lock();*set=registered;unlock();
    for(unsigned i=set->count;i;i--)
        if(set->entries[i-1].prepare)set->entries[i-1].prepare();
}
/* Keep the registry unlocked while calling user callbacks. Lock just around
 * the syscall so a child never inherits a lock owned by another thread. */
void k_atfork_lock(void){lock();}
void k_atfork_complete(struct kilons_atfork_set *set,int child)
{
    unlock();
    for(unsigned i=0;i<set->count;i++) {
        void (*fn)(void)=child?set->entries[i].child:set->entries[i].parent;
        if(fn)fn();
    }
}
