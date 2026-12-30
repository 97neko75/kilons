#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <wchar.h>
#include "fp_internal.h"

struct output {
    void *target;
    int (*send)(void *,const char *,size_t);
    int count;
};
enum format_flag { LEFT=1, PLUS=2, SPACE=4, ALTERNATE=8, ZERO=16 };
enum length_modifier { DEFAULT, HH, H, L, LL, J, Z, T, LONG_DOUBLE };

static int emit(struct output *out,const char *str,size_t n)
{
    if(n>(size_t)(INT_MAX-out->count)){errno=EOVERFLOW;return -1;}
    if(n && out->send(out->target,str,n)<0)return -1;
    out->count+=(int)n;
    return 0;
}

static int pad(struct output *out,char c,int count)
{
    char buffer[32];
    memset(buffer,c,sizeof buffer);
    while(count>0) {
        int n=count>(int)sizeof buffer?(int)sizeof buffer:count;
        if(emit(out,buffer,(size_t)n)<0)return -1;
        count-=n;
    }
    return 0;
}

static int decimal(const char **format)
{
    int value=0;
    while(**format>='0' && **format<='9') {
        int digit=*(*format)++-'0';
        if(value>(INT_MAX-digit)/10){errno=EOVERFLOW;return -1;}
        value=value*10+digit;
    }
    return value;
}

static intmax_t signed_arg(va_list *args,enum length_modifier size)
{
    switch(size) {
    case HH:return (signed char)va_arg(*args,int);
    case H:return (short)va_arg(*args,int);
    case L:return va_arg(*args,long);
    case LL:return va_arg(*args,long long);
    case J:return va_arg(*args,intmax_t);
    case Z:return va_arg(*args,ssize_t);
    case T:return va_arg(*args,ptrdiff_t);
    default:return va_arg(*args,int);
    }
}

static uintmax_t unsigned_arg(va_list *args,enum length_modifier size)
{
    switch(size) {
    case HH:return (unsigned char)va_arg(*args,int);
    case H:return (unsigned short)va_arg(*args,int);
    case L:return va_arg(*args,unsigned long);
    case LL:return va_arg(*args,unsigned long long);
    case J:return va_arg(*args,uintmax_t);
    case Z:return va_arg(*args,size_t);
    case T:return va_arg(*args,uintptr_t);
    default:return va_arg(*args,unsigned);
    }
}

static void record_count(va_list *args,enum length_modifier size,int count)
{
    switch(size) {
    case HH:*va_arg(*args,signed char *)=(signed char)count;break;
    case H:*va_arg(*args,short *)=(short)count;break;
    case L:*va_arg(*args,long *)=count;break;
    case LL:*va_arg(*args,long long *)=count;break;
    case J:*va_arg(*args,intmax_t *)=count;break;
    case Z:*va_arg(*args,ssize_t *)=count;break;
    case T:*va_arg(*args,ptrdiff_t *)=count;break;
    default:*va_arg(*args,int *)=count;break;
    }
}

static int field(struct output *out,const char *data,int n,int width,unsigned flags)
{
    int padding=width>n?width-n:0;
    if(!(flags&LEFT) && pad(out,' ',padding)<0)return -1;
    if(emit(out,data,(size_t)n)<0)return -1;
    return flags&LEFT?pad(out,' ',padding):0;
}

static int digits(struct output *out,uintmax_t number,int width,int precision,
                  unsigned flags,char sign,char conversion)
{
    unsigned base=10;
    if(conversion=='o')base=8;
    if(conversion=='x'||conversion=='X'||conversion=='p')base=16;
    if(conversion=='b'||conversion=='B')base=2;
    const char *alphabet=(conversion=='X'||conversion=='B')?
        "0123456789ABCDEF":"0123456789abcdef";
    char storage[sizeof(uintmax_t)*CHAR_BIT],*start=storage+sizeof storage;
    uintmax_t original=number;
    if(number || precision)do {*--start=alphabet[number%base];number/=base;}while(number);
    int length=(int)(storage+sizeof storage-start);
    if(conversion=='o' && (flags&ALTERNATE) && (!length || *start!='0') && precision<=length)
        precision=length+1;
    char prefix[3];
    int prefix_len=0;
    if(sign)prefix[prefix_len++]=sign;
    if(conversion=='p' || ((flags&ALTERNATE) && original && (base==16 || base==2))) {
        prefix[prefix_len++]='0';
        prefix[prefix_len++]=conversion=='p'?'x':conversion;
    }
    int zeroes=precision>length?precision-length:0;
    int full=zeroes+length;
    if(full>INT_MAX-prefix_len){errno=EOVERFLOW;return -1;}
    full+=prefix_len;
    int spaces=width>full?width-full:0;
    if((flags&ZERO) && !(flags&LEFT) && precision<0) {
        zeroes=spaces;
        spaces=0;
    }
    if(!(flags&LEFT) && pad(out,' ',spaces)<0)return -1;
    if(emit(out,prefix,(size_t)prefix_len)<0 || pad(out,'0',zeroes)<0 ||
       emit(out,start,(size_t)length)<0)return -1;
    return flags&LEFT?pad(out,' ',spaces):0;
}

