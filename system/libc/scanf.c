/* C-locale scanning for the integer-only user ABI. One byte of lookahead
 * suffices, including when reading a pipe that cannot be repositioned. */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct input {
    FILE *file;
    const unsigned char *text;
    size_t consumed;
};
static int take(struct input *in)
{
    int c=in->file?fgetc(in->file):in->text[in->consumed];
    if(!in->file && !c)c=EOF;
    if(c!=EOF)in->consumed++;
    return c;
}
static void back(struct input *in,int c)
{
    if(c==EOF)return;
    if(in->file)ungetc(c,in->file);
    in->consumed--;
}
static void skip_space(struct input *in)
{
    int c;
    do {c=take(in);}while(isspace(c));
    back(in,c);
}
static int digit(int c)
{
    if(c>='0' && c<='9')return c-'0';
    if(c>='a' && c<='f')return c-'a'+10;
    if(c>='A' && c<='F')return c-'A'+10;
    return 16;
}

/* Return 1 on conversion, 0 on a mismatch and EOF on input failure. */
static int integer(struct input *in,int width,int type,uintmax_t *answer)
{
    int base=type=='i'?0:type=='o'?8:(type=='x'||type=='X'||type=='p')?16:10;
    int c=take(in),negative=c=='-',count=0,overflow=0;
    if(c==EOF)return EOF;
    if(c=='+' || c=='-') {
        if(!--width)return 0;
        c=take(in);
    }
    if(c=='0' && (!base || base==16)) {
        count=1;
        if(!--width){*answer=0;return 1;}
        c=take(in);
        if(c=='x' || c=='X') {
            base=16;count=0;
            if(!--width)return 0;
            c=take(in);
        } else if(!base)base=8;
    }
    if(!base)base=10;
    uintmax_t value=0;
    while(width) {
        unsigned d=(unsigned)digit(c);
        if(d>=(unsigned)base){back(in,c);break;}
        if(value>(UINTMAX_MAX-d)/(unsigned)base)overflow=1;
        else value=value*(unsigned)base+d;
        count++;
        if(--width)c=take(in);
    }
    if(overflow){errno=ERANGE;value=UINTMAX_MAX;}
    *answer=negative && !overflow?0-value:value;
    return count!=0;
}

/* Consume the longest floating input item. The one-character lookahead
 * also works for pipes and terminal streams. */
enum enum_float_kind { FLOAT32, FLOAT64, FLOAT80 };
static int floating(struct input *in,int width,enum enum_float_kind kind,void *number)
{
    size_t cap=64,n=0;
    char *text=malloc(cap);
    if(!text)return EOF;
    int state=0,hex=0,digits=0,expdigits=0;
    while(width-->0) {
        int c=take(in),next=-1;
        if(c==EOF)break;
        switch(state) {
        case 0:
            if(c=='+' || c=='-')next=1;
            /* fall through */
        case 1:
            if(c>='0' && c<='9'){next=c=='0'?2:3;digits++;}
            else if(c=='.')next=4;
            else if(c=='i'||c=='I')next=10;
            else if(c=='n'||c=='N')next=20;
            break;
        case 2:
            if(c=='x'||c=='X'){hex=1;digits=0;next=3;break;}
            /* fall through */
        case 3:
            if(digit(c)>=0 && digit(c)<(hex?16:10)){digits++;next=3;}
            else if(c=='.')next=4;
            else if(digits && (hex?(c=='p'||c=='P'):(c=='e'||c=='E')))next=5;
            break;
        case 4:
            if(digit(c)>=0 && digit(c)<(hex?16:10)){digits++;next=4;}
            else if(digits && (hex?(c=='p'||c=='P'):(c=='e'||c=='E')))next=5;
            break;
        case 5:
            if(c=='+' || c=='-'){next=6;break;}
            /* fall through */
        case 6:
            if(c>='0' && c<='9'){expdigits++;next=6;}
            break;
        case 10:case 11:case 12:case 13:case 14:case 15:case 16:
            {static const char seq[]="nfinity";
             if(tolower(c)==seq[state-10])next=state+1;}
            break;
        case 20:case 21:
            {static const char seq[]="an";
             if(tolower(c)==seq[state-20])next=state+1;}
            break;
        case 22:if(c=='(')next=23;break;
        case 23:
            if(c==')')next=24;
            else if(isalnum(c) || c=='_')next=23;
            break;
        default:break;
        }
        if(next<0){back(in,c);break;}
        if(n+1>=cap) {
            if(cap>SIZE_MAX/2){free(text);errno=EOVERFLOW;return 0;}
            char *larger=realloc(text,cap*2);
            if(!larger){free(text);return 0;}
            text=larger;cap*=2;
        }
        text[n++]=(char)c;state=next;
    }
    if(!n){free(text);return in->consumed?0:EOF;}
    text[n]=0;
    char *end;
    if(kind==FLOAT80)*(long double *)number=strtold(text,&end);
    else if(kind==FLOAT64)*(double *)number=strtod(text,&end);
    else *(float *)number=strtof(text,&end);
    int ok=end==text+n && (state==2 || state==3 || (state==4 && digits) ||
        (state==6 && expdigits) || state==12 || state==17 || state==22 || state==24);
    free(text);
    return ok;
}

