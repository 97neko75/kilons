#include <pthread.h>
#include <errno.h>
#include <stdlib.h>
#include "syscall_internal.h"
#include "cancel_internal.h"
#include "../../include/tls_abi.h"

static long raw(long n,long a,long b,long c,long d) {
    return k_syscall6(n,a,b,c,d,0,0);
}
static void wait_shared(unsigned *word,unsigned expected,int shared) {
    (void)raw(KILONS_SYS_FUTEX_WAIT,(long)word,expected,0,shared);
}
static void wake_shared(unsigned *word,unsigned count,int shared) {
    (void)raw(KILONS_SYS_FUTEX_WAKE,(long)word,count,0,shared);
}
static void wait_word(unsigned *word,unsigned expected) {wait_shared(word,expected,0);}
static void wake_word(unsigned *word,unsigned count) {wake_shared(word,count,0);}
static unsigned load(const unsigned *p) {return __atomic_load_n(p,__ATOMIC_ACQUIRE);}
static void store(unsigned *p,unsigned v) {__atomic_store_n(p,v,__ATOMIC_RELEASE);}
static unsigned exchange(unsigned *p,unsigned v) {return __atomic_exchange_n(p,v,__ATOMIC_ACQ_REL);}

int pthread_attr_init(pthread_attr_t *a) {
    if(!a)return EINVAL;
    a->stack_size=128*1024;a->detachstate=PTHREAD_CREATE_JOINABLE;return 0;
}
int pthread_attr_destroy(pthread_attr_t *a) {return a?0:EINVAL;}
int pthread_attr_setstacksize(pthread_attr_t *a,size_t n) {
    if(!a || n<PTHREAD_STACK_MIN || n>8U*1024U*1024U)return EINVAL;
    a->stack_size=n;return 0;
}
int pthread_attr_getstacksize(const pthread_attr_t *a,size_t *n) {
    if(!a || !n)return EINVAL;
    *n=a->stack_size;return 0;
}
int pthread_attr_setdetachstate(pthread_attr_t *a,int state) {
    if(!a || (state!=0 && state!=1))return EINVAL;
    a->detachstate=state;return 0;
}
int pthread_attr_getdetachstate(const pthread_attr_t *a,int *state) {
    if(!a || !state)return EINVAL;
    *state=a->detachstate;return 0;
}
pthread_t pthread_self(void) {return (pthread_t)raw(KILONS_SYS_THREAD_SELF,0,0,0,0);}
int pthread_equal(pthread_t a,pthread_t b) {return a==b;}
int pthread_kill(pthread_t t,int sig) {return (int)-raw(KILONS_SYS_THREAD_KILL,t,sig,0,0);}

#define KEY_SLOTS PTHREAD_KEYS_MAX
struct key_slot {unsigned generation;void (*destructor)(void *);int used;};
static struct key_slot keys[KEY_SLOTS];
struct key_value {unsigned generation;void *value;};
static __thread struct key_value values[KEY_SLOTS];
static pthread_mutex_t key_lock=PTHREAD_MUTEX_INITIALIZER;
int pthread_key_create(pthread_key_t *key,void (*destructor)(void *)) {
    if(!key)return EINVAL;
    pthread_mutex_lock(&key_lock);
    for(unsigned i=0;i<KEY_SLOTS;i++)if(!keys[i].used) {
        if(++keys[i].generation==0)keys[i].generation=1;
        keys[i].used=1;keys[i].destructor=destructor;*key=i;
        pthread_mutex_unlock(&key_lock);return 0;
    }
    pthread_mutex_unlock(&key_lock);return EAGAIN;
}
int pthread_key_delete(pthread_key_t key) {
    if(key>=KEY_SLOTS)return EINVAL;
    pthread_mutex_lock(&key_lock);
    if(!keys[key].used){pthread_mutex_unlock(&key_lock);return EINVAL;}
    keys[key].used=0;keys[key].destructor=NULL;
    pthread_mutex_unlock(&key_lock);return 0;
}
int pthread_setspecific(pthread_key_t key,const void *value) {
    if(key>=KEY_SLOTS)return EINVAL;
    pthread_mutex_lock(&key_lock);
    if(!keys[key].used){pthread_mutex_unlock(&key_lock);return EINVAL;}
    values[key].generation=keys[key].generation;values[key].value=(void *)value;
    pthread_mutex_unlock(&key_lock);return 0;
}
void *pthread_getspecific(pthread_key_t key) {
    if(key>=KEY_SLOTS)return NULL;
    pthread_mutex_lock(&key_lock);
    void *v=keys[key].used && values[key].generation==keys[key].generation?values[key].value:NULL;
    pthread_mutex_unlock(&key_lock);return v;
}
static __thread struct __kilons_cleanup *cleanup_top;

