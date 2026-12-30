#include <pthread.h>

/* Hosted formatting tests use the host's streams and do not cancel threads. */
static _Thread_local struct __kilons_cleanup *top;
void __kilons_cleanup_push(struct __kilons_cleanup *record)
{
    record->previous=top;
    top=record;
}
void __kilons_cleanup_pop(struct __kilons_cleanup *record,int execute)
{
    if(top==record)top=record->previous;
    if(execute && record->fn)record->fn(record->arg);
}
