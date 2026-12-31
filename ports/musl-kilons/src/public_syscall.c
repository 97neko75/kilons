#include "native.h"
#include <errno.h>
#include <stdarg.h>
long syscall(long number,...)
{
    va_list ap;
    va_start(ap,number);
    long a=va_arg(ap,long),b=va_arg(ap,long),c=va_arg(ap,long);
    long d=va_arg(ap,long),e=va_arg(ap,long),f=va_arg(ap,long);
    va_end(ap);
    long r=kilons_raw(number,a,b,c,d,e,f);
    if(r<0 && r>=-4095){errno=-r;return -1;}
    return r;
}
