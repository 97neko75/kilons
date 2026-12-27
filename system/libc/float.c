/* Binary32/binary64 conversion. Integer arithmetic keeps conversion
 * independent of the kernel's floating point environment. Decimal input is
 * rounded to nearest, ties to even. The retained 1100 significant decimal
 * digits cover every binary64 midpoint, with a sticky bit for the tail. */
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <errno.h>
#include <ctype.h>
#include <limits.h>
#include <string.h>
#include "fp_internal.h"
#include "fp_round.h"

#define LIMBS 192
#define DIGITS 1100
struct big { unsigned n; uint32_t v[LIMBS]; };
static struct big small(uint32_t v) {
    struct big a={0};if(v){a.n=1;a.v[0]=v;}return a;
}
static void trim(struct big *a) {while(a->n && !a->v[a->n-1])a->n--;}
static int muladd(struct big *a,uint32_t m,uint32_t add) {
    uint64_t carry=add;
    for(unsigned i=0;i<a->n;i++){
        uint64_t x=(uint64_t)a->v[i]*m+carry;
        a->v[i]=(uint32_t)x;carry=x>>32;
    }
    if(carry){if(a->n==LIMBS)return 0;a->v[a->n++]=(uint32_t)carry;}
    return 1;
}
static unsigned bits(const struct big *a) {
    return a->n?32U*(a->n-1)+32U-(unsigned)__builtin_clz(a->v[a->n-1]):0;
}
static int compare(const struct big *a,const struct big *b) {
    if(a->n!=b->n)return a->n>b->n?1:-1;
    for(unsigned i=a->n;i;i--)if(a->v[i-1]!=b->v[i-1])return a->v[i-1]>b->v[i-1]?1:-1;
    return 0;
}
static int shift(struct big *a,unsigned n) {
    if(!a->n || !n)return 1;
    unsigned words=n/32,rem=n%32;
    if(words>=LIMBS || a->n+words+(rem?1U:0U)>LIMBS)return 0;
    if(rem) {
        uint32_t carry=0;
        for(unsigned i=0;i<a->n;i++) {
            uint32_t x=a->v[i];a->v[i]=(x<<rem)|carry;carry=x>>(32-rem);
        }
        if(carry)a->v[a->n++]=carry;
    }
    for(unsigned i=a->n;i;i--)a->v[i-1+words]=a->v[i-1];
    for(unsigned i=0;i<words;i++)a->v[i]=0;
    a->n+=words;return 1;
}
static void subtract(struct big *a,const struct big *b) {
    uint64_t borrow=0;
    for(unsigned i=0;i<a->n;i++) {
        uint64_t v=(i<b->n?b->v[i]:0)+borrow;
        uint32_t old=a->v[i];a->v[i]=old-(uint32_t)v;
        borrow=(uint64_t)old<v;
    }
    trim(a);
}
static int cmp_shift(const struct big *a,const struct big *b,int n) {
    struct big tmp;
    if(n>=0){tmp=*b;if(!shift(&tmp,(unsigned)n))return -1;return compare(a,&tmp);}
    tmp=*a;if(!shift(&tmp,(unsigned)-n))return 1;return compare(&tmp,b);
}
/* Convert a positive rational into an IEEE encoding with p significant bits.
 * No quotient wider than p+1 is needed for binary32 or binary64. */