void __kilons_cleanup_push(struct __kilons_cleanup *p) {
    p->previous=cleanup_top;cleanup_top=p;
}
void __kilons_cleanup_pop(struct __kilons_cleanup *p,int execute) {
    if(cleanup_top==p)cleanup_top=p->previous;
    if(execute && p->fn)p->fn(p->arg);
}
static _Noreturn void cancel_entry(void) {pthread_exit(PTHREAD_CANCELED);}
int pthread_cancel(pthread_t t) {
    return (int)-raw(KILONS_SYS_THREAD_CANCEL,(long)t,0,0,0);
}
int pthread_setcancelstate(int state,int *old) {
    if(state!=PTHREAD_CANCEL_ENABLE && state!=PTHREAD_CANCEL_DISABLE)return EINVAL;
    long rc=raw(KILONS_SYS_CANCEL_CONTROL,1,state,0,0);
    if(rc<0)return (int)-rc;
    if(old)*old=(int)rc;
    if(state==PTHREAD_CANCEL_ENABLE) {
        long async=raw(KILONS_SYS_CANCEL_CONTROL,0,0,0,0);
        /* Deferred cancellation is acted on at the next cancellation point. */
        (void)async;
    }
    return 0;
}
int pthread_setcanceltype(int type,int *old) {
    if(type!=PTHREAD_CANCEL_DEFERRED && type!=PTHREAD_CANCEL_ASYNCHRONOUS)return EINVAL;
    long rc=raw(KILONS_SYS_CANCEL_CONTROL,2,type,(long)cancel_entry,0);
    if(rc<0)return (int)-rc;
    if(old)*old=(int)rc;
    if(type==PTHREAD_CANCEL_ASYNCHRONOUS)pthread_testcancel();
    return 0;
}
void pthread_testcancel(void) {
    if(raw(KILONS_SYS_CANCEL_CONTROL,0,0,0,0)>0) {
        (void)raw(KILONS_SYS_CANCEL_CONTROL,1,PTHREAD_CANCEL_DISABLE,0,0);
        pthread_exit(PTHREAD_CANCELED);
    }
}
void k_run_thread_exit_handlers(void);
_Noreturn void pthread_exit(void *value) {
    (void)raw(KILONS_SYS_CANCEL_CONTROL,1,PTHREAD_CANCEL_DISABLE,0,0);
    while(cleanup_top)__kilons_cleanup_pop(cleanup_top,1);
    for(unsigned pass=0;pass<PTHREAD_DESTRUCTOR_ITERATIONS;pass++) {
        int called=0;
        for(unsigned i=0;i<KEY_SLOTS;i++) {
            void (*destroy)(void *)=NULL;void *v=NULL;
            pthread_mutex_lock(&key_lock);
            if(keys[i].used && keys[i].generation==values[i].generation && values[i].value) {
                destroy=keys[i].destructor;v=values[i].value;values[i].value=NULL;
            }
            pthread_mutex_unlock(&key_lock);
            if(destroy && v){called=1;destroy(v);}
        }
        if(!called)break;
    }
    k_run_thread_exit_handlers();
    (void)raw(KILONS_SYS_THREAD_EXIT,(long)value,0,0,0);
    for(;;){}
}
struct start_info {void *(*fn)(void *);void *arg;};
static _Noreturn void thread_start(void *(*fn)(void *),void *arg) {
    /* The kernel enters with fn and arg in the first two argument registers. */
    pthread_exit(fn(arg));
}
int pthread_create(pthread_t *thread,const pthread_attr_t *a,void *(*fn)(void *),void *arg) {
    if(!thread || !fn || (a && (a->stack_size<PTHREAD_STACK_MIN ||
       a->stack_size>8U*1024U*1024U || (a->detachstate!=0 && a->detachstate!=1))))return EINVAL;
    long tid=raw(KILONS_SYS_THREAD_CREATE,(long)thread_start,(long)fn,(long)arg,a?(long)a->stack_size:0);
    if(tid<0)return (int)-tid;
    *thread=(pthread_t)tid;
    if(a && a->detachstate)return pthread_detach(*thread);
    return 0;
}
int pthread_join(pthread_t t,void **value) {
    if(!t || t>0x7fffffffUL)return ESRCH;
    k_cancel_enter();
    long rc=raw(KILONS_SYS_THREAD_JOIN,t,(long)value,0,0);
    k_cancel_leave();
    return (int)-rc;
}
int pthread_detach(pthread_t t) {
    if(!t || t>0x7fffffffUL)return ESRCH;
    return (int)-raw(KILONS_SYS_THREAD_DETACH,t,0,0,0);
}