enum modifier { NORMAL, SMALL, BYTE, LONG, LONG_LONG, MAXIMUM, SIZED, DIFFERENCE };
static void store_number(va_list *args,enum modifier length,int type,uintmax_t number)
{
    if(type=='p'){*va_arg(*args,void **)=(void *)(uintptr_t)number;return;}
    int sign=type=='i' || type=='d' || type=='n';
#define SAVE(s,u) do { if(sign)*va_arg(*args,s *)=(s)number; else *va_arg(*args,u *)=(u)number; }while(0)
    switch(length) {
    case BYTE:SAVE(signed char,unsigned char);break;
    case SMALL:SAVE(short,unsigned short);break;
    case NORMAL:SAVE(int,unsigned);break;
    case LONG:SAVE(long,unsigned long);break;
    case LONG_LONG:SAVE(long long,unsigned long long);break;
    case MAXIMUM:SAVE(intmax_t,uintmax_t);break;
    case SIZED:SAVE(ssize_t,size_t);break;
    case DIFFERENCE:SAVE(ptrdiff_t,size_t);break;
    }
#undef SAVE
}

static const char *make_set(const char *p,unsigned char set[256])
{
    int inverse=*p=='^';
    if(inverse)p++;
    memset(set,inverse,256);
    if(*p==']'){set[']']=!inverse;p++;}
    while(*p && *p!=']') {
        unsigned lo=(unsigned char)*p++,hi=lo;
        if(*p=='-' && p[1] && p[1]!=']' && (unsigned char)p[1]>=lo) {
            hi=(unsigned char)p[1];p+=2;
        }
        for(unsigned i=lo;i<=hi;i++)set[i]=!inverse;
    }
    return *p?p+1:NULL;
}