static uint64_t encode(struct big a,struct big b,int p,int emin,int emax,int sticky,unsigned sign)
{
    unsigned frac=(unsigned)(p-1), expbits=p==53?11U:8U;
    uint64_t inf=((1ULL<<expbits)-1)<<frac;
    if(!a.n)return 0;
    int e=(int)bits(&a)-(int)bits(&b);
    if(cmp_shift(&a,&b,e)<0)e--;
    if(e>emax){errno=ERANGE;return fp_overflow_inf(sign)?inf:inf-1;}
    if(e<emin-p){errno=ERANGE;return fp_underflow_min(sign);}
    int scale=frac-(e<emin?emin:e);
    if(scale>=0) {if(!shift(&a,(unsigned)scale)){errno=ERANGE;return inf;}}
    else if(!shift(&b,(unsigned)-scale)){errno=ERANGE;return 0;}
    int top=(int)bits(&a)-(int)bits(&b);
    uint64_t q=0;
    for(int i=top;i>=0;i--) {
        struct big t=b;
        if(!shift(&t,(unsigned)i))continue;
        if(compare(&a,&t)>=0){subtract(&a,&t);if(i<64)q|=1ULL<<i;}
    }
    struct big twice=a;
    int cmp=shift(&twice,1)?compare(&twice,&b):1;
    int inexact=a.n || sticky;
    if(fp_round_up(sign,cmp==0 && sticky?1:cmp,!!(q&1),inexact))q++;
    if(q==(1ULL<<p)){q>>=1;e++;}
    if(e>emax){errno=ERANGE;return fp_overflow_inf(sign)?inf:inf-1;}
    if(e<emin) {
        if(inexact)errno=ERANGE;
        return q; /* includes a carry into the smallest normal */
    }
    return ((uint64_t)(e-emin+1)<<frac)|(q&((1ULL<<frac)-1));
}
static int digit(int c) {
    if(c>='0' && c<='9')return c-'0';
    if(c>='a' && c<='f')return c-'a'+10;
    if(c>='A' && c<='F')return c-'A'+10;
    return -1;
}
static int word(const char *p,const char *s) {
    while(*s)if(tolower((unsigned char)*p++)!=*s++)return 0;
    return 1;
}
static int exponent(const char **pp) {
    const char *p=*pp,*start=p;
    int neg=0,v=0;
    if(*p=='+' || *p=='-')neg=*p++=='-';
    if(*p<'0' || *p>'9'){*pp=start;return 0;}
    while(*p>='0' && *p<='9') {
        if(v<10000000)v=v*10+(*p-'0');
        p++;
    }
    *pp=p;return neg?-v:v;
}
static uint64_t parse(const char *s,char **end,int pbits)
{
    const char *p=s;
    while(isspace((unsigned char)*p))p++;
    int neg=*p=='-';
    if(*p=='+' || *p=='-')p++;
    unsigned frac=(unsigned)(pbits-1),ebits=pbits==53?11U:8U;
    uint64_t sign=(uint64_t)neg<<(frac+ebits);
    uint64_t inf=((1ULL<<ebits)-1)<<frac;
    if(word(p,"inf")) {
        p+=3;if(word(p,"inity"))p+=5;
        if(end)*end=(char *)p;
        return sign|inf;
    }
    if(word(p,"nan")) {
        p+=3;
        if(*p=='(') {
            const char *q=p+1;
            while(isalnum((unsigned char)*q) || *q=='_')q++;
            if(*q==')')p=q+1;
        }
        if(end)*end=(char *)p;
        return sign|inf|(1ULL<<(frac-1));
    }
    int hex=0;
    if(p[0]=='0' && (p[1]=='x'||p[1]=='X') &&
       (digit((unsigned char)p[2])>=0 || (p[2]=='.' && digit((unsigned char)p[3])>=0))) {
        hex=1;p+=2;
    }
    struct big a=small(0),b=small(1);
    int dot=0,any=0,significant=0,kept=0,discard=0,frac_count=0,sticky=0;
    for(;;p++) {
        if(*p=='.' && !dot){dot=1;continue;}
        int d=digit((unsigned char)*p);
        if(d<0 || d>=(hex?16:10))break;
        any=1;
        if(dot && frac_count<100000000)frac_count++;
        if(d || significant) {
            significant=1;
            if(kept<(hex?280: DIGITS)) {
                (void)muladd(&a,hex?16:10,(unsigned)d);kept++;
            } else {if(discard<100000000)discard++;if(d)sticky=1;}
        }
    }
    if(!any){if(end)*end=(char *)s;return 0;}
    int exp=0;
    if((hex && (*p=='p'||*p=='P')) || (!hex && (*p=='e'||*p=='E'))) {
        const char *mark=p++;
        const char *start=p;
        exp=exponent(&p);
        if(p==start){p=mark;exp=0;}
    }
    if(end)*end=(char *)p;
    if(!a.n)return sign;
    int64_t e=(int64_t)exp+(hex?4LL:1LL)*((int64_t)discard-frac_count);
    if(hex) {
        int64_t order=(int64_t)bits(&a)-1+e;
        if(order>1100){errno=ERANGE;return sign|(fp_overflow_inf(neg)?inf:inf-1);}
        if(order< -1200){errno=ERANGE;return sign|fp_underflow_min(neg);}
        if(e>=0){if(!shift(&a,(unsigned)e)){errno=ERANGE;return sign|(fp_overflow_inf(neg)?inf:inf-1);}}
        else if(!shift(&b,(unsigned)-e)){errno=ERANGE;return sign|fp_underflow_min(neg);}
    } else {
        int64_t order=(int64_t)kept-1+e;
        if(order>309){errno=ERANGE;return sign|(fp_overflow_inf(neg)?inf:inf-1);}
        if(order< -325){errno=ERANGE;return sign|fp_underflow_min(neg);}
        if(e>=0)for(int64_t i=0;i<e;i++) {
            if(!muladd(&a,10,0)){errno=ERANGE;return sign|(fp_overflow_inf(neg)?inf:inf-1);}
        } else for(int64_t i=0;i< -e;i++) {
            if(!muladd(&b,10,0)){errno=ERANGE;return sign|fp_underflow_min(neg);}
        }
    }
    return sign|encode(a,b,pbits,pbits==53?-1022:-126,pbits==53?1023:127,sticky,neg);
}
double strtod(const char *restrict s,char **restrict end) {
    union {uint64_t u;double f;} v={.u=parse(s,end,53)};return v.f;
}
float strtof(const char *restrict s,char **restrict end) {
    union {uint32_t u;float f;} v={.u=(uint32_t)parse(s,end,24)};return v.f;
}
double atof(const char *s) {return strtod(s,NULL);}
int kilons_double_negative(double d) {
    union {uint64_t u;double f;} v={.f=d};return (int)(v.u>>63);
}
static unsigned div10(struct big *a) {
    uint64_t r=0;
    for(unsigned i=a->n;i;i--){
        uint64_t x=(r<<32)|a->v[i-1];
        a->v[i-1]=(uint32_t)(x/10);r=x%10;
    }
    trim(a);return (unsigned)r;
}
/* Produce the exact decimal digits and decimal point position for binary64. */
static int exact_digits(uint64_t mant,int exponent,char out[1200],int *point) {
    struct big a=small((uint32_t)mant);
    if(mant>>32) {a.v[1]=(uint32_t)(mant>>32);a.n=2;}
    if(exponent>=0){if(!shift(&a,(unsigned)exponent))return 0;}
    else for(int i=0;i< -exponent;i++)if(!muladd(&a,5,0))return 0;
    char reverse[1200];int n=0;
    do {if(n==(int)sizeof reverse)return 0;reverse[n++]=(char)('0'+div10(&a));}while(a.n);
    for(int i=0;i<n;i++)out[i]=reverse[n-1-i];
    *point=n+(exponent<0?exponent:0);return n;
}
/* Round to a decimal digit position. Digits beyond the returned length
 * are implicit zeroes. */
