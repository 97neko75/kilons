#include <inttypes.h>
#include <stdlib.h>
#include <wchar.h>
intmax_t imaxabs(intmax_t x) { return x<0?-x:x; }
imaxdiv_t imaxdiv(intmax_t n,intmax_t d) { return (imaxdiv_t){n/d,n%d}; }
intmax_t strtoimax(const char *restrict s,char **restrict end,int base) { return strtol(s,end,base); }
uintmax_t strtoumax(const char *restrict s,char **restrict end,int base) { return strtoul(s,end,base); }
intmax_t wcstoimax(const wchar_t *restrict s,wchar_t **restrict end,int base) { return wcstol(s,end,base); }
uintmax_t wcstoumax(const wchar_t *restrict s,wchar_t **restrict end,int base) { return wcstoul(s,end,base); }
