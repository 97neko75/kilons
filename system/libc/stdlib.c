#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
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

#define EXIT_HANDLERS 32U
static void (*callbacks[EXIT_HANDLERS])(void);
static unsigned callback_count;

int atexit(void (*callback)(void))
{
    if(callback_count==EXIT_HANDLERS)return -1;
    callbacks[callback_count++]=callback;
    return 0;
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

void k_run_exit_handlers(void)
{
    while(callback_count)callbacks[--callback_count]();
}
