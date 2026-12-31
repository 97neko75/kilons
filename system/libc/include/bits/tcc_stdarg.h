#ifndef KILONS_TCC_STDARG_H
#define KILONS_TCC_STDARG_H
#include <bits/tcc_va_type.h>
typedef __kilons_tcc_va_list_struct __va_list_struct;
#ifndef __DEFINED_va_list
typedef __kilons_tcc_va_list va_list;
#define __DEFINED_va_list
#endif
void __va_start(__va_list_struct *, void *);
void *__va_arg(__va_list_struct *, int, int, int);
#define va_start(ap,last) __va_start(ap, __builtin_frame_address(0))
#define va_arg(ap,type) (*(type *)__va_arg(ap, __builtin_va_arg_types(type), sizeof(type), __alignof__(type)))
#define va_copy(dest,src) (*(dest) = *(src))
#define va_end(ap) ((void)0)
#endif
