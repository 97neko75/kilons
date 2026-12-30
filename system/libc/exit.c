#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

void k_run_exit_handlers(void);
void k_run_thread_exit_handlers(void);
extern void (**__kilons_fini_list)(void);
extern void (*__fini_array_start[])(void) __attribute__((weak));
extern void (*__fini_array_end[])(void) __attribute__((weak));
extern void (*__dtors_start[])(void) __attribute__((weak));
extern void (*__dtors_end[])(void) __attribute__((weak));

_Noreturn void exit(int status)
{
    k_run_thread_exit_handlers();
    k_run_exit_handlers();
    if(__kilons_fini_list)
        for(void (**fn)(void)=__kilons_fini_list;*fn;fn++)(*fn)();
    else if(__fini_array_start && __fini_array_end)
        for(void (**fn)(void)=__fini_array_end;fn>__fini_array_start;)(*--fn)();
    if(!__kilons_fini_list && __dtors_start && __dtors_end)
        for(void (**fn)(void)=__dtors_start;fn<__dtors_end;fn++)
            if(*fn && (unsigned long)*fn!=(unsigned long)-1)(*fn)();
    (void)fflush(NULL);
    _exit(status);
}
