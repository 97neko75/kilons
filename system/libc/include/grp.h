#ifndef KILONS_GRP_H
#define KILONS_GRP_H
#include <sys/types.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
struct group {char *gr_name,*gr_passwd;gid_t gr_gid;char **gr_mem;};
struct group *getgrnam(const char *);
struct group *getgrgid(gid_t);
int getgrnam_r(const char *__restrict,struct group *__restrict,char *__restrict,size_t,struct group **__restrict);
int getgrgid_r(gid_t,struct group *,char *,size_t,struct group **);
void setgrent(void);
void endgrent(void);
struct group *getgrent(void);
#ifdef __cplusplus
}
#endif
#endif
