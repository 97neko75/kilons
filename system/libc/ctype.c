#include <ctype.h>
#include <errno.h>
#include "locale_internal.h"

int isupper(int c) { return c>='A' && c<='Z'; }
int islower(int c) { return c>='a' && c<='z'; }
int isalpha(int c) { return islower(c) || isupper(c); }
int isdigit(int c) { return c>='0' && c<='9'; }
int isalnum(int c) { return isalpha(c) || isdigit(c); }
int isascii(int c) { return c>=0 && c<=127; }
int isblank(int c) { return c==' ' || c=='\t'; }
int iscntrl(int c) { return (c>=0 && c<32) || c==127; }
int isgraph(int c) { return c>=33 && c<=126; }
int isprint(int c) { return c>=32 && c<=126; }
int ispunct(int c) { return isgraph(c) && !isalnum(c); }
int isspace(int c) { return c==' ' || (c>='\t' && c<='\r'); }
int isxdigit(int c) { return isdigit(c) || (c>='A' && c<='F') || (c>='a' && c<='f'); }
int toascii(int c) { return c&127; }
int tolower(int c) { return isupper(c)?c+('a'-'A'):c; }
int toupper(int c) { return islower(c)?c-('a'-'A'):c; }

#define CTYPE_LOCALE(name) \
int name##_l(int c,locale_t locale) { \
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return 0;} \
    return name(c); \
}
CTYPE_LOCALE(isalnum)
CTYPE_LOCALE(isalpha)
CTYPE_LOCALE(isblank)
CTYPE_LOCALE(iscntrl)
CTYPE_LOCALE(isdigit)
CTYPE_LOCALE(isgraph)
CTYPE_LOCALE(islower)
CTYPE_LOCALE(isprint)
CTYPE_LOCALE(ispunct)
CTYPE_LOCALE(isspace)
CTYPE_LOCALE(isupper)
CTYPE_LOCALE(isxdigit)
#undef CTYPE_LOCALE

int tolower_l(int c,locale_t locale)
{
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return c;}
    return tolower(c);
}

int toupper_l(int c,locale_t locale)
{
    if(!kilons_locale_is_valid(locale)){errno=EINVAL;return c;}
    return toupper(c);
}
