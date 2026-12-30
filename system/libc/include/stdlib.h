#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_STDLIB_H
#define KILONS_STDLIB_H

#include <stddef.h>
#include "bits/env.h"

#define RAND_MAX 2147483647
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
int kilons_mb_cur_max(void);
#define MB_CUR_MAX ((size_t)kilons_mb_cur_max())

void *malloc(size_t);
void *aligned_alloc(size_t,size_t);
int posix_memalign(void **,size_t,size_t);
void *calloc(size_t,size_t);
void *realloc(void *,size_t);
void *reallocarray(void *,size_t,size_t);
void free(void *);
int system(const char *);
int atexit(void (*)(void));
int at_quick_exit(void (*)(void));
__attribute__((noreturn)) void quick_exit(int);
__attribute__((noreturn)) void exit(int);
__attribute__((noreturn)) void _Exit(int);
__attribute__((noreturn)) void abort(void);
long double strtold(const char *__restrict,char **__restrict);
double strtod(const char *__restrict,char **__restrict);
float strtof(const char *__restrict,char **__restrict);
double atof(const char *);
long strtol(const char *__restrict,char **__restrict,int);
unsigned long strtoul(const char *__restrict,char **__restrict,int);
long long strtoll(const char *__restrict,char **__restrict,int);
unsigned long long strtoull(const char *__restrict,char **__restrict,int);
int atoi(const char *);
long atol(const char *);
long long atoll(const char *);
int rand(void);
void srand(unsigned);
int getsubopt(char **__restrict,char *const *__restrict,char **__restrict);
int mblen(const char *,size_t);
int mbtowc(wchar_t *__restrict,const char *__restrict,size_t);
int wctomb(char *,wchar_t);
size_t mbstowcs(wchar_t *__restrict,const char *__restrict,size_t);
size_t wcstombs(char *__restrict,const wchar_t *__restrict,size_t);
int abs(int);
long labs(long);
long long llabs(long long);
typedef struct { int quot,rem; } div_t;
typedef struct { long quot,rem; } ldiv_t;
typedef struct { long long quot,rem; } lldiv_t;
div_t div(int,int);
ldiv_t ldiv(long,long);
lldiv_t lldiv(long long,long long);
void *bsearch(const void *,const void *,size_t,size_t,int (*)(const void *,const void *));
void qsort(void *,size_t,size_t,int (*)(const void *,const void *));
void qsort_r(void *,size_t,size_t,int (*)(const void *,const void *,void *),void *);
char *realpath(const char *__restrict,char *__restrict);
int mkstemp(char *);
int mkostemp(char *,int);
char *mkdtemp(char *);
int posix_openpt(int);
int grantpt(int);
int unlockpt(int);
char *ptsname(int);
int ptsname_r(int,char *,size_t);

#endif

#ifdef __cplusplus
}
#endif
