#include <errno.h>
#include <pthread.h>
#include <pty.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STR1(x) #x
#define STR(x) STR1(x)
#define CHECK(x) do {if(!(x)){ \
    static const char msg[]="p0check: FAIL line " STR(__LINE__) "\n"; \
    write(2,msg,sizeof msg-1);return 1;}} while(0)

static pthread_mutex_t robust;
static sem_t ready,blocker;
static int cleaned;
static volatile sig_atomic_t delivered;
static void receive_info(int sig,siginfo_t *info,void *context) {
    if(sig==SIGUSR1 && info && info->si_code==SI_QUEUE &&
       info->si_value.sival_int==321 && context)
        delivered=1;
}
static void cleanup(void *arg) { (void)arg;__atomic_store_n(&cleaned,1,__ATOMIC_RELEASE); }
static void *cancel_worker(void *arg) {
    (void)arg;
    pthread_cleanup_push(cleanup,NULL);
    sem_post(&ready);
    sem_wait(&blocker);
    pthread_cleanup_pop(0);
    return NULL;
}
static void *abandon_worker(void *arg) {
    (void)arg;
    return (void *)(long)pthread_mutex_lock(&robust);
}
int main(void) {
    char data[16]={0},*published=NULL;
    size_t length=0;
    FILE *f=fmemopen(data,sizeof data,"w+");
    CHECK(f && fwrite("abc",1,3,f)==3 && !fflush(f));
    CHECK(!fseek(f,0,SEEK_SET) && fgetc(f)=='a' && !fclose(f));
    CHECK(!strcmp(data,"abc"));
    char appended[8]="abc";
    f=fmemopen(appended,sizeof appended,"a+");
    CHECK(f && !fseek(f,0,SEEK_SET) && fwrite("d",1,1,f)==1 && !fclose(f));
    CHECK(!strcmp(appended,"abcd"));
    f=open_memstream(&published,&length);
    CHECK(f && fprintf(f,"%s:%d","kilons",13)==9 && !fflush(f));
    CHECK(length==9 && !strcmp(published,"kilons:13"));
    CHECK(!fclose(f));free(published);

    pthread_mutexattr_t attr;
    CHECK(!pthread_mutexattr_init(&attr));
    CHECK(!pthread_mutexattr_setrobust(&attr,PTHREAD_MUTEX_ROBUST));
    CHECK(!pthread_mutex_init(&robust,&attr));
    pthread_t t;void *result=NULL;
    CHECK(!pthread_create(&t,NULL,abandon_worker,NULL));
    CHECK(!pthread_join(t,&result) && result==NULL);
    CHECK(pthread_mutex_lock(&robust)==EOWNERDEAD);
    CHECK(!pthread_mutex_consistent(&robust));
    CHECK(!pthread_mutex_unlock(&robust) && !pthread_mutex_destroy(&robust));
    CHECK(!pthread_mutexattr_destroy(&attr));

    CHECK(!sem_init(&ready,0,0) && !sem_init(&blocker,0,0));
    CHECK(!pthread_create(&t,NULL,cancel_worker,NULL));
    int wait_result=sem_wait(&ready);
    if(wait_result)printf("p0check: sem_wait returned %d errno %d\n",wait_result,errno);
    CHECK(!wait_result);
    int cancel_result=pthread_cancel(t);
    if(cancel_result)printf("p0check: pthread_cancel returned %d\n",cancel_result);
    CHECK(!cancel_result);
    CHECK(!pthread_join(t,&result) && result==PTHREAD_CANCELED);
    CHECK(__atomic_load_n(&cleaned,__ATOMIC_ACQUIRE));
    CHECK(!sem_destroy(&ready) && !sem_destroy(&blocker));

    sigset_t set,old;
    CHECK(!sigemptyset(&set) && !sigaddset(&set,SIGUSR1));
    CHECK(!pthread_sigmask(SIG_BLOCK,&set,&old));
    union sigval value={.sival_ptr=(void *)0x12345UL};
    CHECK(!sigqueue(getpid(),SIGUSR1,value));
    siginfo_t info;
    CHECK(sigwaitinfo(&set,&info)==SIGUSR1 && info.si_code==SI_QUEUE);
    CHECK(info.si_value.sival_ptr==(void *)0x12345UL && info.si_pid==getpid());
    struct timespec zero={0,0};
    CHECK(sigtimedwait(&set,&info,&zero)==-1 && errno==EAGAIN);
    CHECK(!pthread_sigmask(SIG_SETMASK,&old,NULL));
    struct sigaction action={0},previous;
    action.sa_sigaction=receive_info;action.sa_flags=SA_SIGINFO;
    CHECK(!sigemptyset(&action.sa_mask) && !sigaction(SIGUSR1,&action,&previous));
    value.sival_int=321;
    CHECK(!sigqueue(getpid(),SIGUSR1,value) && delivered);
    CHECK(!sigaction(SIGUSR1,&previous,NULL));
    int master,slave;
    char path[32],name[32];
    CHECK(isatty(0) && ttyname_r(0,name,sizeof name)==0 && !strcmp(name,"/dev/console"));
    CHECK(!openpty(&master,&slave,path,NULL,NULL));
    CHECK(!ttyname_r(slave,name,sizeof name) && !strcmp(name,path));
    CHECK(!ttyname_r(master,name,sizeof name) && !strcmp(name,"/dev/ptmx"));
    CHECK(!close(master) && !close(slave));
    static const char ok[]="p0check: streams, robust mutex, cancellation, queued signals PASS\n";
    write(1,ok,sizeof ok-1);
    return 0;
}
