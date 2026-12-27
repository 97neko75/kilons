/* Linux-only test doubles for running the real user entry code at CPL3.
 * The kernel supplies a 16-byte-aligned process stack. No kilons interrupts
 * may be issued by this test binary on the host. */
#include <stddef.h>
#include "../kernel/include/kilons/version.h"

char **environ;
static _Noreturn void native_exit(int status)
{
    __asm__ volatile("syscall" :: "a"(60L),"D"((long)status) : "rcx","r11","memory");
    __builtin_unreachable();
}
_Noreturn void _exit(int status) { native_exit(status); }
_Noreturn void exit(int status) { native_exit(status); }

static int equal(const char *a,const char *b)
{
    if(!a || !b)return 0;
    while(*a && *a==*b){a++;b++;}
    return *a==*b;
}
int execve(const char *path,char *const argv[],char *const envp[])
{
    if(!equal(path,"/bin/second") || !argv || !equal(argv[0],"second") ||
       !equal(argv[1],"from-execve") || argv[2] || !envp ||
       !equal(envp[0],"KILONS=" KILONS_VERSION_STRING) || envp[1])
        native_exit(1);
    native_exit(0);
}
