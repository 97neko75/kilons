#include <errno.h>
#include <stdint.h>
#include <string.h>
#include "locale_internal.h"

void *memcpy(void *restrict dst,const void *restrict src,size_t count)
{
    unsigned char *out=dst;
    const unsigned char *in=src;
    for(size_t i=0;i<count;i++)out[i]=in[i];
    return dst;
}

void *memmove(void *dst,const void *src,size_t count)
{
    unsigned char *out=dst;
    const unsigned char *in=src;
    if((uintptr_t)out>(uintptr_t)in && (uintptr_t)out-(uintptr_t)in<count) {
        while(count){count--;out[count]=in[count];}
    } else {
        for(size_t i=0;i<count;i++)out[i]=in[i];
    }
    return dst;
}

void *memset(void *dst,int value,size_t count)
{
    unsigned char *out=dst;
    for(size_t i=0;i<count;i++)out[i]=(unsigned char)value;
    return dst;
}

int memcmp(const void *a,const void *b,size_t count)
{
    const unsigned char *left=a,*right=b;
    for(size_t i=0;i<count;i++) {
        if(left[i]!=right[i])return left[i]-right[i];
    }
    return 0;
}

void *memchr(const void *data,int value,size_t count)
{
    const unsigned char *bytes=data;
    for(size_t i=0;i<count;i++)
        if(bytes[i]==(unsigned char)value)return (void *)(bytes+i);
    return NULL;
}

size_t strlen(const char *s)
{
    const char *start=s;
    while(*s)s++;
    return (size_t)(s-start);
}

size_t strnlen(const char *s,size_t count)
{
    size_t n=0;
    while(n<count && s[n])n++;
    return n;
}

char *stpcpy(char *restrict dst,const char *restrict src)
{
    while((*dst=*src)){dst++;src++;}
    return dst;
}

char *strcpy(char *restrict dst,const char *restrict src)
{
    stpcpy(dst,src);
    return dst;
}

char *stpncpy(char *restrict dst,const char *restrict src,size_t count)
{
    size_t used=strnlen(src,count);
    memcpy(dst,src,used);
    memset(dst+used,0,count-used);
    return dst+used;
}

char *strncpy(char *restrict dst,const char *restrict src,size_t count)
{
    stpncpy(dst,src,count);
    return dst;
}

char *strcat(char *restrict dst,const char *restrict src)
{
    stpcpy(dst+strlen(dst),src);
    return dst;
}

char *strncat(char *restrict dst,const char *restrict src,size_t count)
{
    char *end=dst+strlen(dst);
    size_t n=strnlen(src,count);
    memcpy(end,src,n);
    end[n]=0;
    return dst;
}

int strcmp(const char *a,const char *b)
{
    while(*a && *a==*b){a++;b++;}
    return (unsigned char)*a-(unsigned char)*b;
}

int strncmp(const char *a,const char *b,size_t count)
{
    for(size_t i=0;i<count;i++) {
        if(a[i]!=b[i])return (unsigned char)a[i]-(unsigned char)b[i];
        if(!a[i])break;
    }
    return 0;
}

char *strchr(const char *str,int value)
{
    char c=(char)value;
    for(;;str++) {
        if(*str==c)return (char *)str;
        if(!*str)return NULL;
    }
}

char *strrchr(const char *str,int value)
{
    const char *found=NULL;
    do {if(*str==(char)value)found=str;} while(*str++);
    return (char *)found;
}

char *strstr(const char *str,const char *needle)
{
    size_t n=strlen(needle);
    if(!n)return (char *)str;
    for(;*str;str++)
        if(*str==*needle && !strncmp(str,needle,n))return (char *)str;
    return NULL;
}

size_t strspn(const char *str,const char *set)
{
    size_t count=0;
    while(str[count] && strchr(set,str[count]))count++;
    return count;
}

size_t strcspn(const char *str,const char *set)
{
    size_t count=0;
    while(str[count] && !strchr(set,str[count]))count++;
    return count;
}

char *strpbrk(const char *str,const char *set)
{
    size_t n=strcspn(str,set);
    return str[n]?(char *)str+n:NULL;
}

char *strtok_r(char *restrict str,const char *restrict delim,char **restrict state)
{
    char *p=str?str:*state;
    if(!p)return NULL;
    p+=strspn(p,delim);
    if(!*p){*state=p;return NULL;}
    char *end=p+strcspn(p,delim);
    if(*end)*end++=0;
    *state=end;
    return p;
}

char *strtok(char *restrict str,const char *restrict delim)
{
    static char *state;
    return strtok_r(str,delim,&state);
}

int strcoll(const char *a,const char *b) { return strcmp(a,b); }

size_t strxfrm(char *restrict dst,const char *restrict src,size_t count)
{
    size_t n=strlen(src);
    if(count>n)memcpy(dst,src,n+1);
    else if(count)memcpy(dst,src,count);
    return n;
}

int strcoll_l(const char *a,const char *b,locale_t locale)
{
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return 0;}
    return strcoll(a,b);
}

