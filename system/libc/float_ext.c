/* AMD64 SysV extended precision (80-bit x87 in a 16-byte object).
 * Integer conversion avoids intermediate binary64 rounding. Large work
 * buffers live on the heap so conversion also fits on a small user stack. */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "fp_internal.h"
#include "fp_round.h"

#define EXT_WORDS 2048U
#define EXT_DIGITS 11520
#define EXT_DECIMAL 12000
struct integer { unsigned n; uint32_t v[EXT_WORDS]; };
struct work { struct integer a,b,t; char digits[EXT_DECIMAL]; };
union extended { long double f; unsigned char bytes[16]; };
_Static_assert(sizeof(long double)==16,"AMD64 extended precision required");
static void init(struct integer *a,uint32_t v) {a->n=v?1:0;if(v)a->v[0]=v;}
static void copy(struct integer *a,const struct integer *b)
{a->n=b->n;for(unsigned i=0;i<b->n;i++)a->v[i]=b->v[i];}
static void trim(struct integer *a){while(a->n && !a->v[a->n-1])a->n--;}
static int muladd(struct integer *a,unsigned m,unsigned v)
{
    uint64_t c=v;
    for(unsigned i=0;i<a->n;i++){uint64_t x=(uint64_t)a->v[i]*m+c;a->v[i]=(uint32_t)x;c=x>>32;}
    if(c){if(a->n==EXT_WORDS)return 0;a->v[a->n++]=(uint32_t)c;}
    return 1;
}
static unsigned bits(const struct integer *a)
{return a->n?32U*(a->n-1)+32U-(unsigned)__builtin_clz(a->v[a->n-1]):0;}
static int cmp(const struct integer *a,const struct integer *b)
{
    if(a->n!=b->n)return a->n>b->n?1:-1;
    for(unsigned i=a->n;i;i--)if(a->v[i-1]!=b->v[i-1])return a->v[i-1]>b->v[i-1]?1:-1;
    return 0;
}
static int shift(struct integer *a,unsigned n)
{
    if(!a->n || !n)return 1;
    unsigned w=n/32,r=n%32;
    if(w>=EXT_WORDS || a->n>EXT_WORDS-w || (r && a->n==EXT_WORDS-w))return 0;
    if(r){uint32_t c=0;for(unsigned i=0;i<a->n;i++){
        uint32_t x=a->v[i];a->v[i]=(x<<r)|c;c=x>>(32-r);
    }if(c)a->v[a->n++]=c;}
    for(unsigned i=a->n;i;i--)a->v[i-1+w]=a->v[i-1];
    for(unsigned i=0;i<w;i++)a->v[i]=0;
    a->n+=w;return 1;
}
static void subtract(struct integer *a,const struct integer *b)
{
    uint64_t borrow=0;
    for(unsigned i=0;i<a->n;i++){
        uint64_t v=(i<b->n?b->v[i]:0)+borrow;uint32_t old=a->v[i];
        a->v[i]=old-(uint32_t)v;borrow=(uint64_t)old<v;
    }
    trim(a);
}
static unsigned divide10(struct integer *a)
{
    uint64_t r=0;
    for(unsigned i=a->n;i;i--){uint64_t x=(r<<32)|a->v[i-1];a->v[i-1]=(uint32_t)(x/10);r=x%10;}
    trim(a);return (unsigned)r;
}
static long double pack(uint64_t sig,unsigned exp,unsigned sign)
{
    union extended x={0};
    for(unsigned i=0;i<8;i++)x.bytes[i]=(unsigned char)(sig>>(8*i));
    unsigned se=exp|(sign<<15);x.bytes[8]=(unsigned char)se;x.bytes[9]=(unsigned char)(se>>8);
    return x.f;
}
static int digit(int c)
{
    if(c>='0' && c<='9')return c-'0';
    if(c>='a' && c<='f')return c-'a'+10;
    if(c>='A' && c<='F')return c-'A'+10;
    return -1;
}
static int word(const char *s,const char *word)
{while(*word)if(tolower((unsigned char)*s++)!=*word++)return 0;return 1;}
static int exponent(const char **pp)
{
    const char *p=*pp,*start=p;int neg=0,v=0;
    if(*p=='+' || *p=='-')neg=*p++=='-';
    if(*p<'0' || *p>'9'){*pp=start;return 0;}
    while(*p>='0' && *p<='9'){if(v<10000000)v=v*10+(*p-'0');p++;}
    *pp=p;return neg?-v:v;
}
/* Convert a positive rational to x87 extended, nearest with ties to even. */
static long double overflow(unsigned sign) {
    return fp_overflow_inf(sign)?pack(1ULL<<63,32767,sign):pack(UINT64_MAX,32766,sign);
}
static long double underflow(unsigned sign) {return pack(fp_underflow_min(sign),0,sign);}
static long double encode(struct work *w,unsigned sign,int sticky)
{
    struct integer *a=&w->a,*b=&w->b,*t=&w->t;
    int e=(int)bits(a)-(int)bits(b);
    if(e>=0){copy(t,b);if(!shift(t,(unsigned)e) || cmp(a,t)<0)e--;}
    else {copy(t,a);if(shift(t,(unsigned)-e) && cmp(t,b)<0)e--;}
    if(e>16383){errno=ERANGE;return overflow(sign);}
    if(e< -16446){errno=ERANGE;return underflow(sign);}
    int scale=63-(e< -16382?-16382:e);
    if((scale>=0 && !shift(a,(unsigned)scale)) ||
       (scale<0 && !shift(b,(unsigned)-scale))){errno=ERANGE;return underflow(sign);}
    int top=(int)bits(a)-(int)bits(b);
    uint64_t q=0;
    for(int i=top;i>=0;i--){
        copy(t,b);if(!shift(t,(unsigned)i))continue;
        if(cmp(a,t)>=0){subtract(a,t);if(i<64)q|=1ULL<<i;}
    }
    copy(t,a);int comparison=shift(t,1)?cmp(t,b):1;
    int inexact=a->n || sticky;
    if(fp_round_up(sign,comparison==0 && sticky?1:comparison,!!(q&1),inexact)){
        if(q==UINT64_MAX){q=1ULL<<63;e++;}
        else q++;
    }
    if(e>16383){errno=ERANGE;return overflow(sign);}
    if(e< -16382){
        if(inexact)errno=ERANGE;
        return pack(q,q>=(1ULL<<63)?1:0,sign);
    }
    return pack(q,(unsigned)(e+16383),sign);
}
long double strtold(const char *restrict s,char **restrict end)
{
    const char *p=s;
    while(isspace((unsigned char)*p))p++;
    unsigned sign=*p=='-';
    if(*p=='+' || *p=='-')p++;
    if(word(p,"inf")){
        p+=3;if(word(p,"inity"))p+=5;if(end)*end=(char *)p;
        return pack(1ULL<<63,32767,sign);
    }
    if(word(p,"nan")){
        p+=3;
        if(*p=='('){const char *q=p+1;while(isalnum((unsigned char)*q) || *q=='_')q++;if(*q==')')p=q+1;}
        if(end)*end=(char *)p;
        return pack(0xc000000000000000ULL,32767,sign);
    }
    int hex=0;
    if(p[0]=='0' && (p[1]=='x'||p[1]=='X') &&
       (digit((unsigned char)p[2])>=0 || (p[2]=='.' && digit((unsigned char)p[3])>=0))){hex=1;p+=2;}
    struct work *w=malloc(sizeof *w);
    if(!w){if(end)*end=(char *)s;errno=ENOMEM;return pack(0,0,sign);}
    init(&w->a,0);init(&w->b,1);
    int dot=0,any=0,significant=0,kept=0,discard=0,frac=0,sticky=0;
    for(;;p++){
        if(*p=='.' && !dot){dot=1;continue;}
        int d=digit((unsigned char)*p);
        if(d<0 || d>=(hex?16:10))break;
        any=1;if(dot && frac<100000000)frac++;
        if(d || significant){
            significant=1;
            if(kept<(hex?2880:EXT_DIGITS)){(void)muladd(&w->a,hex?16:10,(unsigned)d);kept++;}
            else {if(discard<100000000)discard++;if(d)sticky=1;}
        }
    }
    if(!any){if(end)*end=(char *)s;free(w);return pack(0,0,0);}
    int exp=0;
    if((hex && (*p=='p'||*p=='P')) || (!hex && (*p=='e'||*p=='E'))){
        const char *mark=p++,*start=p;exp=exponent(&p);if(p==start){p=mark;exp=0;}
    }
    if(end)*end=(char *)p;
    if(!w->a.n){free(w);return pack(0,0,sign);}
    int64_t e=(int64_t)exp+(hex?4LL:1LL)*((int64_t)discard-frac);
    int too_large=0,too_small=0;
    if(hex){
        int64_t order=(int64_t)bits(&w->a)-1+e;
        if(order>16384)too_large=1;
        else if(order< -16446)too_small=1;
        else if(e>=0){if(!shift(&w->a,(unsigned)e))too_large=1;}
        else if(!shift(&w->b,(unsigned)-e))too_small=1;
    }else{
        int64_t order=(int64_t)kept-1+e;
        if(order>4933)too_large=1;
        else if(order< -4952)too_small=1;
        else if(e>=0){for(int64_t i=0;i<e;i++)if(!muladd(&w->a,10,0)){too_large=1;break;}}
        else {for(int64_t i=0;i< -e;i++)if(!muladd(&w->b,10,0)){too_small=1;break;}}
    }
    long double result;
    if(too_large){errno=ERANGE;result=overflow(sign);}
    else if(too_small){errno=ERANGE;result=underflow(sign);}
    else result=encode(w,sign,sticky);
    free(w);return result;
}
static uint64_t unpack(long double value,unsigned *exp,unsigned *sign)
{
    union extended x={.f=value};uint64_t sig=0;
    for(unsigned i=0;i<8;i++)sig|=(uint64_t)x.bytes[i]<<(8*i);
    unsigned se=x.bytes[8]|((unsigned)x.bytes[9]<<8);
    *exp=se&32767;*sign=se>>15;return sig;
}
int kilons_long_double_negative(long double value)
{unsigned e,s;(void)unpack(value,&e,&s);return (int)s;}
static char *put_exp(char *p,char c,int e,int minimum)
{
    char rev[12];unsigned n=0;*p++=c;
    if(e<0){*p++='-';e=-e;}else *p++='+';
    do{rev[n++]=(char)('0'+e%10);e/=10;}while(e);
    while(n<(unsigned)minimum)rev[n++]='0';
    while(n)*p++=rev[--n];
    return p;
}
static int round_digits(char *d,int n,int *point,int at,unsigned sign)
{
    if(at>=n)return n;
    if(at<0){
        if(fp_round_up(sign,-1,0,1)){d[0]='1';*point=*point-at+1;}
        else {d[0]='0';*point=1;}
        return 1;
    }
    int cmp=d[at]<'5'?-1:d[at]>'5'?1:0,inexact=d[at]!='0';
    for(int i=at+1;i<n;i++)if(d[i]!='0'){inexact=1;if(!cmp)cmp=1;break;}
    int up=fp_round_up(sign,cmp,at && ((d[at-1]-'0')&1),inexact);
    if(!at){if(up){d[0]='1';(*point)++;}else {d[0]='0';*point=1;}return 1;}
    n=at;
    if(up){
        int i=n-1;while(i>=0 && d[i]=='9')d[i--]='0';
        if(i<0){d[0]='1';(*point)++;return 1;}
        d[i]++;
    }
    return n;
}
static char *hex_format(uint64_t sig,unsigned exp,int precision,int alt,int upper,unsigned sign)
{
    const char *hex=upper?"0123456789ABCDEF":"0123456789abcdef";
    int e=(exp?(int)exp-16383:-16382)-3;
    if(!sig)e=0;
    if(precision<0){
        precision=15;
        while(precision && !(sig & (15ULL<<(4*(15-precision)))))precision--;
    }
    uint64_t head=sig;
    if(precision<15){
        unsigned drop=60U-4U*(unsigned)precision;
        uint64_t rem=sig&((1ULL<<drop)-1),half=1ULL<<(drop-1);
        head=sig>>drop;
        if(fp_round_up(sign,rem<half?-1:rem>half?1:0,head&1,!!rem))head++;
        if(head==(16ULL<<(4*precision))){head>>=4;e+=4;}
        head<<=drop;
    }
    size_t cap=(size_t)precision+32;char *buf=malloc(cap),*p=buf;
    if(!buf)return NULL;
    *p++='0';*p++=upper?'X':'x';*p++=hex[head>>60];
    if(precision || alt)*p++='.';
    for(int i=0;i<precision;i++)
        *p++=i<15?hex[(head>>(56-4*i))&15]:'0';
    p=put_exp(p,upper?'P':'p',e,1);*p=0;return buf;
}
char *kilons_format_long_double(long double value,int conversion,int precision,int alt)
{
    unsigned exp,sign;uint64_t sig=unpack(value,&exp,&sign);
    (void)sign;
    int upper=conversion>='A' && conversion<='Z',c=conversion|32;
    if(exp==32767){
        const char *word=(sig&0x7fffffffffffffffULL)?(upper?"NAN":"nan"):(upper?"INF":"inf");
        char *out=malloc(4);if(out)memcpy(out,word,4);return out;
    }
    if(precision>INT_MAX-20000){errno=EOVERFLOW;return NULL;}
    if(c=='a')return hex_format(sig,exp,precision,alt,upper,sign);
    if(precision<0)precision=6;
    if(c=='g' && !precision)precision=1;
    struct work *w=malloc(sizeof *w);
    if(!w)return NULL;
    init(&w->a,(uint32_t)sig);
    if(sig>>32){w->a.v[1]=(uint32_t)(sig>>32);w->a.n=2;}
    int power=(exp?(int)exp-16383:-16382)-63;
    int ok=1,point=1,n=1;
    if(!sig)w->digits[0]='0';
    else {
        if(power>=0)ok=shift(&w->a,(unsigned)power);
        else for(int i=0;i< -power;i++)if(!muladd(&w->a,5,0)){ok=0;break;}
        n=0;
        while(ok){
            if(n==EXT_DECIMAL){ok=0;break;}
            w->digits[n++]=(char)('0'+divide10(&w->a));
            if(!w->a.n)break;
        }
        if(ok){
            for(int i=0;i<n/2;i++){char ch=w->digits[i];w->digits[i]=w->digits[n-1-i];w->digits[n-1-i]=ch;}
            point=n+(power<0?power:0);
        }
    }
    if(!ok){free(w);errno=EOVERFLOW;return NULL;}
    int scientific=c=='e';
    if(c=='g'){
        n=round_digits(w->digits,n,&point,precision,sign);
        scientific=point-1< -4 || point-1>=precision;
    }else if(c=='e')n=round_digits(w->digits,n,&point,precision+1,sign);
    else n=round_digits(w->digits,n,&point,point+precision,sign);
    int fractional=c=='g'?(scientific?precision-1:precision-point):precision;
    if(fractional<0)fractional=0;
    if(c=='g' && !alt){
        int last=n-1;while(last>0 && w->digits[last]=='0')last--;
        int useful=scientific?last:last+1-point;if(useful<0)useful=0;
        if(fractional>useful)fractional=useful;
    }
    size_t whole=scientific?1U:(point>0?(unsigned)point:1U);
    char *out=malloc(whole+(size_t)fractional+32),*p=out;
    if(!out){free(w);return NULL;}
    if(scientific)*p++=w->digits[0];
    else if(point<=0)*p++='0';
    else for(int i=0;i<point;i++)*p++=i<n?w->digits[i]:'0';
    if(fractional || alt)*p++='.';
    for(int i=0;i<fractional;i++){
        int index=scientific?i+1:point+i;
        *p++=index>=0 && index<n?w->digits[index]:'0';
    }
    if(scientific)p=put_exp(p,upper?'E':'e',point-1,2);
    *p=0;free(w);return out;
}