int pthread_mutexattr_init(pthread_mutexattr_t *a) {if(!a)return EINVAL;a->type=0;a->robust=0;a->shared=0;return 0;}
int pthread_mutexattr_destroy(pthread_mutexattr_t *a) {return a?0:EINVAL;}
int pthread_mutexattr_settype(pthread_mutexattr_t *a,int type) {
    if(!a || type<0 || type>2)return EINVAL;
    a->type=type;return 0;
}
int pthread_mutexattr_gettype(const pthread_mutexattr_t *a,int *type) {
    if(!a || !type)return EINVAL;
    *type=a->type;return 0;
}
int pthread_mutexattr_setrobust(pthread_mutexattr_t *a,int robust) {
    if(!a || (robust!=PTHREAD_MUTEX_STALLED && robust!=PTHREAD_MUTEX_ROBUST))return EINVAL;
    a->robust=robust;return 0;
}
int pthread_mutexattr_getrobust(const pthread_mutexattr_t *a,int *robust) {
    if(!a || !robust)return EINVAL;
    *robust=a->robust;return 0;
}
int pthread_mutex_init(pthread_mutex_t *m,const pthread_mutexattr_t *a) {
    if(!m || (a && (a->type<0 || a->type>2)))return EINVAL;
    if(a && (a->robust<0 || a->robust>1 || (unsigned)a->shared>1))return EINVAL;
    *m=(pthread_mutex_t){.type=a?a->type:0,.robust=a?a->robust:0,.shared=a?a->shared:0};return 0;
}
int pthread_mutex_destroy(pthread_mutex_t *m) {return !m?EINVAL:(load(&m->state)||load(&m->owner))?EBUSY:0;}
/* A robust mutex uses its owner word as the atomic lock. Register before
 * attempting acquisition so a preemption at any instruction is covered. */