static int convert(struct output *out,const char **format,va_list *args)
{
    const char *p=*format;
    unsigned flags=0;
    for(;;p++) {
        switch(*p) {
        case '-':flags|=LEFT;continue;
        case '+':flags|=PLUS;continue;
        case ' ':flags|=SPACE;continue;
        case '#':flags|=ALTERNATE;continue;
        case '0':flags|=ZERO;continue;
        default:break;
        }
        break;
    }
    int width,precision=-1;
    if(*p=='*') {
        p++;
        width=va_arg(*args,int);
        if(width<0) {
            if(width==INT_MIN){errno=EOVERFLOW;return -1;}
            width=-width;flags|=LEFT;
        }
    } else if((width=decimal(&p))<0)return -1;
    if(*p=='.') {
        p++;
        if(*p=='*'){p++;precision=va_arg(*args,int);if(precision<0)precision=-1;}
        else if((precision=decimal(&p))<0)return -1;
    }
    enum length_modifier size=DEFAULT;
    switch(*p) {
    case 'h':p++;size=H;if(*p=='h'){p++;size=HH;}break;
    case 'l':p++;size=L;if(*p=='l'){p++;size=LL;}break;
    case 'j':p++;size=J;break;
    case 'z':p++;size=Z;break;
    case 't':p++;size=T;break;
    case 'L':p++;size=LONG_DOUBLE;break;
    default:break;
    }
    char c=*p;
    if(!c){errno=EINVAL;return -1;}
    *format=p+1;
    switch(c) {
    case 'd':case 'i': {
        intmax_t value=signed_arg(args,size);
        char sign=value<0?'-':flags&PLUS?'+':flags&SPACE?' ':0;
        uintmax_t magnitude=value<0?0-(uintmax_t)value:(uintmax_t)value;
        return digits(out,magnitude,width,precision,flags,sign,c);
    }
    case 'u':case 'o':case 'x':case 'X':case 'b':case 'B':
        return digits(out,unsigned_arg(args,size),width,precision,flags,0,c);
    case 'p':
        return digits(out,(uintptr_t)va_arg(*args,void *),width,precision,flags,0,c);
    case 'c': {
        if(size==L) {
            char bytes[MB_LEN_MAX];
            mbstate_t state=0;
            size_t n=wcrtomb(bytes,(wchar_t)va_arg(*args,wint_t),&state);
            if(n==(size_t)-1)return -1;
            if(n>INT_MAX){errno=EOVERFLOW;return -1;}
            return field(out,bytes,(int)n,width,flags);
        }
        if(size!=DEFAULT)break;
        char byte=(char)va_arg(*args,int);
        return field(out,&byte,1,width,flags);
    }
    case 's': {
        if(size==L) {
            const wchar_t *wide=va_arg(*args,const wchar_t *);
            if(!wide)wide=L"(null)";
            /* Precision is measured in output bytes. Never split a
             * multibyte character at the precision boundary. */
            size_t count=wcslen(wide);
            if(count>(SIZE_MAX-1)/MB_LEN_MAX){errno=EOVERFLOW;return -1;}
            char *bytes=malloc(count*MB_LEN_MAX+1);
            if(!bytes)return -1;
            size_t n=0;mbstate_t state=0;
            for(size_t i=0;i<count;i++) {
                char encoded[MB_LEN_MAX];
                size_t len=wcrtomb(encoded,wide[i],&state);
                if(len==(size_t)-1){free(bytes);return -1;}
                if(precision>=0 && len>(size_t)precision-n)break;
                if(len>(size_t)INT_MAX-n){free(bytes);errno=EOVERFLOW;return -1;}
                memcpy(bytes+n,encoded,len);n+=len;
            }
            int result=field(out,bytes,(int)n,width,flags);
            free(bytes);
            return result;
        }
        if(size!=DEFAULT)break;
        const char *str=va_arg(*args,const char *);
        if(!str)str="(null)";
        size_t n=precision<0?strlen(str):strnlen(str,(size_t)precision);
        if(n>INT_MAX){errno=EOVERFLOW;return -1;}
        return field(out,str,(int)n,width,flags);
    }
    case 'a':case 'A':case 'e':case 'E':case 'f':case 'F':case 'g':case 'G': {
        int negative;
        char *text;
        if(size==LONG_DOUBLE) {
            long double value=va_arg(*args,long double);
            negative=kilons_long_double_negative(value);
            text=kilons_format_long_double(value,c,precision,!!(flags&ALTERNATE));
        } else if(size==DEFAULT || size==L) {
            double value=va_arg(*args,double);
            negative=kilons_double_negative(value);
            text=kilons_format_double(value,c,precision,!!(flags&ALTERNATE));
        } else break;
        if(!text)return -1;
        size_t n=strlen(text);
        if(n>INT_MAX-1){free(text);errno=EOVERFLOW;return -1;}
        char sign=negative?'-':flags&PLUS?'+':flags&SPACE?' ':0;
        int spaces=width>(int)n+!!sign?width-(int)n-!!sign:0;
        int zero=(flags&ZERO) && !(flags&LEFT) &&
                 text[0]!='i' && text[0]!='I' && text[0]!='n' && text[0]!='N';
        int rc=0;
        if(!(flags&LEFT) && !zero)rc=pad(out,' ',spaces);
        if(!rc && sign)rc=emit(out,&sign,1);
        size_t prefix=zero && n>=2 && text[0]=='0' && (text[1]=='x'||text[1]=='X')?2:0;
        if(!rc && prefix)rc=emit(out,text,prefix);
        if(!rc && zero)rc=pad(out,'0',spaces);
        if(!rc)rc=emit(out,text+prefix,n-prefix);
        if(!rc && (flags&LEFT))rc=pad(out,' ',spaces);
        free(text);return rc;
    }
    case 'n':record_count(args,size,out->count);return 0;
    case '%':return emit(out,"%",1);
    default:break;
    }
    errno=EINVAL;
    return -1;
}

