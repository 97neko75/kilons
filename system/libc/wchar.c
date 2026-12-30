#include <wchar.h>
#include <stdint.h>
#include <wctype.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "locale_internal.h"

static mbstate_t internal_state;

int mbsinit(const mbstate_t *state) { return !state || *state == 0; }

/* The state stores up to three already consumed UTF-8 bytes. Revalidating
 * the prefix also rejects malformed or externally corrupted states. */
static int utf8_length(unsigned char c)
{
    if(c<0x80)return 1;
    if(c>=0xc2 && c<=0xdf)return 2;
    if(c>=0xe0 && c<=0xef)return 3;
    if(c>=0xf0 && c<=0xf4)return 4;
    return 0;
}

static int continuation(unsigned char lead,unsigned index,unsigned char c)
{
    if((c&0xc0)!=0x80)return 0;
    if(index!=1)return 1;
    return !( (lead==0xe0 && c<0xa0) || (lead==0xed && c>=0xa0) ||
              (lead==0xf0 && c<0x90) || (lead==0xf4 && c>=0x90) );
}

size_t mbrtowc(wchar_t *restrict out,const char *restrict source,size_t n,
               mbstate_t *restrict state)
{
    static mbstate_t implicit;
    mbstate_t *s=state?state:&implicit;
    unsigned char bytes[4];
    unsigned count=0,used=0;
    if(!source){*s=0;return 0;}
    if(!n)return (size_t)-2;
    if(*s) {
        count=*s>>24;
        if(count<1 || count>3)goto invalid;
        for(unsigned i=0;i<count;i++)bytes[i]=(unsigned char)(*s>>(8*i));
    }
    if(!kilons_locale_utf8()) {
        if(count || (unsigned char)source[0]>0x7f)goto invalid;
        if(out)*out=(unsigned char)source[0];
        *s=0;return source[0]?1:0;
    }
    if(!count)bytes[count++]=(unsigned char)source[used++];
    int length=utf8_length(bytes[0]);
    if(!length || count>(unsigned)length)goto invalid;
    for(unsigned i=1;i<count;i++)if(!continuation(bytes[0],i,bytes[i]))goto invalid;
    while(count<(unsigned)length && used<n) {
        unsigned char c=(unsigned char)source[used++];
        if(!continuation(bytes[0],count,c))goto invalid;
        bytes[count++]=c;
    }
    if(count<(unsigned)length) {
        unsigned value=count<<24;
        for(unsigned i=0;i<count;i++)value|=(unsigned)bytes[i]<<(8*i);
        *s=value;return (size_t)-2;
    }
    unsigned value=bytes[0] & (length==1?0x7fU:length==2?0x1fU:length==3?0x0fU:0x07U);
    for(unsigned i=1;i<count;i++)value=(value<<6)|(bytes[i]&0x3fU);
    *s=0;if(out)*out=(wchar_t)value;
    return value?used:0;
invalid:
    *s=0;errno=EILSEQ;return (size_t)-1;
}

size_t mbrlen(const char *restrict source,size_t n,mbstate_t *restrict state)
{
    static mbstate_t implicit;
    return mbrtowc(NULL,source,n,state?state:&implicit);
}

size_t wcrtomb(char *restrict out,wchar_t wc,mbstate_t *restrict state)
{
    static mbstate_t implicit;
    mbstate_t *s=state?state:&implicit;
    if(!out){*s=0;return 1;}
    unsigned long c=(unsigned long)wc;
    if(*s || c>0x10ffffUL || (c>=0xd800 && c<=0xdfff) ||
       (!kilons_locale_utf8() && c>0x7f)) {
        *s=0;errno=EILSEQ;return (size_t)-1;
    }
    *s=0;
    if(c<0x80){out[0]=(char)c;return 1;}
    if(c<0x800){out[0]=(char)(0xc0|(c>>6));out[1]=(char)(0x80|(c&63));return 2;}
    if(c<0x10000){out[0]=(char)(0xe0|(c>>12));out[1]=(char)(0x80|((c>>6)&63));out[2]=(char)(0x80|(c&63));return 3;}
    out[0]=(char)(0xf0|(c>>18));out[1]=(char)(0x80|((c>>12)&63));
    out[2]=(char)(0x80|((c>>6)&63));out[3]=(char)(0x80|(c&63));return 4;
}

int mblen(const char *s, size_t n)
{
    size_t result;
    if (!s) { internal_state = 0; return 0; }
    result = mbrtowc(NULL, s, n, &internal_state);
    return result == (size_t)-1 ? -1 : result == (size_t)-2 ? -1 : (int)result;
}

