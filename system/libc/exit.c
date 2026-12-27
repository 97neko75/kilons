#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

void k_run_exit_handlers(void);

_Noreturn void exit(int status)
{
    k_run_exit_handlers();
    (void)fflush(NULL);
    _exit(status);
}
