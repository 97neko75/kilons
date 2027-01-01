#include <aio.h>
#include <fcntl.h>
#include <complex.h>
#include <inttypes.h>
#include <endian.h>
#include <assert.h>
#include <regex.h>
/* Guest regression for process-shared synchronization and user contexts. */
#include <pthread.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <ucontext.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <dirent.h>
#include <pwd.h>
#include <wchar.h>
#include <locale.h>
#include <time.h>
#include <pty.h>
#include <termios.h>
#define CHECK(x) do { if(!(x)){printf("sync24check: FAIL line %d errno %d\n",__LINE__,errno);return 1;} } while(0)
struct shared {
    pthread_mutex_t mutex,robust;
    pthread_cond_t cond;
    pthread_barrier_t barrier;
    pthread_rwlock_t rw;
    sem_t ready,done;
    int value;
};
static pthread_barrier_t local_barrier;
static void *barrier_worker(void *arg) {
    (void)arg;
    for(int i=0;i<20;i++)if(pthread_barrier_wait(&local_barrier)>0)return (void *)1;
    return NULL;
}
static ucontext_t main_context,child_context;
static int context_stage;
static void context_worker(void) {
    context_stage=1;
    if(swapcontext(&child_context,&main_context))_Exit(2);
    context_stage=2;
}
static volatile sig_atomic_t context_signal;
static void handler(int sig,siginfo_t *info,void *ptr) {
    (void)sig;(void)info;
    ucontext_t *u=ptr;
    context_signal=1;
    sigaddset(&u->uc_sigmask,SIGUSR2);
}
static int wait_child(pid_t pid) {
    int status=0;
    return waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0;
}
int main(void)
{
    const char *name="/sync24check";
    (void)shm_unlink(name);
    int fd=shm_open(name,O_RDWR|O_CREAT|O_EXCL,0600);
    CHECK(fd>=0 && !ftruncate(fd,4096));
    struct shared *s=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    CHECK(s!=MAP_FAILED);
    memset(s,0,sizeof *s);
    pthread_mutexattr_t ma;pthread_condattr_t ca;pthread_rwlockattr_t ra;pthread_barrierattr_t ba;
    CHECK(!pthread_mutexattr_init(&ma) && !pthread_mutexattr_setpshared(&ma,PTHREAD_PROCESS_SHARED));
    CHECK(!pthread_mutex_init(&s->mutex,&ma));
    CHECK(!pthread_mutexattr_setrobust(&ma,PTHREAD_MUTEX_ROBUST) && !pthread_mutex_init(&s->robust,&ma));
    CHECK(!pthread_condattr_init(&ca) && !pthread_condattr_setpshared(&ca,PTHREAD_PROCESS_SHARED));
    CHECK(!pthread_cond_init(&s->cond,&ca));
    CHECK(!pthread_rwlockattr_init(&ra) && !pthread_rwlockattr_setpshared(&ra,PTHREAD_PROCESS_SHARED));
    CHECK(!pthread_rwlock_init(&s->rw,&ra));
    CHECK(!pthread_barrierattr_init(&ba) && !pthread_barrierattr_setpshared(&ba,PTHREAD_PROCESS_SHARED));
    CHECK(!pthread_barrier_init(&s->barrier,&ba,2));
    CHECK(!sem_init(&s->ready,1,0) && !sem_init(&s->done,1,0));
    pid_t child=fork();
    CHECK(child>=0);
    if(!child) {
        /* Remap at a different virtual address to exercise shared futex keys. */
        if(munmap(s,4096))_Exit(3);
        struct shared *c=mmap((void *)0x37000000,4096,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_FIXED,fd,0);
        if(c==MAP_FAILED || c==s)_Exit(4);
        if(pthread_mutex_lock(&c->mutex))_Exit(5);
        c->value=1;
        if(pthread_cond_signal(&c->cond) || pthread_mutex_unlock(&c->mutex))_Exit(6);
        if(sem_wait(&c->ready))_Exit(7);
        if(pthread_rwlock_wrlock(&c->rw) || pthread_rwlock_unlock(&c->rw))_Exit(8);
        int b=pthread_barrier_wait(&c->barrier);
        if(b!=0 && b!=PTHREAD_BARRIER_SERIAL_THREAD)_Exit(9);
        if(pthread_mutex_lock(&c->robust))_Exit(10);
        if(sem_post(&c->done))_Exit(11);
        _Exit(0); /* kernel must recover the abandoned mutex */
    }
    CHECK(!pthread_mutex_lock(&s->mutex));
    while(!s->value)CHECK(!pthread_cond_wait(&s->cond,&s->mutex));
    CHECK(!pthread_mutex_unlock(&s->mutex));
    CHECK(!sem_post(&s->ready));
    int b=pthread_barrier_wait(&s->barrier);
    CHECK(b==0 || b==PTHREAD_BARRIER_SERIAL_THREAD);
    CHECK(!sem_wait(&s->done) && wait_child(child));
    CHECK(pthread_mutex_lock(&s->robust)==EOWNERDEAD);
    CHECK(!pthread_mutex_consistent(&s->robust) && !pthread_mutex_unlock(&s->robust));
    CHECK(!pthread_mutex_lock(&s->robust) && !pthread_mutex_unlock(&s->robust));
    CHECK(!pthread_mutex_destroy(&s->mutex) && !pthread_mutex_destroy(&s->robust));
    CHECK(!pthread_cond_destroy(&s->cond) && !pthread_rwlock_destroy(&s->rw));
    CHECK(!pthread_barrier_destroy(&s->barrier) && !sem_destroy(&s->ready) && !sem_destroy(&s->done));
    CHECK(!munmap(s,4096) && !close(fd) && !shm_unlink(name));
    (void)sem_unlink(name);
    sem_t *named=sem_open(name,O_CREAT|O_EXCL,0600,0);
    CHECK(named!=SEM_FAILED);
    CHECK(sem_open(name,O_CREAT|O_EXCL,0600,0)==SEM_FAILED && errno==EEXIST);
    child=fork();CHECK(child>=0);
    if(!child) {
        sem_t *other=sem_open(name,0);
        if(other==SEM_FAILED || sem_post(other) || sem_close(other))_Exit(12);
        _Exit(0);
    }
    CHECK(!sem_wait(named) && wait_child(child));
    CHECK(!sem_unlink(name) && sem_open(name,0)==SEM_FAILED && errno==ENOENT);
    CHECK(!sem_post(named) && !sem_wait(named) && !sem_close(named));
    pthread_t thread;
    CHECK(!pthread_barrier_init(&local_barrier,NULL,2));
    CHECK(!pthread_create(&thread,NULL,barrier_worker,NULL));
    CHECK(!barrier_worker(NULL));
    void *result=(void *)1;
    CHECK(!pthread_join(thread,&result) && !result && !pthread_barrier_destroy(&local_barrier));
    static unsigned char stack[32768] __attribute__((aligned(16)));
    CHECK(!getcontext(&child_context));
    child_context.uc_stack.ss_sp=stack;child_context.uc_stack.ss_size=sizeof stack;
    child_context.uc_link=&main_context;
    makecontext(&child_context,context_worker,0);
    CHECK(!swapcontext(&main_context,&child_context) && context_stage==1);
    CHECK(!swapcontext(&main_context,&child_context) && context_stage==2);
    struct sigaction sa={.sa_sigaction=handler,.sa_flags=SA_SIGINFO};
    CHECK(!sigemptyset(&sa.sa_mask) && !sigaction(SIGUSR1,&sa,NULL) && !raise(SIGUSR1));
    sigset_t mask;sigemptyset(&mask);
    CHECK(context_signal && !sigprocmask(SIG_SETMASK,NULL,&mask) && sigismember(&mask,SIGUSR2)==1);
    volatile double x=0.5,y=2.0;
    CHECK(fabs(sin(x)*sin(x)+cos(x)*cos(x)-1.0)<1e-14);
    CHECK(fabs(log(exp(x))-x)<1e-14 && pow(y,10.0)==1024.0);
    CHECK(fabs(atan2(y,y)-0.7853981633974483)<1e-14);
    double complex z=CMPLX(x,y);
    double complex w=csqrt(z);
    double complex squared=w*w;
    CHECK(fabs(creal(squared)-x)<1e-12 && fabs(cimag(squared)-y)<1e-12);
    CHECK(fabs(cabs(z)-hypot(x,y))<1e-12);
    char *end=NULL;
    CHECK(strtoimax("-123z",&end,10)==-123 && *end=='z');
    CHECK(wcstoumax(L"123!",NULL,10)==123);
    CHECK(be32toh(htobe32(0x12345678u))==0x12345678u);
    assert(imaxdiv(17,5).rem==2);
    char options[]="alpha=one,unknown=two,beta";
    char *cursor=options,*value=NULL;
    char *const names[]={"alpha","beta",NULL};
    CHECK(getsubopt(&cursor,names,&value)==0 && !strcmp(value,"one"));
    CHECK(getsubopt(&cursor,names,&value)==-1 && !strcmp(value,"unknown=two"));
    CHECK(getsubopt(&cursor,names,&value)==1 && !value && !*cursor);
    puts("sync24check: directory scan");
    struct dirent **entries=NULL;
    int count=scandir("/bin",&entries,NULL,alphasort);
    CHECK(count>1);
    for(int i=0;i<count;i++) {
        if(i)CHECK(strcmp(entries[i-1]->d_name,entries[i]->d_name)<=0);
    }
    for(int i=0;i<count;i++)free(entries[i]);
    free(entries);
    puts("sync24check: account lookup");
    struct passwd *root=getpwuid(getuid());
    CHECK(root && root->pw_name && *root->pw_name);
    regex_t re;regmatch_t match[2];
    CHECK(!regcomp(&re,"([a-z]+)[0-9]+",REG_EXTENDED));
    CHECK(!regexec(&re,"!abc123!",2,match,0) && match[0].rm_so==1 &&
          match[0].rm_eo==7 && match[1].rm_eo==4);
    CHECK(regexec(&re,"123",0,NULL,0)==REG_NOMATCH);
    regfree(&re);
    CHECK(regcomp(&re,"[",REG_EXTENDED)!=0);
    int f=open("/tmp/sync24-aio",O_RDWR|O_CREAT|O_TRUNC,0600);
    CHECK(f>=0);
    char src[]="asynchronous",dst[sizeof src]={0};
    struct aiocb wr={.aio_fildes=f,.aio_buf=src,.aio_nbytes=sizeof src};
    wr.aio_sigevent.sigev_notify=SIGEV_NONE;
    CHECK(!aio_write(&wr));
    const struct aiocb *waiting[]={&wr};
    while(aio_error(&wr)==EINPROGRESS)CHECK(!aio_suspend(waiting,1,NULL));
    CHECK(!aio_error(&wr) && aio_return(&wr)==(ssize_t)sizeof src);
    struct aiocb rd={.aio_fildes=f,.aio_buf=dst,.aio_nbytes=sizeof dst};
    rd.aio_sigevent.sigev_notify=SIGEV_NONE;
    CHECK(!aio_read(&rd));
    waiting[0]=&rd;
    while(aio_error(&rd)==EINPROGRESS)CHECK(!aio_suspend(waiting,1,NULL));
    CHECK(!aio_error(&rd) && aio_return(&rd)==(ssize_t)sizeof dst && !strcmp(src,dst));
    CHECK(!close(f) && !unlink("/tmp/sync24-aio"));
    wchar_t *wend=NULL;
    CHECK(wcstod(L"  -12.5x",&wend)==-12.5 && *wend==L'x');
    CHECK(wcstof(L"2.5!",&wend)==2.5f && *wend==L'!');
    CHECK(wcstold(L"3.5!",&wend)==3.5L && *wend==L'!');
    CHECK(difftime((time_t)5,(time_t)9)==-4.0);
    locale_t loc=newlocale(LC_ALL_MASK,"C",NULL);
    CHECK(loc!=NULL);
    struct tm date={.tm_year=124,.tm_mon=0,.tm_mday=2};
    char formatted[32];
    CHECK(strftime_l(formatted,sizeof formatted,"%Y-%m-%d",&date,loc)>0 &&
          !strcmp(formatted,"2024-01-02"));
    freelocale(loc);
    CHECK(strsignal(SIGUSR1) && *strsignal(SIGUSR1));
    CHECK(!pthread_kill(pthread_self(),0));
    char pattern[]="/tmp/sync24-XXXXXX";
    int tmp=mkostemp(pattern,O_CLOEXEC);
    CHECK(tmp>=0 && (fcntl(tmp,F_GETFD)&FD_CLOEXEC));
    CHECK(!close(tmp) && !unlink(pattern));
    int master,slave;
    struct winsize size={.ws_row=24,.ws_col=80},readback={0};
    CHECK(!openpty(&master,&slave,NULL,NULL,&size));
    char ptyname[64];
    CHECK(!ptsname_r(master,ptyname,sizeof ptyname) && !strncmp(ptyname,"/dev/pts/",9));
    CHECK(ptsname_r(master,ptyname,1)==ERANGE && ptsname_r(-1,ptyname,sizeof ptyname)==EBADF);
    CHECK(!tcgetwinsize(slave,&readback) && readback.ws_col==80);
    size.ws_col=100;
    CHECK(!tcsetwinsize(slave,&size));
    CHECK(!tcgetwinsize(slave,&readback) && readback.ws_col==100);
    CHECK(!close(master) && !close(slave));
    puts("sync24check: PASS");
    return 0;
}