int mbtowc(wchar_t *restrict out, const char *restrict s, size_t n)
{
    size_t result;
    if (!s) { internal_state = 0; return 0; }
    result = mbrtowc(out, s, n, &internal_state);
    return result == (size_t)-1 || result == (size_t)-2 ? -1 : (int)result;
}

int wctomb(char *out, wchar_t wc)
{
    size_t result;
    if (!out) { internal_state = 0; return 0; }
    result = wcrtomb(out, wc, &internal_state);
    return result == (size_t)-1 ? -1 : (int)result;
}

size_t mbsrtowcs(wchar_t *restrict dst,const char **restrict source,size_t n,
                 mbstate_t *restrict state)
{
    static mbstate_t implicit;
    if(!source || !*source){errno=EINVAL;return (size_t)-1;}
    mbstate_t local=state?*state:implicit;
    const char *p=*source;
    size_t count=0;
    while(!dst || count<n) {
        wchar_t wc;
        /* At most four bytes are inspected, stopping at the first NUL. */
        size_t result=mbrtowc(&wc,p,4,&local);
        if(result==(size_t)-1 || result==(size_t)-2) {
            if(result==(size_t)-2)errno=EILSEQ;
            if(dst){*source=p;if(state)*state=local;else implicit=local;}
            return (size_t)-1;
        }
        if(dst)dst[count]=wc;
        if(!result) {
            if(dst)*source=NULL;
            if(dst){if(state)*state=local;else implicit=local;}
            return count;
        }
        p+=result;count++;
    }
    if(dst){*source=p;if(state)*state=local;else implicit=local;}
    return count;
}

size_t wcsrtombs(char *restrict dst,const wchar_t **restrict source,size_t n,
                 mbstate_t *restrict state)
{
    static mbstate_t implicit;
    if(!source || !*source){errno=EINVAL;return (size_t)-1;}
    mbstate_t local=state?*state:implicit;
    const wchar_t *p=*source;
    size_t count=0;
    while(!dst || count<n) {
        char bytes[4];
        size_t len=wcrtomb(bytes,*p,&local);
        if(len==(size_t)-1) {
            if(dst){*source=p;if(state)*state=local;else implicit=local;}
            return (size_t)-1;
        }
        if(dst && len>n-count)break;
        if(dst)memcpy(dst+count,bytes,len);
        if(!*p) {
            if(dst){*source=NULL;if(state)*state=local;else implicit=local;}
            return count;
        }
        p++;count+=len;
    }
    if(dst){*source=p;if(state)*state=local;else implicit=local;}
    return count;
}

size_t mbstowcs(wchar_t *restrict dst, const char *restrict src, size_t n)
{
    const char *p = src;
    return mbsrtowcs(dst, &p, n, NULL);
}

size_t wcstombs(char *restrict dst, const wchar_t *restrict src, size_t n)
{
    const wchar_t *p = src;
    return wcsrtombs(dst, &p, n, NULL);
}

static int wide_stream(FILE *stream, int mode)
{
    if (fwide(stream, 1) < 0) { errno = EILSEQ; return -1; }
    (void)mode;
    return 0;
}

wint_t fgetwc(FILE *stream)
{
    if(wide_stream(stream,1)<0)return WEOF;
    mbstate_t state=0;
    for(;;) {
        int ch=fgetc(stream);
        if(ch==EOF){if(state)errno=EILSEQ;return WEOF;}
        char byte=(char)ch;
        wchar_t wc;
        size_t n=mbrtowc(&wc,&byte,1,&state);
        if(n==(size_t)-1)return WEOF;
        if(n!=(size_t)-2)return (wint_t)wc;
    }
}

wint_t getwc(FILE *stream) { return fgetwc(stream); }
wint_t getwchar(void) { return fgetwc(stdin); }

wint_t ungetwc(wint_t wc,FILE *stream)
{
    char bytes[4];mbstate_t state=0;
    if(wc==WEOF || wide_stream(stream,1)<0)return WEOF;
    size_t n=wcrtomb(bytes,(wchar_t)wc,&state);
    if(n==(size_t)-1 || kilons_unget_bytes((unsigned char *)bytes,n,stream)<0)return WEOF;
    return wc;
}