static int robust_register(pthread_mutex_t *m,int add) {
    long rc=raw(KILONS_SYS_ROBUST_MUTEX,(long)m,add,0,0);
    return rc<0?(int)-rc:0;
}
static int wait_until(unsigned *,unsigned,clockid_t,const struct timespec *,int);
static int mutex_acquired(pthread_mutex_t *m,unsigned self) {
    store(&m->owner,self);m->depth=1;return 0;
}
static int robust_lock(pthread_mutex_t *m,int attempt,clockid_t clock,const struct timespec *deadline) {
    unsigned self=(unsigned)pthread_self();
    if(load(&m->owner)==self) {
        if(m->type==PTHREAD_MUTEX_ERRORCHECK)return attempt?EBUSY:EDEADLK;
        if(m->type==PTHREAD_MUTEX_RECURSIVE) {
            if(m->depth==UINT32_MAX)return EAGAIN;
            m->depth++;return 0;
        }
        if(attempt)return EBUSY;
    }
    int rc=robust_register(m,1);
    if(rc)return rc;
    for(;;) {
        unsigned zero=0;
        if(__atomic_compare_exchange_n(&m->owner,&zero,self,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
            m->depth=1;
            if(m->recovery==3) {
                m->depth=0;store(&m->owner,0);wake_shared(&m->owner,UINT32_MAX,m->shared);
                (void)robust_register(m,0);return ENOTRECOVERABLE;
            }
            if(m->recovery==1){m->recovery=2;return EOWNERDEAD;}
            return 0;
        }
        if(attempt){(void)robust_register(m,0);return EBUSY;}
        if(deadline) {
            rc=wait_until(&m->owner,zero,clock,deadline,m->shared);
            if(rc){(void)robust_register(m,0);return rc;}
        } else wait_shared(&m->owner,zero,m->shared);
    }
}
int pthread_mutex_trylock(pthread_mutex_t *m) {
    if(!m)return EINVAL;
    if(m->robust)return robust_lock(m,1,0,NULL);
    unsigned self=(unsigned)pthread_self();
    if(m->type && load(&m->owner)==self) {
        if(m->type==PTHREAD_MUTEX_ERRORCHECK)return EBUSY;
        if(m->depth==UINT32_MAX)return EAGAIN;
        m->depth++;return 0;
    }
    unsigned expected=0;
    if(!__atomic_compare_exchange_n(&m->state,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return EBUSY;
    return mutex_acquired(m,self);
}
int pthread_mutex_lock(pthread_mutex_t *m) {
    if(!m)return EINVAL;
    if(m->robust)return robust_lock(m,0,0,NULL);
    unsigned self=(unsigned)pthread_self();
    if(m->type && load(&m->owner)==self) {
        if(m->type==PTHREAD_MUTEX_ERRORCHECK)return EDEADLK;
        if(m->depth==UINT32_MAX)return EAGAIN;
        m->depth++;return 0;
    }
    unsigned expected=0;
    if(__atomic_compare_exchange_n(&m->state,&expected,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED))
        return mutex_acquired(m,self);
    for(;;) {
        if(exchange(&m->state,2)==0)return mutex_acquired(m,self);
        wait_shared(&m->state,2,m->shared);
    }
}
int pthread_mutex_unlock(pthread_mutex_t *m) {
    if(!m)return EINVAL;
    if(load(&m->owner)!=(unsigned)pthread_self())return EPERM;
    if(m->depth>1){m->depth--;return 0;}
    if(m->robust) {
        if(m->recovery==2)m->recovery=3;
        m->depth=0;store(&m->owner,0);
        wake_shared(&m->owner,UINT32_MAX,m->shared);
        (void)robust_register(m,0);return 0;
    }
    m->depth=0;store(&m->owner,0);
    if(exchange(&m->state,0)==2)wake_shared(&m->state,1,m->shared);
    return 0;
}
int pthread_mutex_consistent(pthread_mutex_t *m) {
    if(!m || !m->robust || m->recovery!=2)return EINVAL;
    if(load(&m->owner)!=(unsigned)pthread_self())return EPERM;
    m->recovery=0;return 0;
}
static int valid_clock(clockid_t clock) {return clock==CLOCK_REALTIME || clock==CLOCK_MONOTONIC;}
static int valid_deadline(clockid_t clock,const struct timespec *deadline) {
    return valid_clock(clock) && deadline && deadline->tv_nsec>=0 && deadline->tv_nsec<1000000000L;
}
/* Return a relative timeout for the kernel, using the requested clock. */
static int wait_until(unsigned *word,unsigned expected,clockid_t clock,const struct timespec *deadline,int shared) {
    struct timespec now,delay;
    int saved=errno;
    if(clock_gettime(clock,&now)<0){int error=errno;errno=saved;return error;}
    errno=saved;
    if(deadline->tv_sec<now.tv_sec ||
       (deadline->tv_sec==now.tv_sec && deadline->tv_nsec<=now.tv_nsec))return ETIMEDOUT;
    delay.tv_sec=deadline->tv_sec-now.tv_sec;
    delay.tv_nsec=deadline->tv_nsec-now.tv_nsec;
    if(delay.tv_nsec<0){delay.tv_nsec+=1000000000L;delay.tv_sec--;}
    long rc=raw(KILONS_SYS_FUTEX_WAIT_TIMED,(long)word,expected,(long)&delay,shared);
    /* A changed value or an interrupted wait is a permitted spurious wakeup. */
    return rc<0 && rc!=-EAGAIN && rc!=-EINTR?(int)-rc:0;
}
int pthread_mutex_clocklock(pthread_mutex_t *m,clockid_t clock,const struct timespec *deadline) {
    if(!m || !valid_deadline(clock,deadline))return EINVAL;
    if(m->robust)return robust_lock(m,0,clock,deadline);
    unsigned self=(unsigned)pthread_self();
    if(m->type==PTHREAD_MUTEX_ERRORCHECK && load(&m->owner)==self)return EDEADLK;
    int rc=pthread_mutex_trylock(m);
    if(rc!=EBUSY)return rc;
    for(;;) {
        if(exchange(&m->state,2)==0)return mutex_acquired(m,self);
        rc=wait_until(&m->state,2,clock,deadline,m->shared);
        if(rc)return rc;
    }
}
int pthread_mutex_timedlock(pthread_mutex_t *m,const struct timespec *deadline) {
    return pthread_mutex_clocklock(m,CLOCK_REALTIME,deadline);
}
int pthread_condattr_init(pthread_condattr_t *a) {
    if(!a)return EINVAL;
    a->clock=CLOCK_REALTIME;a->shared=0;return 0;
}
int pthread_condattr_destroy(pthread_condattr_t *a) {return a?0:EINVAL;}
int pthread_condattr_getclock(const pthread_condattr_t *a,clockid_t *clock) {
    if(!a || !clock)return EINVAL;
    *clock=a->clock;return 0;
}
int pthread_condattr_setclock(pthread_condattr_t *a,clockid_t clock) {
    if(!a || !valid_clock(clock))return EINVAL;
    a->clock=clock;return 0;
}
int pthread_cond_init(pthread_cond_t *c,const pthread_condattr_t *a) {
    if(!c || (a && !valid_clock(a->clock)))return EINVAL;
    *c=(pthread_cond_t){.clock=a?a->clock:CLOCK_REALTIME,.shared=a?a->shared:0};return 0;
}
int pthread_cond_destroy(pthread_cond_t *c) {return !c?EINVAL:load(&c->waiters)?EBUSY:0;}
int pthread_cond_wait(pthread_cond_t *c,pthread_mutex_t *m) {
    if(!c || !m)return EINVAL;
    k_cancel_enter();
    unsigned seq=load(&c->sequence);
    __atomic_add_fetch(&c->waiters,1,__ATOMIC_ACQ_REL);
    int rc=pthread_mutex_unlock(m);
    if(!rc){wait_shared(&c->sequence,seq,c->shared);k_cancel_unmark();rc=pthread_mutex_lock(m);}
    else k_cancel_unmark();
    __atomic_sub_fetch(&c->waiters,1,__ATOMIC_ACQ_REL);
    pthread_testcancel();return rc;
}
int pthread_cond_clockwait(pthread_cond_t *c,pthread_mutex_t *m,clockid_t clock,const struct timespec *deadline) {
    if(!c || !m || !valid_deadline(clock,deadline))return EINVAL;
    k_cancel_enter();
    unsigned seq=load(&c->sequence);
    __atomic_add_fetch(&c->waiters,1,__ATOMIC_ACQ_REL);
    int rc=pthread_mutex_unlock(m);
    if(!rc) {
        rc=wait_until(&c->sequence,seq,clock,deadline,c->shared);
        k_cancel_unmark();
        int lock_rc=pthread_mutex_lock(m);
        if(lock_rc)rc=lock_rc;
    }
    k_cancel_unmark();
    __atomic_sub_fetch(&c->waiters,1,__ATOMIC_ACQ_REL);
    pthread_testcancel();return rc;
}
int pthread_cond_timedwait(pthread_cond_t *c,pthread_mutex_t *m,const struct timespec *deadline) {
    if(!c)return EINVAL;
    return pthread_cond_clockwait(c,m,c->clock,deadline);
}
int pthread_cond_signal(pthread_cond_t *c) {
    if(!c)return EINVAL;
    __atomic_add_fetch(&c->sequence,1,__ATOMIC_RELEASE);wake_shared(&c->sequence,1,c->shared);return 0;
}
int pthread_cond_broadcast(pthread_cond_t *c) {
    if(!c)return EINVAL;
    __atomic_add_fetch(&c->sequence,1,__ATOMIC_RELEASE);wake_shared(&c->sequence,UINT32_MAX,c->shared);return 0;
}
static void once_abandon(void *arg) {
    pthread_once_t *o=arg;
    store(&o->state,0);wake_word(&o->state,UINT32_MAX);
}
int pthread_once(pthread_once_t *o,void (*fn)(void)) {
    if(!o || !fn)return EINVAL;
    for(;;) {
        unsigned state=load(&o->state);
        if(state==2)return 0;
        unsigned zero=0;
        if(__atomic_compare_exchange_n(&o->state,&zero,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
            pthread_cleanup_push(once_abandon,o);
            fn();
            pthread_cleanup_pop(0);
            store(&o->state,2);wake_word(&o->state,UINT32_MAX);return 0;
        }
        wait_word(&o->state,1);
    }
}
int pthread_rwlock_init(pthread_rwlock_t *l,const pthread_rwlockattr_t *a) {
    if(!l || (a && (unsigned)a->shared>1))return EINVAL;
    *l=(pthread_rwlock_t){.shared=a?a->shared:0};return 0;
}
/* UINT32_MAX denotes a writer; all other values count readers. */
int pthread_rwlock_destroy(pthread_rwlock_t *l) {
    return !l?EINVAL:(load(&l->readers)||load(&l->writer))?EBUSY:0;
}
static int rw_acquire(pthread_rwlock_t *l,int write,int attempt) {
    if(!l)return EINVAL;
    for(;;) {
        unsigned seq=load(&l->sequence);
        unsigned state=load(&l->readers);
        if(write) {
            unsigned zero=0;
            if(__atomic_compare_exchange_n(&l->readers,&zero,UINT32_MAX,0,
                                          __ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return 0;
        } else {
            while(state<UINT32_MAX-1) {
                if(__atomic_compare_exchange_n(&l->readers,&state,state+1,0,
                                                __ATOMIC_ACQUIRE,__ATOMIC_RELAXED))return 0;
            }
        }
        if(attempt)return EBUSY;
        wait_shared(&l->sequence,seq,l->shared);
    }
}
int pthread_rwlock_rdlock(pthread_rwlock_t *l) {return rw_acquire(l,0,0);}
int pthread_rwlock_wrlock(pthread_rwlock_t *l) {return rw_acquire(l,1,0);}
int pthread_rwlock_tryrdlock(pthread_rwlock_t *l) {return rw_acquire(l,0,1);}
int pthread_rwlock_trywrlock(pthread_rwlock_t *l) {return rw_acquire(l,1,1);}
static int rw_clocklock(pthread_rwlock_t *l,int write,clockid_t clock,const struct timespec *deadline) {
    if(!l || !valid_deadline(clock,deadline))return EINVAL;
    for(;;) {
        unsigned seq=load(&l->sequence);
        int rc=rw_acquire(l,write,1);
        if(rc!=EBUSY)return rc;
        rc=wait_until(&l->sequence,seq,clock,deadline,l->shared);
        if(rc)return rc;
    }
}
int pthread_rwlock_clockrdlock(pthread_rwlock_t *l,clockid_t clock,const struct timespec *deadline) {
    return rw_clocklock(l,0,clock,deadline);
}
int pthread_rwlock_clockwrlock(pthread_rwlock_t *l,clockid_t clock,const struct timespec *deadline) {
    return rw_clocklock(l,1,clock,deadline);
}
int pthread_rwlock_timedrdlock(pthread_rwlock_t *l,const struct timespec *deadline) {
    return rw_clocklock(l,0,CLOCK_REALTIME,deadline);
}
int pthread_rwlock_timedwrlock(pthread_rwlock_t *l,const struct timespec *deadline) {
    return rw_clocklock(l,1,CLOCK_REALTIME,deadline);
}
int pthread_rwlock_unlock(pthread_rwlock_t *l) {
    if(!l)return EINVAL;
    unsigned state=load(&l->readers);
    for(;;) {
        if(!state)return EPERM;
        unsigned next=state==UINT32_MAX?0:state-1;
        if(__atomic_compare_exchange_n(&l->readers,&state,next,0,
                                       __ATOMIC_RELEASE,__ATOMIC_RELAXED))break;
    }
    __atomic_add_fetch(&l->sequence,1,__ATOMIC_RELEASE);
    wake_shared(&l->sequence,UINT32_MAX,l->shared);return 0;
}

static int set_shared(int *field,int value) {
    if(!field || (unsigned)value>1)return EINVAL;
    *field=value;return 0;
}
static int get_shared(const int *field,int *value) {
    if(!field || !value)return EINVAL;
    *value=*field;return 0;
}
int pthread_mutexattr_setpshared(pthread_mutexattr_t *a,int v) {return set_shared(a?&a->shared:NULL,v);}
int pthread_mutexattr_getpshared(const pthread_mutexattr_t *a,int *v) {return get_shared(a?&a->shared:NULL,v);}
int pthread_condattr_setpshared(pthread_condattr_t *a,int v) {return set_shared(a?&a->shared:NULL,v);}
int pthread_condattr_getpshared(const pthread_condattr_t *a,int *v) {return get_shared(a?&a->shared:NULL,v);}
int pthread_rwlockattr_init(pthread_rwlockattr_t *a) {return set_shared(a?&a->shared:NULL,0);}
int pthread_rwlockattr_destroy(pthread_rwlockattr_t *a) {return a?0:EINVAL;}
int pthread_rwlockattr_setpshared(pthread_rwlockattr_t *a,int v) {return set_shared(a?&a->shared:NULL,v);}
int pthread_rwlockattr_getpshared(const pthread_rwlockattr_t *a,int *v) {return get_shared(a?&a->shared:NULL,v);}
int pthread_barrierattr_init(pthread_barrierattr_t *a) {return set_shared(a?&a->shared:NULL,0);}
int pthread_barrierattr_destroy(pthread_barrierattr_t *a) {return a?0:EINVAL;}
int pthread_barrierattr_setpshared(pthread_barrierattr_t *a,int v) {return set_shared(a?&a->shared:NULL,v);}
int pthread_barrierattr_getpshared(const pthread_barrierattr_t *a,int *v) {return get_shared(a?&a->shared:NULL,v);}
int pthread_barrier_init(pthread_barrier_t *b,const pthread_barrierattr_t *a,unsigned count) {
    if(!b || !count || (a && (unsigned)a->shared>1))return EINVAL;
    *b=(pthread_barrier_t){.count=count,.shared=a?a->shared:0};return 0;
}
int pthread_barrier_destroy(pthread_barrier_t *b) {return b && b->count?0:EINVAL;}
int pthread_barrier_wait(pthread_barrier_t *b) {
    if(!b || !b->count)return EINVAL;
    unsigned generation=load(&b->generation);
    unsigned arrival=__atomic_add_fetch(&b->arrived,1,__ATOMIC_ACQ_REL);
    if(arrival==b->count) {
        store(&b->arrived,0);
        __atomic_add_fetch(&b->generation,1,__ATOMIC_RELEASE);
        wake_shared(&b->generation,UINT32_MAX,b->shared);
        return PTHREAD_BARRIER_SERIAL_THREAD;
    }
    while(load(&b->generation)==generation)wait_shared(&b->generation,generation,b->shared);
    return 0;
}
int pthread_spin_init(pthread_spinlock_t *s,int shared) {
    if(!s || (unsigned)shared>1)return EINVAL;
    *s=(pthread_spinlock_t){.shared=shared};return 0;
}
int pthread_spin_destroy(pthread_spinlock_t *s) {return s?0:EINVAL;}
int pthread_spin_trylock(pthread_spinlock_t *s) {
    if(!s)return EINVAL;
    unsigned zero=0;
    return __atomic_compare_exchange_n(&s->state,&zero,1,0,__ATOMIC_ACQUIRE,__ATOMIC_RELAXED)?0:EBUSY;
}
int pthread_spin_lock(pthread_spinlock_t *s) {
    if(!s)return EINVAL;
    while(pthread_spin_trylock(s)==EBUSY)__asm__ volatile("pause" ::: "memory");
    return 0;
}
int pthread_spin_unlock(pthread_spinlock_t *s) {
    if(!s)return EINVAL;
    store(&s->state,0);return 0;
}