static int scan(struct input *in,const char *fmt,va_list *args)
{
    int assigned=0,converted=0;
    while(*fmt) {
        unsigned char token=*fmt++;
        if(isspace(token)){skip_space(in);continue;}
        if(token!='%' || *fmt=='%') {
            if(token=='%')fmt++;
            int c=take(in);
            if(c==EOF)return converted?assigned:EOF;
            if(c!=token){back(in,c);break;}
            continue;
        }
        int suppress=*fmt=='*',width=0;
        if(suppress)fmt++;
        while(isdigit((unsigned char)*fmt)) {
            int d=*fmt++-'0';
            if(width>(INT_MAX-d)/10){errno=EOVERFLOW;return assigned;}
            width=width*10+d;
        }
        enum modifier length=NORMAL;
        switch(*fmt) {
        case 'h':fmt++;length=SMALL;if(*fmt=='h'){fmt++;length=BYTE;}break;
        case 'l':fmt++;length=LONG;if(*fmt=='l'){fmt++;length=LONG_LONG;}break;
        case 'z':fmt++;length=SIZED;break;
        case 'L':fmt++;length=LONG_LONG;break;
        case 't':fmt++;length=DIFFERENCE;break;
        case 'j':fmt++;length=MAXIMUM;break;
        default:break;
        }
        int type=(unsigned char)*fmt++;
        if(!type || !strchr("diuoxXps[cnaAeEfFgG",type)){errno=EINVAL;return assigned;}
        if(type=='n') {
            if(!suppress)store_number(args,length,type,in->consumed);
            converted=1;
            continue;
        }
        if(!width)width=type=='c'?1:INT_MAX;
        if(type!='[' && type!='c')skip_space(in);
        if(strchr("aAeEfFgG",type)) {
            union {float f;double d;long double ld;} value;
            if(length!=NORMAL && length!=LONG && length!=LONG_LONG){errno=EINVAL;return assigned;}
            enum enum_float_kind kind=length==LONG_LONG?FLOAT80:length==LONG?FLOAT64:FLOAT32;
            void *out=kind==FLOAT80?(void *)&value.ld:kind==FLOAT64?(void *)&value.d:(void *)&value.f;
            int rc=floating(in,width,kind,out);
            if(rc==EOF)return converted?assigned:EOF;
            if(!rc)return assigned;
            if(!suppress) {
                if(kind==FLOAT80)*va_arg(*args,long double *)=value.ld;
                else if(kind==FLOAT64)*va_arg(*args,double *)=value.d;
                else *va_arg(*args,float *)=value.f;
            }
        } else if(type=='s'||type=='['||type=='c') {
            int wide=length==LONG;
            if(length!=NORMAL && !wide){errno=EINVAL;return assigned;}
            unsigned char set[256];
            if(type=='[' && !(fmt=make_set(fmt,set))){errno=EINVAL;return assigned;}
            char *target=NULL;
            wchar_t *wide_target=NULL;
            if(!suppress) {
                if(wide)wide_target=va_arg(*args,wchar_t *);
                else target=va_arg(*args,char *);
            }
            int n=0;
            while(n<width) {
                int c=take(in);
                if(c==EOF) {
                    if(!n || type=='c')return converted?assigned:EOF;
                    break;
                }
                if(wide && (unsigned)c>0x7f) {
                    back(in,c);
                    errno=EILSEQ;
                    return assigned;
                }
                if((type=='s' && isspace(c)) || (type=='[' && !set[c])){back(in,c);break;}
                if(target)target[n]=(char)c;
                if(wide_target)wide_target[n]=(wchar_t)c;
                n++;
            }
            if(!n)return assigned;
            if(target && type!='c')target[n]=0;
            if(wide_target && type!='c')wide_target[n]=0;
        } else {
            uintmax_t number;
            int rc=integer(in,width,type,&number);
            if(rc==EOF)return converted?assigned:EOF;
            if(!rc)return assigned;
            if(!suppress)store_number(args,length,type,number);
        }
        converted=1;
        if(!suppress)assigned++;
    }
    return assigned;
}

static void release_stream(void *stream) {funlockfile(stream);}
int vfscanf(FILE *restrict f,const char *restrict fmt,va_list args)
{
    int n;
    flockfile(f);
    pthread_cleanup_push(release_stream,f);
    struct input in={.file=f};
    va_list copy;
    va_copy(copy,args);
    n=scan(&in,fmt,&copy);
    va_end(copy);
    pthread_cleanup_pop(1);
    return n;
}
int vscanf(const char *restrict fmt,va_list args) {return vfscanf(stdin,fmt,args);}
int vsscanf(const char *restrict s,const char *restrict fmt,va_list args)
{
    struct input in={.text=(const unsigned char *)s};
    va_list copy;
    va_copy(copy,args);
    int n=scan(&in,fmt,&copy);
    va_end(copy);
    return n;
}
int fscanf(FILE *restrict f,const char *restrict fmt,...)
{
    va_list args;
    va_start(args,fmt);
    int n=vfscanf(f,fmt,args);
    va_end(args);
    return n;
}
int scanf(const char *restrict fmt,...)
{
    va_list args;
    va_start(args,fmt);
    int n=vscanf(fmt,args);
    va_end(args);
    return n;
}
int sscanf(const char *restrict s,const char *restrict fmt,...)
{
    va_list args;
    va_start(args,fmt);
    int n=vsscanf(s,fmt,args);
    va_end(args);
    return n;
}
