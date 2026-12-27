#include "../libc/unistd.h"
#include "../../kernel/include/kilons/version.h"
/* A successful execve replaces this image with /bin/second. */
int main(void) {
    char *argv[]={"second","from-execve",0};
    char *envp[]={"KILONS=" KILONS_VERSION_STRING,0};
    int rc=execve("/bin/second",argv,envp);
    (void)rc;
    _exit(76);
}
