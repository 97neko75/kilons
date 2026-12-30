#ifndef KILONS_TOYBOX_TOYS_H
#define KILONS_TOYBOX_TOYS_H
/* Port boundary for selected Toybox applets. All OS interfaces are POSIX. */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>
#include "src/lib/toyflags.h"
#define CFG_TOYBOX 1
#define CFG_TOYBOX_FREE 1
#define CFG_TOYBOX_HELP 1
#define CFG_TOYBOX_HELP_DASHDASH 1
#define CFG_TOYBOX_DEBUG 0
#define CFG_TOYBOX_FLOAT 0
#define CFG_TOYBOX_NORECURSE 1
#define CFG_TOYBOX_FORK 1
#define CFG_TOYBOX_SUID 0
#define CFG_TOYBOX_ZHELP 0
#define GLOBALS(...)
#define ARRAY_LEN(a) (sizeof(a)/sizeof(*(a)))
#define FLAG(x) (!!(toys.optflags&FLAG_##x))
#define FLAGS_NODASH (1LL<<63)
#define WARN_ONLY (1<<31)
#define LOOPFILES_ANYWAY (1<<30)
#define minof(a,b) ({typeof(a) aa=(a); typeof(b) bb=(b); aa<bb?aa:bb;})
#define maxof(a,b) ({typeof(a) aa=(a); typeof(b) bb=(b); aa>bb?aa:bb;})
typedef double FLOAT;
struct arg_list { struct arg_list *next; char *arg; };
struct double_list { struct double_list *next,*prev; char *data; };
struct toy_list { char *name; void (*toy_main)(void); char *options; unsigned flags; const char *help; };
struct toy_context {
  struct toy_list *which;
  char **argv, **optargs;
  unsigned long long optflags;
  int optc;
  short toycount;
  char exitval, wasroot;
  sigjmp_buf *rebound;
  struct arg_list *xexit;
  void *stacktop;
  int envc;
  short old_umask, signal, signalfd;
};
extern char **environ;
int wcwidth(wchar_t);
extern struct toy_context toys;
extern union global_union this;
extern char toybuf[4096], libbuf[4096];
extern const char *toybox_version;
#include "globals.h"
#include "flags.h"
void get_optflags(void);
void check_help(char **);
void show_help(int);
void error_msg(char *,...);
void perror_msg(char *,...);
_Noreturn void error_exit(char *,...);
_Noreturn void perror_exit(char *,...);
_Noreturn void help_exit(char *,...);
void error_msg_raw(char *);
void perror_msg_raw(char *);
_Noreturn void error_exit_raw(char *);
_Noreturn void perror_exit_raw(char *);
ssize_t readall(int,void *,size_t);
ssize_t writeall(int,void *,size_t);
off_t lskip(int,off_t);
long long estrtol(char *,char **,int);
long long xstrtol(char *,char **,int);
long long atolx(char *);
int stridx(char *,char);
int utf8towc(unsigned *,char *,unsigned);
char *chomp(char *);
int unescape(char);
int unescape2(char *,char **,int);
char *strend(char *,char *);
int strstart(char **,char *);
int same_file(struct stat *,struct stat *);
void loopfiles_rw(char **,int,int,void (*)(int,char *));
void loopfiles(char **,void (*)(int,char *));
void loopfiles_lines(char **,void (*)(char **,long));
void do_lines(int,char,void (*)(char **,long));
void base64_init(char *);
_Noreturn void _xexit(void);
_Noreturn void xexit(void);
void *xmalloc(long);
void *xzalloc(long);
void *xrealloc(void *,long);
char *xstrndup(char *,long);
char *xstrdup(char *);
void xferror(FILE *);
void xprintf(char *,...);
void xputsl(char *,int);
void xputsn(char *);
void xputs(char *);
void xputc(char);
int xnotstdio(int);
int xdup(int);
void xclose(int);
int xopen_stdio(char *,int);
int xcreate_stdio(char *,int,int);
FILE *xfdopen(int,char *);
FILE *xfopen(char *,char *);
size_t xread(int,void *,size_t);
void xwrite(int,void *,size_t);
long xparsetime(char *,long,long *);
long long xparsemillitime(char *);
void xparsetimespec(char *,struct timespec *);
void xsignal_flags(int,void *,int);
void xsignal(int,void *);
char *xgetdelim(FILE *,int);
char *xgetline(FILE *);
void *llist_pop(void *);
void llist_traverse(void *,void (*)(void *));
void dlist_add_nomalloc(struct double_list **,struct double_list *);
struct double_list *dlist_add(struct double_list **,char *);
void *dlist_lpop(void *);
#endif