static int rounded(char *d,int n,int *point,int at,unsigned sign) {
    if(at>=n)return n;
    if(at<0){
        if(fp_round_up(sign,-1,0,1)){d[0]='1';*point=*point-at+1;}
        else {d[0]='0';*point=1;}
        return 1;
    }
    int cmp=d[at]<'5'?-1:d[at]>'5'?1:0,inexact=d[at]!='0';
    for(int i=at+1;i<n;i++)if(d[i]!='0'){inexact=1;if(!cmp)cmp=1;break;}
    int up=fp_round_up(sign,cmp,at && ((d[at-1]-'0')&1),inexact);
    if(!at) {
        if(up){d[0]='1';(*point)++;}
        else {d[0]='0';*point=1;}
        return up?-1:1;
    }
    n=at;
    if(up) {
        int i=n-1;
        while(i>=0 && d[i]=='9')d[i--]='0';
        if(i<0){d[0]='1';(*point)++;return 1;}
        d[i]++;
    }
    return n;
}
static char *put_exp(char *p,char marker,int e,int minimum) {
    char rev[12];unsigned n=0;
    *p++=marker;
    if(e<0){*p++='-';e=-e;}else *p++='+';
    do{rev[n++]=(char)('0'+e%10);e/=10;}while(e);
    while(n<(unsigned)minimum)rev[n++]='0';
    while(n)*p++=rev[--n];
    return p;
}
static char *hex_format(uint64_t raw,int precision,int alt,int upper,unsigned sign) {
    const char *alphabet=upper?"0123456789ABCDEF":"0123456789abcdef";
    unsigned exp=(unsigned)(raw>>52)&2047U;
    uint64_t frac=raw&0xfffffffffffffULL;
    int e=exp?(int)exp-1023:-1022;
    if(!exp && !frac)e=0;
    if(precision<0) {
        precision=13;
        while(precision && !(frac & (15ULL<<(4*(13-precision)))))precision--;
    }
    unsigned leading=exp?1U:0U;
    if(precision<13) {
        unsigned drop=52U-4U*(unsigned)precision;
        uint64_t rem=frac&((1ULL<<drop)-1),half=1ULL<<(drop-1);
        uint64_t head=(exp?1ULL<<52:0)|frac;
        if(fp_round_up(sign,rem<half?-1:rem>half?1:0,(head>>drop)&1,!!rem))head+=1ULL<<drop;
        leading=(unsigned)(head>>52);
        frac=head&0xfffffffffffffULL;
    }
    size_t cap=(size_t)precision+32;
    char *buf=malloc(cap),*p=buf;
    if(!buf)return NULL;
    *p++='0';*p++=upper?'X':'x';*p++=alphabet[leading];
    if(precision || alt)*p++='.';
    for(int i=0;i<precision;i++)
        *p++=i<13?alphabet[(frac>>(48-4*i))&15]:'0';
    p=put_exp(p,upper?'P':'p',e,1);*p=0;return buf;
}
/* precision follows printf conventions. Sign is emitted separately. */
char *kilons_format_double(double value,int conversion,int precision,int alt) {
    union {double f;uint64_t u;} v={.f=value};
    uint64_t raw=v.u&0x7fffffffffffffffULL;
    unsigned exp=(unsigned)(raw>>52)&2047U;
    uint64_t frac=raw&0xfffffffffffffULL;
    int upper=conversion>='A' && conversion<='Z';
    int c=conversion|32;
    if(exp==2047) {
        const char *word=frac?(upper?"NAN":"nan"):(upper?"INF":"inf");
        char *out=malloc(4);if(out)memcpy(out,word,4);return out;
    }
    if(precision>INT_MAX-1600){errno=EOVERFLOW;return NULL;}
    if(c=='a')return hex_format(raw,precision,alt,upper,(unsigned)(v.u>>63));
    if(precision<0)precision=6;
    if(c=='g' && !precision)precision=1;
    char d[1200];int point=1,n;
    if(!raw){d[0]='0';n=1;}
    else {
        uint64_t mant=exp?(1ULL<<52)|frac:frac;
        int power=exp?(int)exp-1023-52:-1074;
        n=exact_digits(mant,power,d,&point);
        if(!n){errno=EOVERFLOW;return NULL;}
    }
    int scientific=c=='e';
    if(c=='g') {
        int at=precision;
        int oldpoint=point;
        n=rounded(d,n,&point,at,(unsigned)(v.u>>63));
        if(n<0)n=1;
        /* A carry can change the exponent and hence the chosen style. */
        scientific=point-1< -4 || point-1>=precision;
        (void)oldpoint;
    } else if(c=='e') {
        n=rounded(d,n,&point,precision+1,(unsigned)(v.u>>63));
        if(n<0)n=1;
    } else {
        n=rounded(d,n,&point,point+precision,(unsigned)(v.u>>63));
        if(n<0)n=1;
    }
    int fractional=c=='g'?(scientific?precision-1:precision-point):precision;
    if(fractional<0)fractional=0;
    if(c=='g' && !alt) {
        int last=n-1;
        while(last>0 && d[last]=='0')last--;
        int useful=scientific?last:last+1-point;
        if(useful<0)useful=0;
        if(fractional>useful)fractional=useful;
    }
    size_t whole=scientific?1U:(point>0?(unsigned)point:1U);
    size_t cap=whole+(size_t)fractional+32;
    char *out=malloc(cap),*p=out;
    if(!out)return NULL;
    if(scientific) *p++=d[0];
    else if(point<=0)*p++='0';
    else for(int i=0;i<point;i++)*p++=i<n?d[i]:'0';
    if(fractional || alt)*p++='.';
    for(int i=0;i<fractional;i++) {
        int index=scientific?i+1:point+i;
        *p++=index>=0 && index<n?d[index]:'0';
    }
    if(scientific)p=put_exp(p,upper?'E':'e',point-1,2);
    *p=0;return out;
}
