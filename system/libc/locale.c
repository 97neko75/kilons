#include <locale.h>
#include <langinfo.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "env.h"

#define LOCALE_MAGIC 0x4b4c4f43U

struct __kilons_locale {
    unsigned magic;
    int mask;
    int utf8;
    const char *names[LC_NUM];
    struct __kilons_locale *next;
};

static struct __kilons_locale *locale_objects;
static _Thread_local locale_t thread_locale;
static const char *category_name[LC_NUM] = {
    "C", "C", "C", "C", "C", "C"
};
static const char *environment_locale(int category);

static int valid_category(int category)
{
    return category >= LC_CTYPE && category < LC_NUM;
}

static int valid_name(const char *name)
{
    return name && (!strcmp(name, "C") || !strcmp(name, "POSIX") || !strcmp(name,"C.UTF-8") || !strcmp(name,"C.utf8"));
}

static int valid_environment(int category)
{
    return valid_name(environment_locale(category));
}

static int valid_object(locale_t locale)
{
    struct __kilons_locale *item;
    if (!locale || locale == LC_GLOBAL_LOCALE) return 1;
    for (item = locale_objects; item; item = item->next)
        if (item == locale && item->magic == LOCALE_MAGIC) return 1;
    return 0;
}

int kilons_locale_is_valid(locale_t locale)
{
    return valid_object(locale) && locale != (locale_t)0;
}

static const char *environment_locale(int category)
{
    static const char *const variables[LC_NUM] = {
        "LC_CTYPE", "LC_NUMERIC", "LC_TIME", "LC_COLLATE",
        "LC_MONETARY", "LC_MESSAGES"
    };
    const char *name = getenv("LC_ALL");
    if (name && *name) return name;
    name = getenv(variables[category]);
    if (name && *name) return name;
    name = getenv("LANG");
    return name && *name ? name : "C";
}

static const char *canonical_name(const char *name)
{
    return (!strcmp(name,"C.UTF-8") || !strcmp(name,"C.utf8"))?"C.UTF-8":"C";
}

int kilons_locale_utf8_l(locale_t locale)
{
    if(locale && locale!=LC_GLOBAL_LOCALE)return locale->utf8;
    return !strcmp(category_name[LC_CTYPE],"C.UTF-8");
}

int kilons_locale_utf8(void) { return kilons_locale_utf8_l(thread_locale); }
int kilons_mb_cur_max(void) { return kilons_locale_utf8()?4:1; }

char *setlocale(int category, const char *locale)
{
    static char combined[256];
    const char *names[LC_NUM];
    if(category!=LC_ALL && !valid_category(category)){errno=EINVAL;return NULL;}
    if(!locale) {
        if(category!=LC_ALL)return (char *)category_name[category];
        int same=1;
        for(int i=1;i<LC_NUM;i++)if(strcmp(category_name[0],category_name[i]))same=0;
        if(same)return (char *)category_name[0];
        static const char *const labels[LC_NUM]={
            "LC_CTYPE=","LC_NUMERIC=","LC_TIME=","LC_COLLATE=","LC_MONETARY=","LC_MESSAGES="
        };
        size_t pos=0;
        for(int i=0;i<LC_NUM;i++) {
            if(i)combined[pos++]=';';
            size_t len=strlen(labels[i]);memcpy(combined+pos,labels[i],len);pos+=len;
            len=strlen(category_name[i]);memcpy(combined+pos,category_name[i],len);pos+=len;
        }
        combined[pos]=0;return combined;
    }
    if(category==LC_ALL) {
        for(int i=0;i<LC_NUM;i++) {
            const char *name=*locale?locale:environment_locale(i);
            if(!valid_name(name)){errno=EINVAL;return NULL;}
            names[i]=canonical_name(name);
        }
        for(int i=0;i<LC_NUM;i++)category_name[i]=names[i];
        return setlocale(LC_ALL,NULL);
    }
    const char *name=*locale?locale:environment_locale(category);
    if(!valid_name(name)){errno=EINVAL;return NULL;}
    category_name[category]=canonical_name(name);
    return (char *)category_name[category];
}

static struct lconv c_locale = {
    ".", "", "", "", "", "", "", "", "", "",
    CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
    CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
    CHAR_MAX, CHAR_MAX
};

struct lconv *localeconv(void)
{
    return &c_locale;
}

locale_t newlocale(int mask, const char *name, locale_t base)
{
    struct __kilons_locale *locale;
    int allowed = LC_ALL_MASK;
    if ((mask & ~allowed) || !name || !valid_object(base)) {
        errno = EINVAL;
        return (locale_t)0;
    }
    if (*name) {
        if (!valid_name(name)) { errno = EINVAL; return (locale_t)0; }
    } else {
        for (int i = 0; i < LC_NUM; ++i) {
            if ((mask & (1 << i)) && !valid_environment(i)) {
                errno = EINVAL;
                return (locale_t)0;
            }
        }
    }
    locale = malloc(sizeof *locale);
    if (!locale) return (locale_t)0;
    locale->magic = LOCALE_MAGIC;
    locale->mask = mask | (base && base != LC_GLOBAL_LOCALE ? base->mask : 0);
    locale->utf8=base && base!=LC_GLOBAL_LOCALE?base->utf8:0;
    for(int i=0;i<LC_NUM;i++)
        locale->names[i]=base && base!=LC_GLOBAL_LOCALE?base->names[i]:"C";
    for(int i=0;i<LC_NUM;i++)if(mask&(1<<i))
        locale->names[i]=canonical_name(*name?name:environment_locale(i));
    if(mask & LC_CTYPE_MASK)
        locale->utf8=!strcmp(canonical_name(*name?name:environment_locale(LC_CTYPE)),"C.UTF-8");
    locale->next = locale_objects;
    locale_objects = locale;
    if (base && base != LC_GLOBAL_LOCALE) freelocale(base);
    return locale;
}