wint_t fputwc(wchar_t wc,FILE *stream)
{
    char bytes[4];mbstate_t state=0;
    if(wide_stream(stream,1)<0)return WEOF;
    size_t n=wcrtomb(bytes,wc,&state);
    if(n==(size_t)-1)return WEOF;
    return fwrite(bytes,1,n,stream)==n?(wint_t)wc:WEOF;
}

wint_t putwc(wchar_t wc, FILE *stream) { return fputwc(wc, stream); }
wint_t putwchar(wchar_t wc) { return fputwc(wc, stdout); }

wchar_t *fgetws(wchar_t *restrict dst, int count, FILE *restrict stream)
{
    int i = 0;
    if (!dst || count <= 0) { errno = EINVAL; return NULL; }
    while (i < count - 1) {
        wint_t wc = fgetwc(stream);
        if (wc == WEOF) {
            if (!i) return NULL;
            break;
        }
        dst[i++] = (wchar_t)wc;
        if (wc == L'\n') break;
    }
    dst[i] = 0;
    return dst;
}

int fputws(const wchar_t *restrict text, FILE *restrict stream)
{
    if (wide_stream(stream, 1) < 0) return EOF;
    while (*text) if (fputwc(*text++, stream) == WEOF) return EOF;
    return 0;
}

static char *narrow_format(const wchar_t *format)
{
    size_t bytes = wcstombs(NULL, format, 0);
    char *text;
    if (bytes == (size_t)-1) return NULL;
    if (bytes >= (size_t)-1 - 1) { errno = EOVERFLOW; return NULL; }
    text = malloc(bytes + 1);
    if (!text) return NULL;
    if (wcstombs(text, format, bytes + 1) == (size_t)-1) {
        int saved = errno;
        free(text);
        errno = saved;
        return NULL;
    }
    return text;
}

int vfwprintf(FILE *restrict stream, const wchar_t *restrict format, va_list args)
{
    char *text = narrow_format(format);
    int result;
    if (!text) return -1;
    if (wide_stream(stream, 1) < 0) { free(text); return -1; }
    result = vfprintf(stream, text, args);
    free(text);
    return result;
}

int fwprintf(FILE *restrict stream, const wchar_t *restrict format, ...)
{
    va_list args;
    int result;
    va_start(args, format);
    result = vfwprintf(stream, format, args);
    va_end(args);
    return result;
}

int vwprintf(const wchar_t *restrict format, va_list args)
{
    return vfwprintf(stdout, format, args);
}

int wprintf(const wchar_t *restrict format, ...)
{
    va_list args;
    int result;
    va_start(args, format);
    result = vwprintf(format, args);
    va_end(args);
    return result;
}

int vswprintf(wchar_t *restrict dst, size_t capacity,
              const wchar_t *restrict format, va_list args)
{
    char *narrow = narrow_format(format);
    size_t cap = 128;
    char *buffer = NULL;
    int result;
    if (!narrow) return -1;
    for (;;) {
        char *larger = realloc(buffer, cap);
        if (!larger) { free(buffer); free(narrow); return -1; }
        buffer = larger;
        result = vsnprintf(buffer, cap, narrow, args);
        if (result < 0) { free(buffer); free(narrow); return -1; }
        if ((size_t)result < cap) break;
        if ((size_t)result >= (size_t)INT_MAX || cap > (size_t)INT_MAX / 2) {
            free(buffer); free(narrow); errno = EOVERFLOW; return -1;
        }
        cap = (size_t)result + 1;
    }
    free(narrow);
    /* The formatted byte count may exceed the number of wide characters.
     * Decode using the active locale and retain embedded NULs from %c. */
    size_t pos=0, count=0;
    mbstate_t state=0;
    while(pos<(size_t)result) {
        wchar_t wc;
        size_t n=mbrtowc(&wc,buffer+pos,(size_t)result-pos,&state);
        if(n==(size_t)-1 || n==(size_t)-2) {
            free(buffer);errno=EILSEQ;return -1;
        }
        if(count+1>=capacity) {free(buffer);errno=E2BIG;return -1;}
        dst[count++]=wc;
        pos+=n?n:1;
    }
    if(!capacity) {free(buffer);errno=E2BIG;return -1;}
    dst[count]=0;
    free(buffer);
    return (int)count;
}

int swprintf(wchar_t *restrict dst, size_t capacity,
             const wchar_t *restrict format, ...)
{
    va_list args;
    int result;
    va_start(args, format);
    result = vswprintf(dst, capacity, format, args);
    va_end(args);
    return result;
}

