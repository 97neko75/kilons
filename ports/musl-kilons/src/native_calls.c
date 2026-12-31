#include "native.h"
#include <errno.h>
long k_syscall3(long n,long a,long b,long c) {return kilons_raw(n,a,b,c,0,0,0);}
long k_syscall6(long n,long a,long b,long c,long d,long e,long f) {return kilons_raw(n,a,b,c,d,e,f);}
long k_posix_result(long r) {if(r<0 && r>=-4095){errno=-r;return -1;}return r;}
