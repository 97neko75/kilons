#ifndef KILONS_LOCALE_INTERNAL_H
#define KILONS_LOCALE_INTERNAL_H
#include <locale.h>
#include <stdio.h>
int kilons_locale_is_valid(locale_t);
int kilons_locale_utf8(void);
int kilons_locale_utf8_l(locale_t);
int kilons_mb_cur_max(void);
int kilons_unget_bytes(const unsigned char *,size_t,FILE *);
#endif