int vfwscanf(FILE *restrict stream, const wchar_t *restrict format, va_list args)
{
    char *text = narrow_format(format);
    int result;
    if (!text) return EOF;
    if (fwide(stream, 1) < 0) { free(text); errno = EILSEQ; return EOF; }
    result = vfscanf(stream, text, args);
    free(text);
    return result;
}

int fwscanf(FILE *restrict stream, const wchar_t *restrict format, ...)
{
    va_list args;
    int result;
    va_start(args, format);
    result = vfwscanf(stream, format, args);
    va_end(args);
    return result;
}

int vwscanf(const wchar_t *restrict format, va_list args)
{
    return vfwscanf(stdin, format, args);
}

int wscanf(const wchar_t *restrict format, ...)
{
    va_list args;
    int result;
    va_start(args, format);
    result = vwscanf(format, args);
    va_end(args);
    return result;
}

int vswscanf(const wchar_t *restrict input, const wchar_t *restrict format,
             va_list args)
{
    size_t bytes = wcstombs(NULL, input, 0);
    char *text, *narrow;
    int result;
    if (bytes == (size_t)-1) return EOF;
    if (bytes >= (size_t)-1 - 1) { errno = EOVERFLOW; return EOF; }
    text = malloc(bytes + 1);
    if (!text) return EOF;
    if (wcstombs(text, input, bytes + 1) == (size_t)-1) {
        int saved = errno;
        free(text);
        errno = saved;
        return EOF;
    }
    narrow = narrow_format(format);
    if (!narrow) { free(text); return EOF; }
    result = vsscanf(text, narrow, args);
    free(narrow);
    free(text);
    return result;
}

int swscanf(const wchar_t *restrict input, const wchar_t *restrict format, ...)
{
    va_list args;
    int result;
    va_start(args, format);
    result = vswscanf(input, format, args);
    va_end(args);
    return result;
}

size_t wcsftime(wchar_t *restrict dst, size_t capacity,
                const wchar_t *restrict format, const struct tm *restrict value)
{
    char *narrow = narrow_format(format);
    char *buffer;
    size_t length;
    if (!narrow) return 0;
    if (!capacity) { free(narrow); return 0; }
    if(capacity>(size_t)-1/MB_LEN_MAX) {free(narrow);errno=EOVERFLOW;return 0;}
    size_t bytes=capacity*MB_LEN_MAX;
    buffer = malloc(bytes);
    if (!buffer) { free(narrow); return 0; }
    length = strftime(buffer, bytes, narrow, value);
    if(length) {
        size_t count=mbstowcs(dst,buffer,capacity);
        if(count==(size_t)-1 || count>=capacity)length=0;
        else length=count;
    }
    free(buffer);
    free(narrow);
    return length;
}

/* Locale-specific wide classification uses the selected C or C.UTF-8
 * character encoding, including for the explicit _l variants. */
static int wide_class(wint_t,int,int);
static wint_t wide_case(wint_t,int,int);
#define WCTYPE_LOCALE(name,id) \
int name##_l(wint_t c,locale_t locale) { \
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return 0;} \
    return wide_class(c,id,kilons_locale_utf8_l(locale)); \
}
WCTYPE_LOCALE(iswalnum,1)
WCTYPE_LOCALE(iswalpha,2)
WCTYPE_LOCALE(iswblank,3)
WCTYPE_LOCALE(iswcntrl,4)
WCTYPE_LOCALE(iswdigit,5)
WCTYPE_LOCALE(iswgraph,6)
WCTYPE_LOCALE(iswlower,7)
WCTYPE_LOCALE(iswprint,8)
WCTYPE_LOCALE(iswpunct,9)
WCTYPE_LOCALE(iswspace,10)
WCTYPE_LOCALE(iswupper,11)
WCTYPE_LOCALE(iswxdigit,12)
#undef WCTYPE_LOCALE
wint_t towlower_l(wint_t c,locale_t l) {
    if(!kilons_locale_is_valid(l)){errno=EINVAL;return c;}
    return wide_case(c,0,kilons_locale_utf8_l(l));
}
wint_t towupper_l(wint_t c,locale_t l) {
    if(!kilons_locale_is_valid(l)){errno=EINVAL;return c;}
    return wide_case(c,1,kilons_locale_utf8_l(l));
}
int iswctype_l(wint_t c,wctype_t t,locale_t l) {
    if(!kilons_locale_is_valid(l)){errno=EINVAL;return 0;}
    return wide_class(c,(int)t,kilons_locale_utf8_l(l));
}

