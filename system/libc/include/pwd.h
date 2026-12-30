#ifndef KILONS_PWD_H
#define KILONS_PWD_H
#include <sys/types.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
struct passwd {
    char *pw_name,*pw_passwd;
    uid_t pw_uid;gid_t pw_gid;
    char *pw_gecos,*pw_dir,*pw_shell;
};
struct passwd *getpwnam(const char *);
struct passwd *getpwuid(uid_t);
int getpwnam_r(const char *__restrict,struct passwd *__restrict,char *__restrict,size_t,struct passwd **__restrict);
int getpwuid_r(uid_t,struct passwd *,char *,size_t,struct passwd **);
void setpwent(void);
void endpwent(void);
struct passwd *getpwent(void);
#ifdef __cplusplus
}
#endif
#endif
