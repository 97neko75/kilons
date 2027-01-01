/* Check Issue 8 XSI declarations without enabling GNU extensions. */
#define _XOPEN_SOURCE 800
#include <stdlib.h>
#include <unistd.h>

#ifdef _GNU_SOURCE
#error XSI declaration test must not use GNU extensions
#endif

static int (*volatile get_uid)(uid_t *, uid_t *, uid_t *) = getresuid;
static int (*volatile get_gid)(gid_t *, gid_t *, gid_t *) = getresgid;
static int (*volatile set_uid)(uid_t, uid_t, uid_t) = setresuid;
static int (*volatile set_gid)(gid_t, gid_t, gid_t) = setresgid;
static int (*volatile pty_name)(int, char *, size_t) = ptsname_r;

int main(void)
{
    return !get_uid || !get_gid || !set_uid || !set_gid || !pty_name;
}
