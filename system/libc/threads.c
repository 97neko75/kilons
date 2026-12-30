#include <threads.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <sched.h>
#include <unistd.h>

static int status(int error)
{
    if(!error)return thrd_success;
    if(error==ENOMEM || error==EAGAIN)return thrd_nomem;
    if(error==ETIMEDOUT)return thrd_timedout;
    if(error==EBUSY)return thrd_busy;
    return thrd_error;
}
struct start { thrd_start_t fn; void *arg; };
static void *start_thread(void *p)
{
    struct start start=*(struct start *)p;
    free(p);
    return (void *)(intptr_t)start.fn(start.arg);
}
int thrd_create(thrd_t *thread,thrd_start_t fn,void *arg)
{
    if(!thread || !fn)return thrd_error;
    struct start *start=malloc(sizeof *start);
    if(!start)return thrd_nomem;
    *start=(struct start){fn,arg};
    int rc=pthread_create(thread,NULL,start_thread,start);
    if(rc)free(start);
    return status(rc);
}
int thrd_equal(thrd_t a,thrd_t b) {return pthread_equal(a,b);}
thrd_t thrd_current(void) {return pthread_self();}
int thrd_sleep(const struct timespec *duration,struct timespec *remaining)
{
    if(!nanosleep(duration,remaining))return 0;
    return errno==EINTR?-1:-2;
}
void thrd_yield(void) {(void)sched_yield();}
void thrd_exit(int result) {pthread_exit((void *)(intptr_t)result);}
int thrd_join(thrd_t thread,int *result)
{
    void *value;
    int rc=pthread_join(thread,&value);
    if(!rc && result)*result=(int)(intptr_t)value;
    return status(rc);
}
int thrd_detach(thrd_t thread) {return status(pthread_detach(thread));}
int mtx_init(mtx_t *mutex,int type)
{
    if(type!=mtx_plain && type!=mtx_timed && type!=mtx_recursive &&
       type!=(mtx_plain|mtx_recursive) &&
       type!=(mtx_timed|mtx_recursive))return thrd_error;
    pthread_mutexattr_t attr;
    if(pthread_mutexattr_init(&attr))return thrd_error;
    if(type&mtx_recursive) {
        if(pthread_mutexattr_settype(&attr,PTHREAD_MUTEX_RECURSIVE))return thrd_error;
    }
    int rc=pthread_mutex_init(mutex,&attr);
    pthread_mutexattr_destroy(&attr);
    return status(rc);
}
void mtx_destroy(mtx_t *m) {(void)pthread_mutex_destroy(m);}
int mtx_lock(mtx_t *m) {return status(pthread_mutex_lock(m));}
int mtx_trylock(mtx_t *m) {return status(pthread_mutex_trylock(m));}
int mtx_timedlock(mtx_t *m,const struct timespec *t) {return status(pthread_mutex_timedlock(m,t));}
int mtx_unlock(mtx_t *m) {return status(pthread_mutex_unlock(m));}
int cnd_init(cnd_t *c) {return status(pthread_cond_init(c,NULL));}
void cnd_destroy(cnd_t *c) {(void)pthread_cond_destroy(c);}
int cnd_wait(cnd_t *c,mtx_t *m) {return status(pthread_cond_wait(c,m));}
int cnd_timedwait(cnd_t *c,mtx_t *m,const struct timespec *t) {
    return status(pthread_cond_timedwait(c,m,t));
}
int cnd_signal(cnd_t *c) {return status(pthread_cond_signal(c));}
int cnd_broadcast(cnd_t *c) {return status(pthread_cond_broadcast(c));}
void call_once(once_flag *flag,void (*fn)(void)) {(void)pthread_once(flag,fn);}
int tss_create(tss_t *key,tss_dtor_t destructor) {return status(pthread_key_create(key,destructor));}
void tss_delete(tss_t key) {(void)pthread_key_delete(key);}
void *tss_get(tss_t key) {return pthread_getspecific(key);}
int tss_set(tss_t key,void *value) {return status(pthread_setspecific(key,value));}
