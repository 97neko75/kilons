#ifndef KILONS_SHELL_H
#define KILONS_SHELL_H
#include <stddef.h>
#include <sys/types.h>

#define SH_NSIG 32
struct sh_var;
struct sh_job;
enum {SH_ALLEXPORT=1,SH_NOGLOB=2,SH_NOCLOBBER=4,SH_PIPEFAIL=8};
struct shell {
    unsigned options;
    char *traps[SH_NSIG];
    int in_trap;
    struct sh_var *variables;
    struct sh_job *jobs;
    struct sh_function *functions;
    char **owned_args;
    char **args;
    const char *name;
    unsigned argc;
    size_t opt_offset;
    int status,boot_console,interactive,loop_depth,flow,syntax_error;
    unsigned levels,eval_depth,call_depth;
    int last_substitution,substituted;
    pid_t pid,background;
};

enum { SH_INCOMPLETE=-1, SH_INVALID=-2 };
const char *sh_value(struct shell *,const char *);
int sh_arithmetic(struct shell *,const char *,long *);
int sh_test(int,char **);
int sh_printf(int,char **);
int sh_init_options(struct shell *);
int sh_trap(struct shell *,int,char **);
int sh_trap_pending(void);
void sh_trap_dispatch(struct shell *);
void sh_trap_child(struct shell *);
int sh_finish(struct shell *,int);
void sh_cleanup(struct shell *);
int sh_eval(struct shell *,const char *,int);
int sh_script(struct shell *,const char *);
int sh_send(int,const char *,size_t);
void sh_child_reset_interactive_signals(void);

#endif
