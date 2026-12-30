#include <uchar.h>
#include <stdint.h>
#include <errno.h>

/* The high byte distinguishes a pending surrogate from the UTF-8 prefix
 * stored by mbrtowc. A state belongs to one conversion direction at a time. */
#define PENDING 0xff000000U
static size_t invalid(mbstate_t *state)
{
    *state=0;errno=EILSEQ;return (size_t)-1;
}

size_t mbrtoc32(char32_t *restrict out,const char *restrict input,size_t n,
               mbstate_t *restrict state)
{
    static _Thread_local mbstate_t implicit;
    mbstate_t *s=state?state:&implicit;
    wchar_t value=0;
    size_t result=mbrtowc(&value,input,n,s);
    if(result!=(size_t)-1 && result!=(size_t)-2 && out)*out=(char32_t)value;
    return result;
}

size_t mbrtoc16(char16_t *restrict out,const char *restrict input,size_t n,
               mbstate_t *restrict state)
{
    static _Thread_local mbstate_t implicit;
    mbstate_t *s=state?state:&implicit;
    if((*s&0xff000000U)==PENDING) {
        if(out)*out=(char16_t)(*s&0xffffU);
        *s=0;return (size_t)-3;
    }
    wchar_t value=0;
    size_t result=mbrtowc(&value,input,n,s);
    if(result==(size_t)-1 || result==(size_t)-2)return result;
    unsigned c=(unsigned)value;
    if(c>0x10ffffU || (c>=0xd800 && c<=0xdfff))return invalid(s);
    if(c>=0x10000U) {
        c-=0x10000U;
        if(out)*out=(char16_t)(0xd800U+(c>>10));
        *s=PENDING|(0xdc00U+(c&0x3ffU));
    } else if(out)*out=(char16_t)c;
    return result;
}

size_t c32rtomb(char *restrict out,char32_t value,mbstate_t *restrict state)
{
    static _Thread_local mbstate_t implicit;
    mbstate_t *s=state?state:&implicit;
    char buffer[8];
    if(!out){out=buffer;value=0;*s=0;}
    if((uint32_t)value>0x10ffffU || (value>=0xd800 && value<=0xdfff))
        return invalid(s);
    return wcrtomb(out,(wchar_t)value,s);
}

size_t c16rtomb(char *restrict out,char16_t value,mbstate_t *restrict state)
{
    static _Thread_local mbstate_t implicit;
    mbstate_t *s=state?state:&implicit;
    char buffer[8];
    if(!out){out=buffer;value=0;*s=0;}
    if((*s&0xff000000U)==PENDING) {
        unsigned high=*s&0xffffU;
        *s=0;
        if(value<0xdc00 || value>0xdfff || high<0xd800 || high>0xdbff)
            return invalid(s);
        return wcrtomb(out,(wchar_t)(0x10000U+((high-0xd800U)<<10)+(value-0xdc00U)),s);
    }
    if(*s)return invalid(s);
    if(value>=0xd800 && value<=0xdbff) {
        *s=PENDING|value;return 0;
    }
    if(value>=0xdc00 && value<=0xdfff)return invalid(s);
    return wcrtomb(out,(wchar_t)value,s);
}
