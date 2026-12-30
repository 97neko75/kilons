#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* POSIX.1-2024 accepts a binary prefix when the selected base permits it. */
static int digit_value(unsigned char c)
{
    if(c>='0' && c<='9')return c-'0';
    if(c>='a' && c<='z')return c-'a'+10;
    if(c>='A' && c<='Z')return c-'A'+10;
    return -1;
}

static unsigned long long integer(const char *str,char **end,int base,
                                  unsigned long long limit,int negative,int *overflow)
{
    const char *p=str;
    while(isspace((unsigned char)*p))p++;
    if(*p=='-' || *p=='+')p++;
    if(negative)limit++;
    if(base!=0 && (base<2 || base>36)) {
        errno=EINVAL;
        if(end)*end=(char *)str;
        return 0;
    }
    if(*p=='0') {
        int prefix=tolower((unsigned char)p[1]);
        if(((!base || base==16) && prefix=='x') || ((!base || base==2) && prefix=='b')) {
            int radix=prefix=='x'?16:2;
            int first=digit_value((unsigned char)p[2]);
            if(first>=0 && first<radix){base=radix;p+=2;}
        }
        if(!base)base=8;
    }
    if(!base)base=10;
    unsigned long long result=0;
    unsigned long long max_before=limit/(unsigned)base,tail=limit%(unsigned)base;
    const char *first=p;
    for(;;p++) {
        int digit=digit_value((unsigned char)*p);
        if(digit<0 || digit>=base)break;
        if(result>max_before || (result==max_before && (unsigned)digit>tail))*overflow=1;
        else if(!*overflow)result=result*(unsigned)base+(unsigned)digit;
    }
    if(end)*end=(char *)(p==first?str:p);
    if(*overflow){errno=ERANGE;return limit;}
    return result;
}

static int is_negative(const char *str)
{
    while(isspace((unsigned char)*str))str++;
    return *str=='-';
}

long long strtoll(const char *restrict str,char **restrict end,int base)
{
    int neg=is_negative(str),overflow=0;
    unsigned long long n=integer(str,end,base,LLONG_MAX,neg,&overflow);
    if(!neg)return (long long)n;
    return n==(unsigned long long)LLONG_MAX+1?LLONG_MIN:-(long long)n;
}

unsigned long long strtoull(const char *restrict str,char **restrict end,int base)
{
    int overflow=0;
    unsigned long long n=integer(str,end,base,ULLONG_MAX,0,&overflow);
    return !overflow && is_negative(str)?0ULL-n:n;
}

long strtol(const char *restrict str,char **restrict end,int base)
{
    int neg=is_negative(str),overflow=0;
    unsigned long long n=integer(str,end,base,LONG_MAX,neg,&overflow);
    if(!neg)return (long)n;
    return n==(unsigned long long)LONG_MAX+1?LONG_MIN:-(long)n;
}

unsigned long strtoul(const char *restrict str,char **restrict end,int base)
{
    int overflow=0;
    unsigned long n=(unsigned long)integer(str,end,base,ULONG_MAX,0,&overflow);
    return !overflow && is_negative(str)?0UL-n:n;
}

int atoi(const char *str){return (int)strtol(str,NULL,10);}
long atol(const char *str){return strtol(str,NULL,10);}
long long atoll(const char *str){return strtoll(str,NULL,10);}
int abs(int n){return n<0?-n:n;}
long labs(long n){return n<0?-n:n;}
long long llabs(long long n){return n<0?-n:n;}
div_t div(int n,int d){return (div_t){n/d,n%d};}
ldiv_t ldiv(long n,long d){return (ldiv_t){n/d,n%d};}
lldiv_t lldiv(long long n,long long d){return (lldiv_t){n/d,n%d};}

void *bsearch(const void *key,const void *start,size_t count,size_t size,
              int (*compare)(const void *,const void *))
{
    const char *base=start;
    while(count) {
        size_t half=count/2;
        const char *mid=base+half*size;
        int order=compare(key,mid);
        if(!order)return (void *)mid;
        if(order>0){base=mid+size;count-=half+1;}
        else count=half;
    }
    return NULL;
}

