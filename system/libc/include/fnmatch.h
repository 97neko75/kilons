#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_FNMATCH_H
#define KILONS_FNMATCH_H
#define FNM_NOMATCH 1
#define FNM_PATHNAME 1
#define FNM_NOESCAPE 2
#define FNM_PERIOD 4
#define FNM_CASEFOLD 8
int fnmatch(const char *,const char *,int);
#endif

#ifdef __cplusplus
}
#endif
