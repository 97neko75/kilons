#define __SYSCALL_LL_E(x) (x)
#define __SYSCALL_LL_O(x) (x)
hidden long __kilons_syscall(long,long,long,long,long,long,long);
static inline long __syscall0(long n) { return __kilons_syscall(n,0,0,0,0,0,0); }
static inline long __syscall1(long n,long a) { return __kilons_syscall(n,a,0,0,0,0,0); }
static inline long __syscall2(long n,long a,long b) { return __kilons_syscall(n,a,b,0,0,0,0); }
static inline long __syscall3(long n,long a,long b,long c) { return __kilons_syscall(n,a,b,c,0,0,0); }
static inline long __syscall4(long n,long a,long b,long c,long d) { return __kilons_syscall(n,a,b,c,d,0,0); }
static inline long __syscall5(long n,long a,long b,long c,long d,long e) { return __kilons_syscall(n,a,b,c,d,e,0); }
static inline long __syscall6(long n,long a,long b,long c,long d,long e,long f) { return __kilons_syscall(n,a,b,c,d,e,f); }
#define IPC_64 0