static void exchange(unsigned char *a,unsigned char *b,size_t size)
{
    for(size_t i=0;i<size;i++) {
        unsigned char v=a[i];a[i]=b[i];b[i]=v;
    }
}

/* Heapsort needs a constant amount of stack and storage for large records. */
static void sift(unsigned char *base,size_t root,size_t count,size_t size,
                 int (*compare)(const void *,const void *))
{
    while(root<count/2) {
        size_t child=root*2+1;
        if(child+1<count && compare(base+child*size,base+(child+1)*size)<0)child++;
        if(compare(base+root*size,base+child*size)>=0)return;
        exchange(base+root*size,base+child*size,size);
        root=child;
    }
}

static void sift_r(unsigned char *base,size_t root,size_t count,size_t size,
                   int (*compare)(const void *,const void *,void *),void *context)
{
    while(root<count/2) {
        size_t child=root*2+1;
        if(child+1<count && compare(base+child*size,base+(child+1)*size,context)<0)child++;
        if(compare(base+root*size,base+child*size,context)>=0)return;
        exchange(base+root*size,base+child*size,size);
        root=child;
    }
}
void qsort_r(void *start,size_t count,size_t size,
             int (*compare)(const void *,const void *,void *),void *context)
{
    if(!size || count>SIZE_MAX/size)return;
    unsigned char *base=start;
    for(size_t i=count/2;i>0;i--)sift_r(base,i-1,count,size,compare,context);
    while(count>1) {
        count--;
        exchange(base,base+count*size,size);
        sift_r(base,0,count,size,compare,context);
    }
}

void qsort(void *start,size_t count,size_t size,int (*compare)(const void *,const void *))
{
    unsigned char *base=start;
    for(size_t i=count/2;i>0;i--)sift(base,i-1,count,size,compare);
    while(count>1) {
        count--;
        exchange(base,base+count*size,size);
        sift(base,0,count,size,compare);
    }
}

