#ifndef KILONS_THREADS_H
#define KILONS_THREADS_H
#include <pthread.h>
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef pthread_t thrd_t;
typedef pthread_mutex_t mtx_t;
typedef pthread_cond_t cnd_t;
typedef pthread_once_t once_flag;
typedef pthread_key_t tss_t;
typedef int (*thrd_start_t)(void *);
typedef void (*tss_dtor_t)(void *);
#define ONCE_FLAG_INIT PTHREAD_ONCE_INIT
#define TSS_DTOR_ITERATIONS PTHREAD_DESTRUCTOR_ITERATIONS
enum { thrd_success=0, thrd_busy=1, thrd_error=2, thrd_nomem=3, thrd_timedout=4 };
enum { mtx_plain=1, mtx_recursive=2, mtx_timed=4 };
int thrd_create(thrd_t *,thrd_start_t,void *);
int thrd_equal(thrd_t,thrd_t);
thrd_t thrd_current(void);
int thrd_sleep(const struct timespec *,struct timespec *);
void thrd_yield(void);
__attribute__((noreturn)) void thrd_exit(int);
int thrd_join(thrd_t,int *);
int thrd_detach(thrd_t);
int mtx_init(mtx_t *,int);
void mtx_destroy(mtx_t *);
int mtx_lock(mtx_t *);
int mtx_trylock(mtx_t *);
int mtx_timedlock(mtx_t *,const struct timespec *);
int mtx_unlock(mtx_t *);
int cnd_init(cnd_t *);
void cnd_destroy(cnd_t *);
int cnd_wait(cnd_t *,mtx_t *);
int cnd_timedwait(cnd_t *,mtx_t *,const struct timespec *);
int cnd_signal(cnd_t *);
int cnd_broadcast(cnd_t *);
void call_once(once_flag *,void (*)(void));
int tss_create(tss_t *,tss_dtor_t);
void tss_delete(tss_t);
void *tss_get(tss_t);
int tss_set(tss_t,void *);
#ifdef __cplusplus
}
#endif
#endif