wctype_t wctype_l(const char *name,locale_t locale) {
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return 0;}
    return wctype(name);
}
wint_t towctrans_l(wint_t c,wctrans_t transform,locale_t locale) {
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return c;}
    if(transform==1)return towlower_l(c,locale);
    if(transform==2)return towupper_l(c,locale);
    return c;
}

wctrans_t wctrans_l(const char *name,locale_t locale)
{
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return 0;}
    return wctrans(name);
}

wchar_t *wcscpy(wchar_t *restrict d, const wchar_t *restrict s)
{
    wchar_t *r = d;
    while ((*d++ = *s++)) {}
    return r;
}

wchar_t *wcsncpy(wchar_t *restrict d, const wchar_t *restrict s, size_t n)
{
    size_t i = 0;
    while (i < n && s[i]) { d[i] = s[i]; ++i; }
    while (i < n) d[i++] = 0;
    return d;
}

wchar_t *wmemcpy(wchar_t *restrict d, const wchar_t *restrict s, size_t n)
{
    size_t i;
    for (i = 0; i < n; ++i) d[i] = s[i];
    return d;
}

wchar_t *wmemmove(wchar_t *d, const wchar_t *s, size_t n)
{
    size_t i;
    if ((unsigned long)(void *)d < (unsigned long)(const void *)s)
        for (i = 0; i < n; ++i) d[i] = s[i];
    else if (d != s)
        for (i = n; i; --i) d[i - 1] = s[i - 1];
    return d;
}

wchar_t *wmemset(wchar_t *d, wchar_t c, size_t n)
{
    size_t i;
    for (i = 0; i < n; ++i) d[i] = c;
    return d;
}

int wcscmp(const wchar_t *a, const wchar_t *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a < *b ? -1 : *a != *b;
}

int wcsncmp(const wchar_t *a, const wchar_t *b, size_t n)
{
    while (n && *a && *a == *b) { ++a; ++b; --n; }
    return n ? (*a < *b ? -1 : *a != *b) : 0;
}

int wmemcmp(const wchar_t *a, const wchar_t *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; ++i) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

size_t wcslen(const wchar_t *s) { size_t n = 0; while (s[n]) ++n; return n; }

wchar_t *wcschr(const wchar_t *s, wchar_t c)
{
    for (;;) { if (*s == c) return (wchar_t *)s; if (!*s++) return NULL; }
}

wchar_t *wcsrchr(const wchar_t *s, wchar_t c)
{
    const wchar_t *last = NULL;
    do { if (*s == c) last = s; } while (*s++);
    return (wchar_t *)last;
}

wchar_t *wmemchr(const wchar_t *s, wchar_t c, size_t n)
{
    size_t i;
    for (i = 0; i < n; ++i) if (s[i] == c) return (wchar_t *)(s + i);
    return NULL;
}

size_t wcsspn(const wchar_t *s, const wchar_t *set)
{
    size_t n = 0;
    while (s[n] && wcschr(set, s[n])) ++n;
    return n;
}

size_t wcscspn(const wchar_t *s, const wchar_t *set)
{
    size_t n = 0;
    while (s[n] && !wcschr(set, s[n])) ++n;
    return n;
}

wchar_t *wcspbrk(const wchar_t *s, const wchar_t *set)
{
    while (*s) { if (wcschr(set, *s)) return (wchar_t *)s; ++s; }
    return NULL;
}

wchar_t *wcsstr(const wchar_t *haystack, const wchar_t *needle)
{
    size_t n = wcslen(needle);
    if (!n) return (wchar_t *)haystack;
    for (; *haystack; ++haystack)
        if (*haystack == *needle && !wcsncmp(haystack, needle, n)) return (wchar_t *)haystack;
    return NULL;
}

wchar_t *wcstok(wchar_t *restrict text, const wchar_t *restrict delim,
                wchar_t **restrict context)
{
    wchar_t *start;
    if (!context) { errno = EINVAL; return NULL; }
    if (!text) text = *context;
    if (!text) return NULL;
    while (*text && wcschr(delim, *text)) ++text;
    if (!*text) { *context = text; return NULL; }
    start = text;
    while (*text && !wcschr(delim, *text)) ++text;
    if (*text) *text++ = 0;
    *context = text;
    return start;
}

wchar_t *wcsdup(const wchar_t *source)
{
    size_t length = wcslen(source);
    wchar_t *copy;
    if (length > (size_t)-1 / sizeof *copy - 1) { errno = ENOMEM; return NULL; }
    copy = malloc((length + 1) * sizeof *copy);
    if (copy) wmemcpy(copy, source, length + 1);
    return copy;
}