/* A shared LIFO registry preserves the order of C and C++ registrations. */
struct exit_entry {void (*plain)(void);void (*cxx)(void *);void *arg,*dso;};
static struct exit_entry *callbacks;
static size_t callback_count,callback_capacity;
static unsigned callback_lock;
struct quick_entry {struct quick_entry *next;void (*fn)(void);};
static struct quick_entry *quick_callbacks;
static void lock_callbacks(void) {
    while(__atomic_exchange_n(&callback_lock,1,__ATOMIC_ACQUIRE)) {}
}
static void unlock_callbacks(void) {__atomic_store_n(&callback_lock,0,__ATOMIC_RELEASE);}
static int register_callback(struct exit_entry e) {
    lock_callbacks();
    if(callback_count==callback_capacity) {
        size_t next=callback_capacity?callback_capacity*2:32;
        if(next<callback_capacity || next>SIZE_MAX/sizeof(*callbacks)) {
            unlock_callbacks();return -1;
        }
        void *p=realloc(callbacks,next*sizeof(*callbacks));
        if(!p){unlock_callbacks();return -1;}
        callbacks=p;callback_capacity=next;
    }
    callbacks[callback_count++]=e;unlock_callbacks();return 0;
}
int atexit(void (*callback)(void)) {
    if(!callback)return -1;
    return register_callback((struct exit_entry){.plain=callback});
}
int at_quick_exit(void (*callback)(void))
{
    if(!callback)return -1;
    struct quick_entry *entry=malloc(sizeof *entry);
    if(!entry)return -1;
    lock_callbacks();
    *entry=(struct quick_entry){quick_callbacks,callback};
    quick_callbacks=entry;
    unlock_callbacks();
    return 0;
}
_Noreturn void quick_exit(int status)
{
    for(;;) {
        lock_callbacks();
        struct quick_entry *entry=quick_callbacks;
        if(entry)quick_callbacks=entry->next;
        unlock_callbacks();
        if(!entry)break;
        void (*fn)(void)=entry->fn;
        free(entry);fn();
    }
    _Exit(status);
}
int __cxa_atexit(void (*callback)(void *),void *arg,void *dso) {
    if(!callback)return -1;
    return register_callback((struct exit_entry){.cxx=callback,.arg=arg,.dso=dso});
}
void k_exit_before_fork(void) {lock_callbacks();}
void k_exit_after_parent_fork(void) {unlock_callbacks();}
void k_exit_after_fork(void) {__atomic_store_n(&callback_lock,0,__ATOMIC_RELAXED);}
struct thread_exit_entry {struct thread_exit_entry *next;void (*fn)(void *);void *arg;};
static _Thread_local struct thread_exit_entry *thread_callbacks;
int __cxa_thread_atexit(void (*fn)(void *),void *arg,void *dso) {
    (void)dso;
    if(!fn)return -1;
    struct thread_exit_entry *e=malloc(sizeof *e);
    if(!e)return -1;
    *e=(struct thread_exit_entry){thread_callbacks,fn,arg};thread_callbacks=e;return 0;
}
int __cxa_thread_atexit_impl(void (*fn)(void *),void *arg,void *dso) {
    return __cxa_thread_atexit(fn,arg,dso);
}
void k_run_thread_exit_handlers(void) {
    while(thread_callbacks) {
        struct thread_exit_entry *e=thread_callbacks;
        thread_callbacks=e->next;
        void (*fn)(void *)=e->fn;void *arg=e->arg;
        free(e);fn(arg);
    }
}
void __cxa_finalize(void *dso) {
    for(;;) {
        struct exit_entry e={0};
        lock_callbacks();
        for(size_t i=callback_count;i;i--) {
            struct exit_entry *slot=&callbacks[i-1];
            if((slot->plain || slot->cxx) && (!dso || slot->dso==dso)) {
                e=*slot;*slot=(struct exit_entry){0};break;
            }
        }
        while(callback_count && !callbacks[callback_count-1].plain &&
              !callbacks[callback_count-1].cxx)callback_count--;
        unlock_callbacks();
        if(e.cxx)e.cxx(e.arg);
        else if(e.plain)e.plain();
        else return;
    }
}

_Noreturn void _Exit(int status) { _exit(status); }

_Noreturn void abort(void)
{
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set,SIGABRT);
    sigprocmask(SIG_UNBLOCK,&set,NULL);
    raise(SIGABRT);
    signal(SIGABRT,SIG_DFL);
    raise(SIGABRT);
    _exit(128+SIGABRT);
}

void k_run_exit_handlers(void) {__cxa_finalize(NULL);}

/* The sequence is shared by threads and resets deterministically with srand. */
static unsigned random_state=1;
void srand(unsigned seed) {__atomic_store_n(&random_state,seed,__ATOMIC_RELAXED);}
int rand(void)
{
    unsigned old=__atomic_load_n(&random_state,__ATOMIC_RELAXED),next;
    do {next=old*1103515245U+12345U;}
    while(!__atomic_compare_exchange_n(&random_state,&old,next,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED));
    return (int)((next>>1)&0x7fffffffU);
}
int getsubopt(char **restrict option,char *const *restrict tokens,char **restrict value)
{
    if(!option || !*option || !value || !tokens){errno=EINVAL;return -1;}
    char *start=*option,*end=start;
    while(*end && *end!=',')end++;
    if(*end){*end=0;*option=end+1;}else *option=end;
    char *eq=start;
    while(*eq && *eq!='=')eq++;
    size_t len=(size_t)(eq-start);
    int has_value=*eq=='=';
    if(has_value){*eq=0;*value=eq+1;}else *value=NULL;
    for(int i=0;tokens[i];i++)if(strlen(tokens[i])==len && !memcmp(start,tokens[i],len))return i;
    *value=start;
    if(has_value)*eq='=';
    return -1;
}
