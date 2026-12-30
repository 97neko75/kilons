#include <stdio.h>
#include <stdlib.h>
void __assert_fail(const char *expr,const char *file,unsigned line,const char *function)
{
    fprintf(stderr,"%s:%u: %s: assertion '%s' failed\n",file,line,function,expr);
    abort();
}