wchar_t *wcscat(wchar_t *restrict d, const wchar_t *restrict s)
{
    wcscpy(d + wcslen(d), s);
    return d;
}

wchar_t *wcsncat(wchar_t *restrict d, const wchar_t *restrict s, size_t n)
{
    size_t len = wcslen(d), i = 0;
    while (i < n && s[i]) { d[len + i] = s[i]; ++i; }
    d[len + i] = 0;
    return d;
}

int wcscoll(const wchar_t *a, const wchar_t *b) { return wcscmp(a, b); }

size_t wcsxfrm(wchar_t *restrict d, const wchar_t *restrict s, size_t n)
{
    size_t len = wcslen(s), i;
    if (n) {
        size_t copy = len < n - 1 ? len : n - 1;
        for (i = 0; i < copy; ++i) d[i] = s[i];
        d[copy] = 0;
    }
    return len;
}

static char *wide_ascii(const wchar_t *s, wchar_t **end, int *bad)
{
    size_t n = wcslen(s), i;
    char *text;
    *bad = 0;
    if (n == (size_t)-1) { errno = EOVERFLOW; return NULL; }
    text = malloc(n + 1);
    if (!text) return NULL;
    for (i = 0; i < n; ++i) {
        if ((unsigned long)s[i] > 0x7fUL) { *bad = 1; text[i] = '\1'; }
        else text[i] = (char)s[i];
    }
    text[n] = 0;
    (void)end;
    return text;
}

#define WIDE_STRT(name, ctype, function) \
ctype name(const wchar_t *restrict s, wchar_t **restrict end, int base) \
{ \
    int bad; char *text = wide_ascii(s, end, &bad); char *end8; ctype value; \
    if (!text) { if (end) *end = (wchar_t *)s; return (ctype)0; } \
    value = function(text, &end8, base); \
    if (end) *end = (wchar_t *)(s + (end8 - text)); \
    free(text); (void)bad; return value; \
}


#define WIDE_FLOAT(name, ctype, function) \
ctype name(const wchar_t *restrict s,wchar_t **restrict end) \
{ \
    int bad; char *text=wide_ascii(s,end,&bad),*end8; ctype value; \
    if(!text){if(end)*end=(wchar_t *)s;return (ctype)0;} \
    for(size_t i=0;s[i];i++)if(iswspace(s[i]))text[i]=' '; \
    value=function(text,&end8); \
    if(end)*end=(wchar_t *)(s+(end8-text)); \
    free(text); (void)bad; return value; \
}
WIDE_FLOAT(wcstod,double,strtod)
WIDE_FLOAT(wcstof,float,strtof)
WIDE_FLOAT(wcstold,long double,strtold)

WIDE_STRT(wcstol, long, strtol)
WIDE_STRT(wcstoul, unsigned long, strtoul)
WIDE_STRT(wcstoll, long long, strtoll)
WIDE_STRT(wcstoull, unsigned long long, strtoull)

wint_t btowc(int c)
{
    if (c == EOF) return WEOF;
    return (unsigned)c <= 0x7f ? (wint_t)c : WEOF;
}

int wctob(wint_t wc) { return wc <= 0x7f ? (int)wc : EOF; }

struct unicode_range {uint32_t first,last;unsigned flags;};
struct unicode_case {uint32_t first,last;int32_t delta;};
#include "unicode_tables.h"
enum { U_ALPHA=1,U_LOWER=2,U_UPPER=4,U_SPACE=8,U_BLANK=16,
       U_CONTROL=32,U_PRINT=64,U_ZERO=128,U_WIDE=256 };
