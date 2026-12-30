#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

_Thread_local int errno;

/* The stream tests run on one thread. Keep host pthread symbols untouched. */
int pthread_mutex_lock(pthread_mutex_t *m) { m->depth++;return 0; }
int pthread_mutex_trylock(pthread_mutex_t *m) { return pthread_mutex_lock(m); }
int pthread_mutex_unlock(pthread_mutex_t *m) {
    assert(m->depth);m->depth--;return 0;
}
int pthread_setcancelstate(int state,int *old) {
    (void)state;if(old)*old=PTHREAD_CANCEL_ENABLE;return 0;
}
int main(void) {
    char data[8]="abc",*result=NULL;
    size_t size=0;
    FILE *f=fmemopen(data,sizeof data,"a+");
    assert(f && fseek(f,0,SEEK_SET)==0);
    assert(fwrite("d",1,1,f)==1 && fflush(f)==0 && fclose(f)==0);
    assert(strcmp(data,"abcd")==0);
    f=fmemopen(data,sizeof data,"r");
    assert(f && fgetc(f)=='a' && fseek(f,-1,SEEK_END)==0);
    assert(fgetc(f)==data[7] && fclose(f)==0);
    f=open_memstream(&result,&size);
    assert(f && fwrite("abc",1,3,f)==3);
    assert(fseek(f,7,SEEK_SET)==0 && fwrite("z",1,1,f)==1);
    assert(fflush(f)==0 && size==8 && !memcmp(result,"abc\0\0\0\0z",8));
    assert(fclose(f)==0);free(result);
    f=fmemopen(data,2,"w");
    assert(f && fwrite("abcd",1,4,f)==2 && ferror(f) && errno==ENOSPC);
    assert(fclose(f)==0);
    assert(!fmemopen(data,0,"r") && errno==EINVAL);
    static const char message[]="KILONS memory streams, append, seek and bounds PASS\n";
    write(1,message,sizeof message-1);
    return 0;
}