locale_t duplocale(locale_t base)
{
    struct __kilons_locale *locale;
    if (!base) { errno = EINVAL; return (locale_t)0; }
    if (base == LC_GLOBAL_LOCALE || !base) {
        locale = malloc(sizeof *locale);
        if (!locale) return (locale_t)0;
        locale->magic = LOCALE_MAGIC;
        locale->mask = LC_ALL_MASK;
        locale->utf8 = kilons_locale_utf8_l(LC_GLOBAL_LOCALE);
        for(int i=0;i<LC_NUM;i++)locale->names[i]=category_name[i];
        locale->next = locale_objects;
        locale_objects = locale;
        return locale;
    }
    if (!valid_object(base)) {
        errno = EINVAL;
        return (locale_t)0;
    }
    locale = malloc(sizeof *locale);
    if (!locale) return (locale_t)0;
    locale->magic = LOCALE_MAGIC;
    locale->mask = base->mask;
    locale->utf8 = base->utf8;
    for(int i=0;i<LC_NUM;i++)locale->names[i]=base->names[i];
    locale->next = locale_objects;
    locale_objects = locale;
    return locale;
}

void freelocale(locale_t locale)
{
    struct __kilons_locale **link = &locale_objects;
    if (!locale || locale == LC_GLOBAL_LOCALE) return;
    while (*link && *link != locale) link = &(*link)->next;
    if (!*link || (*link)->magic != LOCALE_MAGIC) {
        errno = EINVAL;
        return;
    }
    *link = locale->next;
    locale->magic = 0;
    free(locale);
}

locale_t uselocale(locale_t locale)
{
    locale_t previous = thread_locale ? thread_locale : LC_GLOBAL_LOCALE;
    if (!locale) return previous;
    if (!valid_object(locale)) {
        errno = EINVAL;
        return (locale_t)0;
    }
    thread_locale = locale == LC_GLOBAL_LOCALE ? (locale_t)0 : locale;
    return previous;
}

const char *getlocalename_l(int category,locale_t locale)
{
    static _Thread_local char combined[256];
    if((category!=LC_ALL && !valid_category(category)) ||
       !kilons_locale_is_valid(locale)){errno=EINVAL;return NULL;}
    if(locale==LC_GLOBAL_LOCALE)return setlocale(category,NULL);
    if(category!=LC_ALL)return locale->names[category];
    int same=1;
    for(int i=1;i<LC_NUM;i++)if(strcmp(locale->names[0],locale->names[i]))same=0;
    if(same)return locale->names[0];
    static const char *const labels[LC_NUM]={
        "LC_CTYPE=","LC_NUMERIC=","LC_TIME=","LC_COLLATE=","LC_MONETARY=","LC_MESSAGES="
    };
    size_t pos=0;
    for(int i=0;i<LC_NUM;i++) {
        if(i)combined[pos++]=';';
        size_t len=strlen(labels[i]);memcpy(combined+pos,labels[i],len);pos+=len;
        len=strlen(locale->names[i]);memcpy(combined+pos,locale->names[i],len);pos+=len;
    }
    combined[pos]=0;return combined;
}

static const char *const day_abbr[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char *const day_full[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *const month_abbr[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
static const char *const month_full[12] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

char *nl_langinfo(nl_item item)
{
    static const char *const fixed[] = {
        "", "ANSI_X3.4-1968", "%a %b %e %H:%M:%S %Y", "%m/%d/%y",
        "%H:%M:%S", "%I:%M:%S %p", "AM", "PM", ".", "", "^[yY]", "^[nN]", ""
    };
    if(item==CODESET && kilons_locale_utf8())return (char *)"UTF-8";
    if (item >= CODESET && item <= CRNCYSTR) return (char *)fixed[item - CODESET + 1];
    if (item >= ABDAY_1 && item <= ABDAY_7) return (char *)day_abbr[item - ABDAY_1];
    if (item >= DAY_1 && item <= DAY_7) return (char *)day_full[item - DAY_1];
    if (item >= ABMON_1 && item <= ABMON_12) return (char *)month_abbr[item - ABMON_1];
    if (item >= MON_1 && item <= MON_12) return (char *)month_full[item - MON_1];
    if (item >= ERA && item <= NOSTR) {
        static const char *const optional[] = {"", "", "", "", "", "yes", "no"};
        return (char *)optional[item - ERA];
    }
    errno = EINVAL;
    return (char *)"";
}

char *nl_langinfo_l(nl_item item, locale_t locale)
{
    if (!kilons_locale_is_valid(locale)) { errno = EINVAL; return (char *)""; }
    if(item==CODESET && kilons_locale_utf8_l(locale))return (char *)"UTF-8";
    if(item==CODESET)return (char *)"ANSI_X3.4-1968";
    return nl_langinfo(item);
}
