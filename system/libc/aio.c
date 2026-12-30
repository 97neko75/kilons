/* Thread-backed POSIX asynchronous I/O. Requests retain their control block
 * until aio_return. The worker does no I/O while holding the registry lock. */
#include <aio.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

enum operation { READ_OP,WRITE_OP,SYNC_OP,DSYNC_OP };
enum state { QUEUED,RUNNING,CANCEL_PENDING,DONE };
struct batch {
    unsigned remaining,refs;
    struct sigevent event;
};
struct request {
    struct aiocb *cb;
    struct request *next;
    struct batch *batch;
    enum operation op;
    enum state state;
    int error,fd;
    ssize_t result;
};
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed=PTHREAD_COND_INITIALIZER;
static struct request *requests;
static pid_t owner_pid;
static void lock(void) { (void)pthread_mutex_lock(&mutex); }
static void unlock(void) { (void)pthread_mutex_unlock(&mutex); }
static struct request *find(const struct aiocb *cb) {
    for(struct request *r=requests;r;r=r->next)if(r->cb==cb)return r;
    return NULL;
}
static void fork_prepare(void) {lock();}
static void fork_parent(void) {unlock();}
static void fork_child(void) {
    for(struct request *r=requests;r;r=r->next)if(r->fd>=0)(void)close(r->fd);
    requests=NULL;owner_pid=getpid();unlock();
}
static pthread_once_t init_once=PTHREAD_ONCE_INIT;
static int init_error;
static void init_fork(void) {init_error=pthread_atfork(fork_prepare,fork_parent,fork_child);}
static int valid_event(const struct sigevent *e) {
    return !e || e->sigev_notify==SIGEV_NONE ||
        (e->sigev_notify==SIGEV_SIGNAL && e->sigev_signo>0) ||
        (e->sigev_notify==SIGEV_THREAD && e->sigev_notify_function);
}
struct notification { void (*fn)(sigval_t);sigval_t value; };
static void *notify_thread(void *arg) {
    struct notification n=*(struct notification *)arg;
    free(arg);n.fn(n.value);return NULL;
}
static void notify(const struct sigevent *e) {
    if(e->sigev_notify==SIGEV_SIGNAL) {
        (void)sigqueue(getpid(),e->sigev_signo,e->sigev_value);
    } else if(e->sigev_notify==SIGEV_THREAD && e->sigev_notify_function) {
        struct notification *n=malloc(sizeof *n);
        if(!n)return;
        n->fn=e->sigev_notify_function;n->value=e->sigev_value;
        pthread_t thread;
        if(pthread_create(&thread,e->sigev_notify_attributes,notify_thread,n))free(n);
        else (void)pthread_detach(thread);
    }
}
/* Called under the lock. The last completion owns the notification. */
static int batch_finish(struct batch *b,struct sigevent *event) {
    if(!b)return 0;
    int send=0;
    if(--b->remaining==0){*event=b->event;send=1;}
    if(--b->refs==0)free(b);
    return send;
}
static void *worker(void *arg) {
    struct request *r=arg;
    lock();
    int canceled=r->state==CANCEL_PENDING;
    if(!canceled)r->state=RUNNING;
    struct aiocb *cb=r->cb;
    int fd=r->fd;off_t offset=cb->aio_offset;
    void *buf=(void *)cb->aio_buf;size_t size=cb->aio_nbytes;
    enum operation op=r->op;
    unlock();
    ssize_t result;
    if(canceled){result=-1;errno=ECANCELED;}
    else if(op==READ_OP)result=pread(fd,buf,size,offset);
    else if(op==WRITE_OP)result=pwrite(fd,buf,size,offset);
    else if(op==SYNC_OP)result=fsync(fd);
    else result=fdatasync(fd);
    int error=result<0?errno:0;
    lock();
    (void)close(fd);
    r->fd=-1;r->result=result;r->error=error;r->state=DONE;
    struct sigevent event=cb->aio_sigevent,batch_event={0};
    int batch_notify=batch_finish(r->batch,&batch_event);
    (void)pthread_cond_broadcast(&changed);
    unlock();
    notify(&event);
    if(batch_notify)notify(&batch_event);
    return NULL;
}
static int submit(struct aiocb *cb,enum operation op,struct batch *batch) {
    if(!cb || !valid_event(&cb->aio_sigevent) || cb->aio_reqprio!=0) {
        errno=EINVAL;return -1;
    }
    int init=pthread_once(&init_once,init_fork);
    if(init || init_error){errno=init?init:init_error;return -1;}
    struct request *r=calloc(1,sizeof *r);
    if(!r){errno=ENOMEM;return -1;}
    r->cb=cb;r->op=op;r->batch=batch;
    lock();
    r->fd=dup(cb->aio_fildes);
    if(r->fd<0){unlock();free(r);return -1;}
    /* After fork only the calling thread remains. Drop inherited requests. */
    pid_t pid=getpid();
    if(owner_pid && owner_pid!=pid)requests=NULL;
    owner_pid=pid;
    if(find(cb)){unlock();close(r->fd);free(r);errno=EINVAL;return -1;}
    r->next=requests;requests=r;
    if(batch)batch->refs++;
    pthread_t tid;
    int error=pthread_create(&tid,NULL,worker,r);
    if(error) {
        requests=r->next;
        if(batch)batch->refs--;
        unlock();close(r->fd);free(r);errno=error;return -1;
    }
    (void)pthread_detach(tid);
    unlock();return 0;
}
int aio_read(struct aiocb *cb) {return submit(cb,READ_OP,NULL);}
int aio_write(struct aiocb *cb) {return submit(cb,WRITE_OP,NULL);}
int aio_fsync(int op,struct aiocb *cb) {
    if(op!=O_SYNC && op!=O_DSYNC){errno=EINVAL;return -1;}
    return submit(cb,op==O_SYNC?SYNC_OP:DSYNC_OP,NULL);
}
int aio_error(const struct aiocb *cb) {
    lock();struct request *r=find(cb);
    int error=!r?EINVAL:r->state==DONE?r->error:EINPROGRESS;
    unlock();return error;
}
ssize_t aio_return(struct aiocb *cb) {
    lock();struct request **p=&requests;
    while(*p && (*p)->cb!=cb)p=&(*p)->next;
    if(!*p || (*p)->state!=DONE){unlock();errno=EINVAL;return -1;}
    struct request *r=*p;*p=r->next;
    ssize_t result=r->result;int error=r->error;
    unlock();free(r);
    if(error)errno=error;
    return result;
}
int aio_cancel(int fd,struct aiocb *cb) {
    int canceled=0,running=0,matched=0;
    lock();
    if(cb && cb->aio_fildes!=fd){unlock();errno=EINVAL;return -1;}
    for(struct request *r=requests;r;r=r->next) {
        if(r->cb->aio_fildes!=fd || (cb && cb!=r->cb))continue;
        matched=1;
        if(r->state==RUNNING)running=1;
        /* The worker retains the node until it publishes completion. */
        if(r->state==QUEUED){canceled=1;r->state=CANCEL_PENDING;}
        else if(r->state==CANCEL_PENDING)canceled=1;
    }
    unlock();
    (void)matched;
    return running?AIO_NOTCANCELED:canceled?AIO_CANCELED:AIO_ALLDONE;
}
static int finished(const struct aiocb *const list[],int n) {
    for(int i=0;i<n;i++)if(list[i]) {
        struct request *r=find(list[i]);
        if(r && r->state==DONE)return 1;
    }
    return 0;
}
int aio_suspend(const struct aiocb *const list[],int n,const struct timespec *timeout) {
    if(!list || n<1 || (timeout && (timeout->tv_sec<0 || timeout->tv_nsec<0 ||
       timeout->tv_nsec>=1000000000L))){errno=EINVAL;return -1;}
    struct timespec deadline;
    if(timeout) {
        if(clock_gettime(CLOCK_REALTIME,&deadline))return -1;
        if(timeout->tv_sec>__LONG_MAX__-deadline.tv_sec-1){errno=EOVERFLOW;return -1;}
        deadline.tv_sec+=timeout->tv_sec;deadline.tv_nsec+=timeout->tv_nsec;
        if(deadline.tv_nsec>=1000000000L){deadline.tv_sec++;deadline.tv_nsec-=1000000000L;}
    }
    lock();
    int any=0;
    for(int i=0;i<n;i++)if(list[i] && find(list[i]))any=1;
    if(!any){unlock();return 0;}
    while(!finished(list,n)) {
        int e=timeout?pthread_cond_timedwait(&changed,&mutex,&deadline):pthread_cond_wait(&changed,&mutex);
        if(e){unlock();errno=e==ETIMEDOUT?EAGAIN:e;return -1;}
    }
    unlock();return 0;
}
int lio_listio(int mode,struct aiocb *const list[],int n,struct sigevent *event) {
    if(!list || n<0 || (mode!=LIO_WAIT && mode!=LIO_NOWAIT) ||
       (mode==LIO_NOWAIT && !valid_event(event))){errno=EINVAL;return -1;}
    unsigned count=0;
    for(int i=0;i<n;i++)if(list[i] && list[i]->aio_lio_opcode!=LIO_NOP)count++;
    struct batch *b=NULL;
    if(mode==LIO_NOWAIT && count) {
        b=calloc(1,sizeof *b);if(!b){errno=EAGAIN;return -1;}
        b->remaining=count;b->refs=1;if(event)b->event=*event;
    }
    int failed=0;
    for(int i=0;i<n;i++)if(list[i] && list[i]->aio_lio_opcode!=LIO_NOP) {
        int op=list[i]->aio_lio_opcode;
        if((op!=LIO_READ && op!=LIO_WRITE) ||
           submit(list[i],op==LIO_READ?READ_OP:WRITE_OP,b)) {
            failed=1;
            if(b) {
                struct sigevent e={0};
                lock();int last=--b->remaining==0;if(last)e=b->event;unlock();
                if(last)notify(&e);
            }
        }
    }
    if(b){lock();if(--b->refs==0)free(b);unlock();}
    if(mode==LIO_WAIT) {
        for(;;) {
            int pending=0;
            for(int i=0;i<n;i++)if(list[i] && list[i]->aio_lio_opcode!=LIO_NOP &&
                aio_error(list[i])==EINPROGRESS)pending=1;
            if(!pending)break;
            (void)aio_suspend((const struct aiocb *const *)list,n,NULL);
        }
    }
    if(failed){errno=EIO;return -1;}
    return 0;
}
