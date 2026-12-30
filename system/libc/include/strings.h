#ifndef KILONS_STRINGS_H
#define KILONS_STRINGS_H
#include <stddef.h>
#include <locale.h>
#ifdef __cplusplus
extern "C" {
#endif
int strcasecmp_l(const char *,const char *,locale_t);
int strncasecmp_l(const char *,const char *,size_t,locale_t);
int strcasecmp(const char *,const char *);
int strncasecmp(const char *,const char *,size_t);
#ifdef __cplusplus
}
#endif
#endif