static int format_output(struct output *out,const char *format,va_list incoming)
{
    va_list args;
    va_copy(args,incoming);
    int error=0;
    while(*format) {
        size_t plain=strcspn(format,"%");
        if(emit(out,format,plain)<0){error=-1;break;}
        format+=plain;
        if(!*format)break;
        format++;
        if(convert(out,&format,&args)<0){error=-1;break;}
    }
    va_end(args);
    return error<0?-1:out->count;
}

struct memory_output { char *next;size_t room; };

static int write_memory(void *target,const char *data,size_t n)
{
    struct memory_output *out=target;
    if(n>out->room)n=out->room;
    if(n){memcpy(out->next,data,n);out->next+=n;out->room-=n;}
    return 0;
}

int vsnprintf(char *restrict buf,size_t size,const char *restrict format,va_list args)
{
    struct memory_output mem={buf,size?size-1:0};
    struct output out={&mem,write_memory,0};
    int result=format_output(&out,format,args);
    if(size)*mem.next=0;
    return result;
}

int snprintf(char *restrict buf,size_t size,const char *restrict format,...)
{
    va_list args;
    va_start(args,format);
    int result=vsnprintf(buf,size,format,args);
    va_end(args);
    return result;
}

int vsprintf(char *restrict buf,const char *restrict format,va_list args)
{
    return vsnprintf(buf,(size_t)INT_MAX+1,format,args);
}

int sprintf(char *restrict buf,const char *restrict format,...)
{
    va_list args;
    va_start(args,format);
    int result=vsprintf(buf,format,args);
    va_end(args);
    return result;
}

static int write_stream(void *target,const char *data,size_t n)
{
    return fwrite(data,1,n,target)==n?0:-1;
}
static void release_stream(void *stream) {funlockfile(stream);}

int vfprintf(FILE *restrict stream,const char *restrict format,va_list args)
{
    int result;
    flockfile(stream);
    pthread_cleanup_push(release_stream,stream);
    struct output out={stream,write_stream,0};
    result=format_output(&out,format,args);
    pthread_cleanup_pop(1);
    return result;
}

int fprintf(FILE *restrict stream,const char *restrict format,...)
{
    va_list args;
    va_start(args,format);
    int result=vfprintf(stream,format,args);
    va_end(args);
    return result;
}

int vprintf(const char *restrict format,va_list args)
{
    return vfprintf(stdout,format,args);
}

int printf(const char *restrict format,...)
{
    va_list args;
    va_start(args,format);
    int result=vprintf(format,args);
    va_end(args);
    return result;
}

static int write_fd(void *target,const char *data,size_t n)
{
    int fd=*(int *)target;
    while(n) {
        ssize_t sent=write(fd,data,n);
        if(sent<0 && errno==EINTR)continue;
        if(sent<=0){if(!sent)errno=EIO;return -1;}
        n-=(size_t)sent;
        data+=sent;
    }
    return 0;
}

int vdprintf(int fd,const char *restrict format,va_list args)
{
    struct output out={&fd,write_fd,0};
    return format_output(&out,format,args);
}

int dprintf(int fd,const char *restrict format,...)
{
    va_list args;
    va_start(args,format);
    int result=vdprintf(fd,format,args);
    va_end(args);
    return result;
}