#define COUNT_OF(a) (sizeof(a)/sizeof((a)[0]))
static unsigned unicode_flags(wint_t c)
{
    size_t lo=0,hi=COUNT_OF(unicode_ranges);
    while(lo<hi) {
        size_t mid=lo+(hi-lo)/2;
        const struct unicode_range *r=&unicode_ranges[mid];
        if(c<r->first)hi=mid;
        else if(c>r->last)lo=mid+1;
        else return r->flags;
    }
    return 0;
}
static int wide_class(wint_t c,int type,int utf8)
{
    if(c<=0x7f) {
        switch(type) {
        case 1:return isalnum((int)c);case 2:return isalpha((int)c);
        case 3:return isblank((int)c);case 4:return iscntrl((int)c);
        case 5:return isdigit((int)c);case 6:return isgraph((int)c);
        case 7:return islower((int)c);case 8:return isprint((int)c);
        case 9:return ispunct((int)c);case 10:return isspace((int)c);
        case 11:return isupper((int)c);case 12:return isxdigit((int)c);
        default:return 0;
        }
    }
    if(!utf8 || c>0x10ffff)return 0;
    unsigned f=unicode_flags(c);
    int alpha=!!(f&U_ALPHA),digit=0,space=!!(f&U_SPACE),print=!!(f&U_PRINT);
    switch(type) {
    case 1:return alpha || digit;case 2:return alpha;case 3:return !!(f&U_BLANK);
    case 4:return !!(f&U_CONTROL);case 5:return digit;case 6:return print && !space;
    case 7:return !!(f&U_LOWER);case 8:return print;
    case 9:return print && !space && !alpha && !digit;
    case 10:return space;case 11:return !!(f&U_UPPER);case 12:return 0;
    default:return 0;
    }
}
static wint_t wide_case(wint_t c,int upper,int utf8)
{
    if(c<=0x7f)return upper?(wint_t)toupper((int)c):(wint_t)tolower((int)c);
    if(!utf8 || c>0x10ffff)return c;
    const struct unicode_case *table=upper?unicode_upper:unicode_lower;
    size_t lo=0,hi=upper?COUNT_OF(unicode_upper):COUNT_OF(unicode_lower);
    while(lo<hi) {
        size_t mid=lo+(hi-lo)/2;
        if(c<table[mid].first)hi=mid;
        else if(c>table[mid].last)lo=mid+1;
        else return (wint_t)((int32_t)c+table[mid].delta);
    }
    return c;
}
int wcwidth(wchar_t wc)
{
    if(!wc)return 0;
    if(!kilons_locale_utf8() || (unsigned)wc<=0x7f)
        return iswprint((wint_t)wc)?1:-1;
    unsigned f=unicode_flags((wint_t)wc);
    if(f&U_ZERO)return 0;
    if(!(f&U_PRINT))return -1;
    return f&U_WIDE?2:1;
}
int wcswidth(const wchar_t *s,size_t n)
{
    int width=0;
    for(size_t i=0;i<n && s[i];i++) {
        int c=wcwidth(s[i]);
        if(c<0 || width>INT_MAX-c)return -1;
        width+=c;
    }
    return width;
}
#define WIDE_TEST(name,id) int name(wint_t c) { return wide_class(c,id,kilons_locale_utf8()); }
WIDE_TEST(iswalnum,1)
WIDE_TEST(iswalpha,2)
WIDE_TEST(iswblank,3)
WIDE_TEST(iswcntrl,4)
WIDE_TEST(iswdigit,5)
WIDE_TEST(iswgraph,6)
WIDE_TEST(iswlower,7)
WIDE_TEST(iswprint,8)
WIDE_TEST(iswpunct,9)
WIDE_TEST(iswspace,10)
WIDE_TEST(iswupper,11)
WIDE_TEST(iswxdigit,12)
#undef WIDE_TEST
wint_t towlower(wint_t c) { return wide_case(c,0,kilons_locale_utf8()); }
wint_t towupper(wint_t c) { return wide_case(c,1,kilons_locale_utf8()); }

static const char *const class_names[] = {
    "alnum", "alpha", "blank", "cntrl", "digit", "graph", "lower",
    "print", "punct", "space", "upper", "xdigit"
};

wctype_t wctype(const char *name)
{
    unsigned i;
    if (!name) return 0;
    for (i = 0; i < sizeof class_names / sizeof class_names[0]; ++i)
        if (!strcmp(name, class_names[i])) return i + 1;
    return 0;
}

int iswctype(wint_t c, wctype_t type)
{
    static int (*const functions[])(wint_t) = {
        iswalnum, iswalpha, iswblank, iswcntrl, iswdigit, iswgraph,
        iswlower, iswprint, iswpunct, iswspace, iswupper, iswxdigit
    };
    return type && type <= sizeof functions / sizeof functions[0] ? functions[type - 1](c) : 0;
}

wctrans_t wctrans(const char *name)
{
    if (!name) return 0;
    if (!strcmp(name, "tolower")) return 1;
    if (!strcmp(name, "toupper")) return 2;
    return 0;
}

wint_t towctrans(wint_t c, wctrans_t transform)
{
    if (transform == 1) return towlower(c);
    if (transform == 2) return towupper(c);
    return c;
}

