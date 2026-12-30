#ifndef KILONS_SDK_STDDEF_H
#define KILONS_SDK_STDDEF_H
#ifdef __TINYC__
typedef __SIZE_TYPE__ size_t;
typedef __PTRDIFF_TYPE__ ptrdiff_t;
#ifndef __cplusplus
typedef __WCHAR_TYPE__ wchar_t;
#endif
#ifndef NULL
#define NULL ((void *)0)
#endif
#define offsetof(type, member) ((size_t)&((type *)0)->member)
#else
#include_next <stddef.h>
#endif
#endif
