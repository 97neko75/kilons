#ifndef KILONS_SYSCALL_INTERNAL_H
#define KILONS_SYSCALL_INTERNAL_H
long k_syscall3(long nr,long a,long b,long c);
long k_syscall6(long nr,long a,long b,long c,long d,long e,long f);
long k_posix_result(long value);
#endif