size_t wcslcpy(wchar_t *restrict dst,const wchar_t *restrict src,size_t size)
{
    size_t n=wcslen(src);
    if(size) {
        size_t copy=n<size-1?n:size-1;
        for(size_t i=0;i<copy;i++)dst[i]=src[i];
        dst[copy]=0;
    }
    return n;
}

size_t wcslcat(wchar_t *restrict dst,const wchar_t *restrict src,size_t size)
{
    size_t d=0;
    while(d<size && dst[d])d++;
    size_t s=wcslen(src);
    if(d<size) {
        size_t copy=s<size-d-1?s:size-d-1;
        for(size_t i=0;i<copy;i++)dst[d+i]=src[i];
        dst[d+copy]=0;
    }
    return d+s;
}

wchar_t *wcpcpy(wchar_t *restrict d,const wchar_t *restrict s) {
    while((*d=*s)){++d;++s;}return d;
}
wchar_t *wcpncpy(wchar_t *restrict d,const wchar_t *restrict s,size_t n) {
    size_t i=0;while(i<n && s[i]){d[i]=s[i];++i;}
    wchar_t *end=d+i;while(i<n)d[i++]=0;
    return end;
}
size_t wcsnlen(const wchar_t *s,size_t n) {
    size_t i=0;while(i<n && s[i])++i;return i;
}
int wcsncasecmp_l(const wchar_t *a,const wchar_t *b,size_t n,locale_t l) {
    if(!kilons_locale_is_valid(l)){errno=EINVAL;return 0;}
    for(size_t i=0;i<n;i++) {
        wint_t x=towlower_l(a[i],l),y=towlower_l(b[i],l);
        if(x!=y)return x<y?-1:1;
        if(!a[i] || !b[i])break;
    }
    return 0;
}
int wcscasecmp_l(const wchar_t *a,const wchar_t *b,locale_t l) {
    return wcsncasecmp_l(a,b,(size_t)-1,l);
}
int wcsncasecmp(const wchar_t *a,const wchar_t *b,size_t n) {
    for(size_t i=0;i<n;i++) {
        wint_t x=towlower(a[i]),y=towlower(b[i]);
        if(x!=y)return x<y?-1:1;
        if(!a[i] || !b[i])break;
    }
    return 0;
}
int wcscasecmp(const wchar_t *a,const wchar_t *b) {return wcsncasecmp(a,b,(size_t)-1);}
int wcscoll_l(const wchar_t *a,const wchar_t *b,locale_t l) {
    if(!kilons_locale_is_valid(l)){errno=EINVAL;return 0;}
    return wcscmp(a,b);
}
size_t wcsxfrm_l(wchar_t *restrict a,const wchar_t *restrict b,size_t n,locale_t l) {
    if(!kilons_locale_is_valid(l)){errno=EINVAL;return 0;}
    return wcsxfrm(a,b,n);
}
size_t mbsnrtowcs(wchar_t *restrict dst,const char **restrict src,size_t bytes,
                  size_t n,mbstate_t *restrict ps) {
    const char *s=*src;size_t count=0;mbstate_t tmp=ps?*ps:0;
    mbstate_t *state=ps?ps:&tmp;
    while(bytes && (!dst || count<n)) {
        wchar_t wc;size_t k=mbrtowc(&wc,s,bytes,state);
        if(k==(size_t)-1){if(dst)*src=s;return k;}
        if(k==(size_t)-2){s+=bytes;if(dst)*src=s;return count;}
        if(!k){if(dst){dst[count]=0;*src=NULL;}return count;}
        if(dst)dst[count]=wc;
        s+=k;bytes-=k;count++;
    }
    if(dst)*src=s;
    return count;
}
size_t wcsnrtombs(char *restrict dst,const wchar_t **restrict src,size_t chars,
                  size_t n,mbstate_t *restrict ps) {
    const wchar_t *s=*src;size_t count=0;mbstate_t tmp=ps?*ps:0;
    mbstate_t *state=ps?ps:&tmp;
    while(chars) {
        char bytes[MB_LEN_MAX];size_t k=wcrtomb(bytes,*s,state);
        if(k==(size_t)-1){if(dst)*src=s;return k;}
        if(dst && k>n-count)break;
        if(dst)memcpy(dst+count,bytes,k);
        if(!*s){if(dst)*src=NULL;return count;}
        count+=k;s++;chars--;
    }
    if(dst)*src=s;
    return count;
}
