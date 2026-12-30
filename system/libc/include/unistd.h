#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_PUBLIC_UNISTD_H
#define KILONS_PUBLIC_UNISTD_H
#include <stddef.h>
#include "sys/types.h"
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define SEEK_DATA 3
#define SEEK_HOLE 4
ssize_t read(int,void *,size_t);
ssize_t write(int,const void *,size_t);
ssize_t pread(int,void *,size_t,off_t);
ssize_t pwrite(int,const void *,size_t,off_t);
extern char **environ;
extern char *optarg;
extern int opterr,optind,optopt;
int getopt(int,char *const [],const char *);
int close(int);
#define POSIX_CLOSE_RESTART 0
int posix_close(int,int);
#define GETENTROPY_MAX 256
int getentropy(void *,size_t);
void sync(void);
int fsync(int);
int fdatasync(int);
#define F_ULOCK 0
#define F_LOCK 1
#define F_TLOCK 2
#define F_TEST 3
int lockf(int, int, off_t);
int isatty(int);
char *ttyname(int);
int ttyname_r(int,char *,size_t);
char *getlogin(void);
int getlogin_r(char *,size_t);
pid_t tcgetpgrp(int);
int tcsetpgrp(int,pid_t);
pid_t fork(void);
pid_t _Fork(void);
pid_t vfork(void) __attribute__((returns_twice));
pid_t getpid(void);
pid_t getppid(void);
pid_t getpgrp(void);
pid_t getpgid(pid_t);
int setpgid(pid_t,pid_t);
pid_t getsid(pid_t);
pid_t setsid(void);
int pipe(int [2]);
int dup(int);
int dup2(int,int);
off_t lseek(int,off_t,int);
int fchdir(int);
int access(const char *,int);
int faccessat(int,const char *,int,int);
int chown(const char *,uid_t,gid_t);
int lchown(const char *,uid_t,gid_t);
int fchown(int,uid_t,gid_t);
int fchownat(int,const char *,uid_t,gid_t,int);
int link(const char *,const char *);
int linkat(int,const char *,int,const char *,int);
int unlinkat(int,const char *,int);
int dup3(int,int,int);
int pipe2(int [2],int);
int setuid(uid_t);
int seteuid(uid_t);
int setgid(gid_t);
int setegid(gid_t);
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
int getresuid(uid_t *,uid_t *,uid_t *);
int getresgid(gid_t *,gid_t *,gid_t *);
int setresuid(uid_t,uid_t,uid_t);
int setresgid(gid_t,gid_t,gid_t);
int getgroups(int,gid_t []);
#define F_OK 0
#define R_OK 4
#define W_OK 2
#define X_OK 1
int chdir(const char *);
char *getcwd(char *,size_t);
int symlinkat(const char *,int,const char *);
ssize_t readlinkat(int,const char *,char *,size_t);
int symlink(const char *,const char *);
ssize_t readlink(const char *,char *,size_t);
int unlink(const char *);
int rmdir(const char *);
int truncate(const char *,off_t);
int ftruncate(int,off_t);
int execve(const char *,char *const [],char *const []);
int fexecve(int,char *const [],char *const []);
int execv(const char *,char *const []);
int execl(const char *,const char *,...);
int execle(const char *,const char *,...);
int execlp(const char *,const char *,...);
int execvp(const char *,char *const []);
void _exit(int) __attribute__((noreturn));
int pause(void);
unsigned sleep(unsigned);
unsigned alarm(unsigned);

/* Names accepted by the runtime configuration queries. */
enum { _SC_ARG_MAX=1,_SC_CHILD_MAX,_SC_CLK_TCK,_SC_OPEN_MAX,_SC_PAGESIZE,
       _SC_HOST_NAME_MAX,_SC_IOV_MAX,_SC_VERSION,_SC_THREAD_THREADS_MAX,
       _SC_THREADS,_SC_JOB_CONTROL,_SC_SAVED_IDS,_SC_MAPPED_FILES,_SC_MONOTONIC_CLOCK,
       _SC_NGROUPS_MAX,_SC_ATEXIT_MAX };
#define _SC_PAGE_SIZE _SC_PAGESIZE
enum { _PC_LINK_MAX=1,_PC_MAX_CANON,_PC_MAX_INPUT,_PC_NAME_MAX,_PC_PATH_MAX,
       _PC_PIPE_BUF,_PC_CHOWN_RESTRICTED,_PC_NO_TRUNC,_PC_VDISABLE };
enum { _CS_PATH=1 };
long sysconf(int);
long pathconf(const char *,int);
long fpathconf(int,int);
size_t confstr(int,char *,size_t);
int gethostname(char *,size_t);
#endif

#ifdef __cplusplus
}
#endif