size_t strxfrm_l(char *restrict dst,const char *restrict src,size_t count,
                 locale_t locale)
{
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return 0;}
    return strxfrm(dst,src,count);
}

static const char *error_text(int error)
{
    switch(error) {
    case 0:return "No error";
    case E2BIG:return "Argument list too long";
    case EACCES:return "Permission denied";
    case EAGAIN:return "Resource temporarily unavailable";
    case EBADF:return "Bad file descriptor";
    case EBUSY:return "Resource busy";
    case ECHILD:return "No child processes";
    case EDEADLK:return "Resource deadlock";
    case EDOM:return "Numerical argument out of domain";
    case EEXIST:return "File exists";
    case EFAULT:return "Bad address";
    case EFBIG:return "File too large";
    case EINTR:return "Interrupted system call";
    case EINVAL:return "Invalid argument";
    case EIO:return "Input/output error";
    case EISDIR:return "Is a directory";
    case ELOOP:return "Too many symbolic links";
    case EMFILE:return "Too many open files";
    case ENAMETOOLONG:return "Name too long";
    case EADDRINUSE:return "Address already in use";
    case EADDRNOTAVAIL:return "Address not available";
    case ECONNREFUSED:return "Connection refused";
    case EHOSTUNREACH:return "Host unreachable";
    case EINPROGRESS:return "Operation in progress";
    case EMSGSIZE:return "Message too long";
    case ENETDOWN:return "Network is down";
    case ENETUNREACH:return "Network unreachable";
    case ENOBUFS:return "No buffer space available";
    case ENOTCONN:return "Socket is not connected";
    case ETIMEDOUT:return "Connection timed out";
    case ENFILE:return "System file table full";
    case ENOENT:return "No such file or directory";
    case ENOEXEC:return "Exec format error";
    case ENOLCK:return "No locks available";
    case ENOMEM:return "Cannot allocate memory";
    case ENOSPC:return "No space left on device";
    case ENOSYS:return "Function not implemented";
    case ENOTDIR:return "Not a directory";
    case ENOTEMPTY:return "Directory not empty";
    case ENOTSOCK:return "Not a socket";
    case ENOPROTOOPT:return "Unsupported socket option";
    case EPROTONOSUPPORT:return "Unsupported protocol";
    case ESOCKTNOSUPPORT:return "Unsupported socket type";
    case EAFNOSUPPORT:return "Unsupported address family";
    case ENOTSUP:return "Operation not supported";
    case ENOTTY:return "Inappropriate ioctl for device";
    case ENXIO:return "No such device or address";
    case EOVERFLOW:return "Value too large";
    case EPERM:return "Operation not permitted";
    case EPIPE:return "Broken pipe";
    case ERANGE:return "Result out of range";
    case EROFS:return "Read-only file system";
    case ESPIPE:return "Illegal seek";
    case ESRCH:return "No such process";
    case EXDEV:return "Cross-device link";
    default:return NULL;
    }
}

char *strerror(int error)
{
    const char *text=error_text(error);
    return (char *)(text?text:"Unknown error");
}

int strerror_r(int error,char *buf,size_t capacity)
{
    const char *text=error_text(error);
    if(!text)return EINVAL;
    size_t bytes=strlen(text)+1;
    if(bytes>capacity)return ERANGE;
    memcpy(buf,text,bytes);
    return 0;
}

void *memccpy(void *restrict dst,const void *restrict src,int c,size_t n)
{
    unsigned char *d=dst;
    const unsigned char *s=src;
    for(size_t i=0;i<n;i++) {
        d[i]=s[i];
        if(s[i]==(unsigned char)c)return d+i+1;
    }
    return NULL;
}

size_t strlcpy(char *restrict dst,const char *restrict src,size_t size)
{
    size_t n=strlen(src);
    if(size) {
        size_t copy=n<size-1?n:size-1;
        memcpy(dst,src,copy);
        dst[copy]=0;
    }
    return n;
}

size_t strlcat(char *restrict dst,const char *restrict src,size_t size)
{
    size_t d=strnlen(dst,size),s=strlen(src);
    if(d<size) {
        size_t copy=s<size-d-1?s:size-d-1;
        memcpy(dst+d,src,copy);
        dst[d+copy]=0;
    }
    return d+s;
}

static int byte_equal(const unsigned char *a,const unsigned char *b,size_t n)
{
    for(size_t i=0;i<n;i++)if(a[i]!=b[i])return 0;
    return 1;
}
void *memmem(const void *haystack,size_t hlen,const void *needle,size_t nlen)
{
    const unsigned char *h=haystack,*n=needle;
    if(!nlen)return (void *)h;
    if(nlen>hlen)return NULL;
    for(size_t i=0;i<=hlen-nlen;i++)
        if(h[i]==n[0] && byte_equal(h+i,n,nlen))return (void *)(h+i);
    return NULL;
}

char *strerror_l(int error,locale_t locale)
{
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return NULL;}
    /* The supported C and C.UTF-8 locales share the same message catalog. */
    return strerror(error);
}

