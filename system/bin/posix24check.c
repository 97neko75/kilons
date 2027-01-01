#include <unistd.h>
#include <pthread.h>
#include <sys/wait.h>
#define CHECK_STRING_INNER(x) #x
#define CHECK_STRING(x) CHECK_STRING_INNER(x)
#define CHECK(x) do { if(!(x)) { static const char msg[]="posix24check: FAIL line " CHECK_STRING(__LINE__) "\n"; write(2,msg,sizeof msg-1); return 1; } } while(0)
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdint.h>
#include <semaphore.h>
#include <threads.h>
#include <signal.h>
#include <time.h>
#include <uchar.h>
#include <locale.h>
#include <dirent.h>
#include <fcntl.h>
#include <devctl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <libintl.h>

static int order;
static void prepare1(void){order=order*10+1;}
static void prepare2(void){order=order*10+2;}
static void parent1(void){order=order*10+3;}
static void parent2(void){order=order*10+4;}
static void child1(void){order=order*10+5;}
static void child2(void){order=order*10+6;}
static pthread_rwlock_t test_lock=PTHREAD_RWLOCK_INITIALIZER;
static pthread_mutex_t test_mutex=PTHREAD_MUTEX_INITIALIZER;
static sem_t test_sem;
static once_flag once=ONCE_FLAG_INIT;
static int once_count;
static void quick_callback(void) {_exit(42);}
static void initialize(void) {once_count++;}
static int compare_ints(const void *a,const void *b,void *direction)
{
    int x=*(const int *)a,y=*(const int *)b;
    return ((x>y)-(x<y))* *(const int *)direction;
}
static int c_thread(void *arg)
{
    tss_t *key=arg;
    call_once(&once,initialize);
    if(tss_set(*key,arg) || tss_get(*key)!=arg)return 1;
    return 42;
}
static struct timespec after(clockid_t clock,long ns) {
    struct timespec t={0,0};
    (void)clock_gettime(clock,&t);
    t.tv_nsec+=ns;
    t.tv_sec+=t.tv_nsec/1000000000L;
    t.tv_nsec%=1000000000L;
    return t;
}
static void *timed_mutex(void *unused) {
    (void)unused;
    struct timespec deadline=after(CLOCK_REALTIME,30000000L);
    int rc=pthread_mutex_timedlock(&test_mutex,&deadline);
    if(!rc)pthread_mutex_unlock(&test_mutex);
    return (void *)(long)rc;
}
static void *timed_reader(void *unused) {
    (void)unused;
    struct timespec deadline=after(CLOCK_MONOTONIC,30000000L);
    int rc=pthread_rwlock_clockrdlock(&test_lock,CLOCK_MONOTONIC,&deadline);
    if(!rc)pthread_rwlock_unlock(&test_lock);
    return (void *)(long)rc;
}
static void *timed_sem(void *unused) {
    (void)unused;
    struct timespec deadline=after(CLOCK_MONOTONIC,30000000L);
    int rc=sem_clockwait(&test_sem,CLOCK_MONOTONIC,&deadline);
    return (void *)(long)(rc<0?errno:0);
}
int main(void)
{
    struct timespec stamp,resolution;
    CHECK(timespec_get(&stamp,TIME_UTC)==TIME_UTC &&
          stamp.tv_nsec>=0 && stamp.tv_nsec<1000000000L);
    CHECK(timespec_getres(&resolution,TIME_UTC)==TIME_UTC &&
          resolution.tv_sec>=0 && resolution.tv_nsec>=0);
    CHECK(!timespec_get(&stamp,0) && !timespec_getres(&resolution,0));
    CHECK(timespec_getres(NULL,TIME_UTC)==TIME_UTC);
    uid_t ru,eu,su;
    gid_t rg,eg,sg;
    CHECK(!getresuid(&ru,&eu,&su) && ru==getuid() && eu==geteuid());
    CHECK(!getresgid(&rg,&eg,&sg) && rg==getgid() && eg==getegid());
    CHECK(!setresuid((uid_t)-1,(uid_t)-1,(uid_t)-1));
    CHECK(!setresgid((gid_t)-1,(gid_t)-1,(gid_t)-1));
    CHECK(getresuid(NULL,&eu,&su)==-1 && errno==EFAULT);
    CHECK(setresuid((uid_t)-1,(uid_t)-1,1234567)==-1 && errno==EPERM);
    unsigned char entropy[257];
    CHECK(getentropy(entropy,257)==-1 && errno==EIO);
    int random_result=getentropy(entropy,32);
    CHECK(!random_result || (random_result==-1 && (errno==ENOTSUP || errno==EIO)));
    CHECK(posix_close(-1,1)==-1 && errno==EINVAL);
    struct winsize window;
    errno=123;
    CHECK(posix_devctl(-1,TIOCGWINSZ,&window,sizeof window,NULL)==EBADF && errno==123);
    int device_info=-1;
    CHECK(posix_devctl(0,TIOCGWINSZ,&window,1,&device_info)==EINVAL);
    CHECK(!posix_devctl(0,TIOCGWINSZ,&window,sizeof window,&device_info) &&
          device_info==0 && window.ws_row && window.ws_col && errno==123);
    int directory=open("/bin",O_RDONLY|O_DIRECTORY);
    CHECK(directory>=0);
    _Alignas(8) unsigned char dents[1024];
    ssize_t count=posix_getdents(directory,dents,sizeof dents,DT_FORCE_TYPE);
    CHECK(count>0);
    for(size_t at=0;at<(size_t)count;) {
        struct posix_dent *d=(struct posix_dent *)(void *)(dents+at);
        CHECK(d->d_reclen && d->d_reclen<=(size_t)count-at && d->d_type!=DT_UNKNOWN && d->d_name[0]);
        at+=d->d_reclen;
    }
    CHECK(posix_getdents(directory,dents,sizeof dents,2)==-1 && errno==EINVAL);
    CHECK(!posix_close(directory,0));
    locale_t utf=newlocale(LC_CTYPE_MASK,"C.UTF-8",(locale_t)0);
    CHECK(utf && !strcmp(getlocalename_l(LC_CTYPE,utf),"C.UTF-8") &&
          !strcmp(getlocalename_l(LC_NUMERIC,utf),"C"));
    locale_t old=uselocale(utf);
    CHECK(old);
    mbstate_t state={0};
    char16_t unit;
    CHECK(mbrtoc16(&unit,"\xf0\x9f",2,&state)==(size_t)-2);
    CHECK(mbrtoc16(&unit,"\x98\x80",2,&state)==2 && unit==0xd83d);
    CHECK(mbrtoc16(&unit,"",0,&state)==(size_t)-3 && unit==0xde00);
    char bytes[8];
    CHECK(!c16rtomb(bytes,0xd83d,&state));
    CHECK(c16rtomb(bytes,0xde00,&state)==4 && !memcmp(bytes,"\xf0\x9f\x98\x80",4));
    char32_t scalar;
    CHECK(mbrtoc32(&scalar,bytes,4,&state)==4 && scalar==0x1f600);
    CHECK(c32rtomb(bytes,scalar,&state)==4);
    CHECK(c32rtomb(bytes,0xd800,&state)==(size_t)-1 && errno==EILSEQ);
    CHECK(uselocale(old)==utf);
    freelocale(utf);
    char d[5]={'X','X','X','X','X'};
    CHECK(strlcpy(d,"abcdef",0)==6 && d[0]=='X');
    CHECK(strlcpy(d,"abcdef",sizeof d)==6 && !strcmp(d,"abcd"));
    CHECK(strlcat(d,"xyz",sizeof d)==7 && !strcmp(d,"abcd"));
    char unterminated[3]={'a','b','c'};
    CHECK(strlcat(unterminated,"de",3)==5 && unterminated[2]=='c');
    CHECK(strlcpy(d,"a",sizeof d)==1);
    CHECK(strlcat(d,"bc",sizeof d)==3 && !strcmp(d,"abc"));
    char copy[5]={0};
    CHECK(memccpy(copy,"abcd",'c',4)==copy+3 && !memcmp(copy,"abc",3));
    CHECK(!memccpy(copy,"abcd",'z',4));
    const char hay[]={'a',0,'b',0,'c'}, needle[]={0,'b'};
    CHECK(memmem(hay,sizeof hay,needle,sizeof needle)==hay+1);
    CHECK(memmem(hay,sizeof hay,needle,0)==hay);
    CHECK(!memmem(hay,1,needle,sizeof needle));
    wchar_t w[4];
    CHECK(wcslcpy(w,L"abcd",4)==4 && !wcscmp(w,L"abc"));
    CHECK(wcslcat(w,L"xy",4)==5 && !wcscmp(w,L"abc"));
    CHECK(wcslcpy(w,L"a",4)==1 && wcslcat(w,L"b",4)==2 && !wcscmp(w,L"ab"));
    unsigned char *p=malloc(16);
    CHECK(p);p[0]=42;errno=0;
    CHECK(!reallocarray(p,SIZE_MAX,2) && errno==ENOMEM && p[0]==42);
    void *q=reallocarray(p,8,4);CHECK(q);free(q);
    void *aligned=NULL;
    CHECK(posix_memalign(&aligned,3,16)==EINVAL && !aligned);
    CHECK(!posix_memalign(&aligned,4096,37) && !((uintptr_t)aligned&4095));
    memset(aligned,0x5a,37);
    void *grown=realloc(aligned,8192);
    CHECK(grown && ((unsigned char *)grown)[36]==0x5a);
    free(grown);
    aligned=aligned_alloc(64,128);
    CHECK(aligned && !((uintptr_t)aligned&63));free(aligned);
    CHECK(!aligned_alloc(64,65) && errno==EINVAL);
    int numbers[]={3,1,4,2},descending=-1;
    qsort_r(numbers,4,sizeof numbers[0],compare_ints,&descending);
    CHECK(numbers[0]==4 && numbers[1]==3 && numbers[2]==2 && numbers[3]==1);
    char signal_name[SIG2STR_MAX];
    int sig=0;
    CHECK(!sig2str(SIGTERM,signal_name) && !strcmp(signal_name,"TERM"));
    CHECK(!str2sig(signal_name,&sig) && sig==SIGTERM);
    CHECK(!str2sig("2",&sig) && sig==SIGINT && str2sig("INVALID",&sig)<0);
    pthread_condattr_t attr;
    pthread_cond_t cond;
    pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
    CHECK(!pthread_condattr_init(&attr));
    CHECK(!pthread_condattr_setclock(&attr,CLOCK_MONOTONIC));
    clockid_t selected=-1;
    CHECK(!pthread_condattr_getclock(&attr,&selected) && selected==CLOCK_MONOTONIC);
    CHECK(!pthread_cond_init(&cond,&attr) && !pthread_condattr_destroy(&attr));
    CHECK(!pthread_mutex_lock(&mutex));
    struct timespec deadline=after(CLOCK_MONOTONIC,30000000L);
    CHECK(pthread_cond_timedwait(&cond,&mutex,&deadline)==ETIMEDOUT);
    deadline=(struct timespec){0,1000000000L};
    CHECK(pthread_cond_clockwait(&cond,&mutex,CLOCK_MONOTONIC,&deadline)==EINVAL);
    deadline=(struct timespec){0,0};
    CHECK(pthread_cond_clockwait(&cond,&mutex,CLOCK_REALTIME,&deadline)==ETIMEDOUT);
    CHECK(!pthread_mutex_unlock(&mutex) && !pthread_cond_destroy(&cond));
    CHECK(!pthread_rwlock_wrlock(&test_lock));
    pthread_t reader;
    CHECK(!pthread_create(&reader,NULL,timed_reader,NULL));
    void *reader_result=NULL;
    CHECK(!pthread_join(reader,&reader_result) && (long)reader_result==ETIMEDOUT);
    CHECK(!pthread_rwlock_unlock(&test_lock));
    deadline=(struct timespec){0,0};
    CHECK(!pthread_rwlock_timedrdlock(&test_lock,&deadline));
    CHECK(!pthread_rwlock_unlock(&test_lock) && !pthread_rwlock_destroy(&test_lock));
    CHECK(!pthread_mutex_lock(&test_mutex));
    CHECK(!pthread_create(&reader,NULL,timed_mutex,NULL));
    reader_result=NULL;
    CHECK(!pthread_join(reader,&reader_result) && (long)reader_result==ETIMEDOUT);
    CHECK(!pthread_mutex_unlock(&test_mutex));
    deadline=(struct timespec){0,0};
    CHECK(!pthread_mutex_clocklock(&test_mutex,CLOCK_MONOTONIC,&deadline));
    CHECK(!pthread_mutex_unlock(&test_mutex) && !pthread_mutex_destroy(&test_mutex));
    CHECK(!sem_init(&test_sem,0,1) && !sem_wait(&test_sem));
    CHECK(sem_trywait(&test_sem)==-1 && errno==EAGAIN);
    CHECK(!pthread_create(&reader,NULL,timed_sem,NULL));
    reader_result=NULL;
    CHECK(!pthread_join(reader,&reader_result) && (long)reader_result==ETIMEDOUT);
    deadline=(struct timespec){0,0};
    CHECK(sem_timedwait(&test_sem,&deadline)==-1 && errno==ETIMEDOUT);
    CHECK(!sem_post(&test_sem));
    int sem_value=0;
    CHECK(!sem_getvalue(&test_sem,&sem_value) && sem_value==1);
    CHECK(!sem_trywait(&test_sem) && !sem_destroy(&test_sem));
    /* A shared semaphore must use the backing object as its futex key.
     * The child inherits the mapping at a potentially different address. */
    sem_t *shared=mmap(NULL,sizeof *shared,PROT_READ|PROT_WRITE,
                       MAP_SHARED|MAP_ANONYMOUS,-1,0);
    CHECK(shared!=MAP_FAILED);
    CHECK(!sem_init(shared,1,0));
    pid_t shared_child=fork();
    CHECK(shared_child>=0);
    if(!shared_child)_exit(sem_post(shared) ? 1 : 0);
    deadline=after(CLOCK_REALTIME,2000000000L);
    CHECK(!sem_timedwait(shared,&deadline));
    int shared_status=0;
    CHECK(waitpid(shared_child,&shared_status,0)==shared_child &&
          WIFEXITED(shared_status) && !WEXITSTATUS(shared_status));
    CHECK(!sem_destroy(shared) && !munmap(shared,sizeof *shared));
    /* Named objects survive unlink until the final open handle is closed. */
    const char *semname="/kilons-posix24-check";
    (void)sem_unlink(semname);
    sem_t *named=sem_open(semname,O_CREAT|O_EXCL,0600,0);
    CHECK(named!=SEM_FAILED);
    errno=0;
    CHECK(sem_open(semname,O_CREAT|O_EXCL,0600,0)==SEM_FAILED && errno==EEXIST);
    sem_t *again=sem_open(semname,0);
    CHECK(again!=SEM_FAILED);
    CHECK(!sem_unlink(semname));
    errno=0;
    CHECK(sem_open(semname,0)==SEM_FAILED && errno==ENOENT);
    CHECK(!sem_post(named));
    deadline=after(CLOCK_REALTIME,2000000000L);
    CHECK(!sem_timedwait(again,&deadline));
    CHECK(!sem_close(named) && !sem_close(again));
    /* Explicit gettext locales must preserve the calling thread's locale. */
    locale_t c_locale=newlocale(LC_ALL_MASK,"C",(locale_t)0);
    CHECK(c_locale);
    locale_t current=uselocale((locale_t)0);
    CHECK(!strcmp(dgettext_l("kilons-missing-domain","one",c_locale),"one"));
    CHECK(!strcmp(dngettext_l("kilons-missing-domain","one","many",2,c_locale),"many"));
    CHECK(!strcmp(ngettext_l("one","many",1,c_locale),"one"));
    CHECK(uselocale((locale_t)0)==current);
    freelocale(c_locale);
    tss_t key;
    thrd_t thread;
    int result=0;
    mtx_t c_mutex;
    cnd_t c_cond;
    CHECK(mtx_init(&c_mutex,mtx_timed|mtx_recursive)==thrd_success);
    CHECK(mtx_lock(&c_mutex)==thrd_success && mtx_trylock(&c_mutex)==thrd_success);
    CHECK(mtx_unlock(&c_mutex)==thrd_success && mtx_unlock(&c_mutex)==thrd_success);
    CHECK(cnd_init(&c_cond)==thrd_success);
    CHECK(mtx_lock(&c_mutex)==thrd_success);
    deadline=(struct timespec){0,0};
    CHECK(cnd_timedwait(&c_cond,&c_mutex,&deadline)==thrd_timedout);
    CHECK(mtx_unlock(&c_mutex)==thrd_success);
    cnd_destroy(&c_cond);mtx_destroy(&c_mutex);
    CHECK(tss_create(&key,NULL)==thrd_success);
    CHECK(thrd_create(&thread,c_thread,&key)==thrd_success);
    CHECK(thrd_join(thread,&result)==thrd_success && result==42);
    call_once(&once,initialize);
    CHECK(once_count==1 && !tss_get(key));
    tss_delete(key);
    CHECK(!pthread_atfork(prepare1,parent1,child1));
    CHECK(!pthread_atfork(prepare2,parent2,child2));
    pid_t child=fork();
    CHECK(child>=0);
    if(!child)_exit(order==2156?0:1);
    int status;
    CHECK(order==2134 && waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status));
    child=_Fork();
    CHECK(child>=0);
    if(!child) {
        if(at_quick_exit(quick_callback))_exit(1);
        quick_exit(1);
    }
    CHECK(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==42);
    child=_Fork();
    CHECK(child>=0);
    if(!child)_exit(order==2134?0:1);
    CHECK(order==2134 && waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status));
    static const char ok[]="posix24check: PASS\n";
    write(1,ok,sizeof ok-1);
    return 0;
}
