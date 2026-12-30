#include <ctype.h>
#include <strings.h>

/* POSIX case-insensitive comparisons use unsigned bytes with the current locale. */
int strncasecmp(const char *a,const char *b,size_t n)
{
    while(n--) {
        unsigned char x=(unsigned char)*a++, y=(unsigned char)*b++;
        int dx=tolower(x), dy=tolower(y);
        if(dx!=dy || !x || !y)return dx-dy;
    }
    return 0;
}
int strcasecmp(const char *a,const char *b)
{
    return strncasecmp(a,b,(size_t)-1);
}

#include <locale.h>
#include <errno.h>
#include "locale_internal.h"
int strncasecmp_l(const char *a,const char *b,size_t n,locale_t l) {
    if(!kilons_locale_is_valid(l)){errno=EINVAL;return 0;}
    /* ASCII case folding is common to the supported locales. */
    return strncasecmp(a,b,n);
}
int strcasecmp_l(const char *a,const char *b,locale_t l) {
    return strncasecmp_l(a,b,(size_t)-1,l);
}
