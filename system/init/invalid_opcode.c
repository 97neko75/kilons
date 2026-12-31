#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
/* User-mode #UD exception isolation test; not reached beyond ud2. */
int main(void) {
    __asm__ volatile("ud2");
    _exit(99);
}
