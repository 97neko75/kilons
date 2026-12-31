#ifndef KILONS_SHELL_H
#define KILONS_SHELL_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define SH_NSIG 32
struct sh_var;
struct sh_job;
struct sh_alias;
struct sh_scope;
struct sh_alias_input;
struct sh_dirs;
struct sh_commands;
struct sh_completion;
enum {SH_ALLEXPORT=1,SH_NOGLOB=2,SH_NOCLOBBER=4,SH_PIPEFAIL=8,SH_EXPAND_ALIASES=16,
      SH_ERREXIT=32,SH_NOUNSET=64,SH_XTRACE=128,SH_NULLGLOB=256,SH_FAILGLOB=512};
struct shell {
    unsigned options;
    char *traps[SH_NSIG];
    int in_trap;
    struct sh_var *variables;
    struct sh_job *jobs;
    struct sh_function *functions;
    struct sh_alias *aliases;
    struct sh_scope *scope;
    struct sh_dirs *dirs;
    struct sh_commands *commands;
    struct sh_completion *completions;
    uint64_t disabled_builtins;
    char **owned_args;
    char **args;
    const char *name;
    unsigned argc;
    size_t opt_offset;
    int status,boot_console,interactive,loop_depth,flow,syntax_error;
    int abort,ignore_errexit,tracing;
    unsigned levels,eval_depth,call_depth;
    int last_substitution,substituted;
    pid_t pid,background;
};

enum { SH_INCOMPLETE=-1, SH_INVALID=-2 };
const char *sh_value(struct shell *,const char *);
int sh_set_value(struct shell *,const char *,const char *);
const char *sh_index_value(struct shell *,const char *,size_t);
int sh_set_index(struct shell *,const char *,size_t,const char *);
int sh_arithmetic(struct shell *,const char *,long *);
int sh_test(int,char **);
int sh_printf(int,char **);
int sh_printf_fd(int,int,char **);
int sh_echo(int,char **);
int sh_init_options(struct shell *);
int sh_set_options(struct shell *,int,char **);
int sh_trap(struct shell *,int,char **);
int sh_trap_pending(void);
void sh_trap_dispatch(struct shell *);
void sh_trap_child(struct shell *);
int sh_finish(struct shell *,int);
void sh_cleanup(struct shell *);
int sh_eval(struct shell *,const char *,int);
int sh_eval_lines(struct shell *,const char *);
int sh_script(struct shell *,const char *);
int sh_send(int,const char *,size_t);
void sh_child_reset_interactive_signals(void);
int sh_history_builtin(struct shell *,int,char **);
void sh_history_start(struct shell *);
void sh_history_finish(struct shell *);
const char *sh_completion_name(struct shell *,unsigned);
/* Name categories shared by command lookup and completion. */
enum sh_name_kind {SH_NAMES_BUILTIN,SH_NAMES_ALIAS,SH_NAMES_FUNCTION,
                   SH_NAMES_VARIABLE,SH_NAMES_EXPORT,SH_NAMES_KEYWORD};
const char *sh_name_at(struct shell *,enum sh_name_kind,unsigned);
int sh_builtin_index(const char *);
int sh_invoke_builtin(struct shell *,int,char **);
int sh_command_builtin(struct shell *,int,char **);
pid_t sh_job_group(struct shell *,const char *);
int sh_fc_builtin(struct shell *,int,char **);
int sh_builtin_enabled(struct shell *,const char *);
int sh_command_enabled(struct shell *,const char *);
const char *sh_resolve_command(struct shell *,const char *,char *,size_t,int);
void sh_command_cleanup(struct shell *);
void sh_completion_cleanup(struct shell *);
int sh_completion_builtin(struct shell *,int,char **);
const char *sh_builtin_at(unsigned);
int sh_expand_wordlist(struct shell *,const char *,int (*)(void *,const char *),void *);
int sh_complete_function(struct shell *,const char *,const char *,const char *,const char *,
                         unsigned,const char **,size_t,int (*)(void *,const char *),void *);
char *sh_capture_command(struct shell *,const char *);
/* Return -1 when no rule applies, 0 for a handled request, or 1 on error. */
int sh_complete_line(struct shell *,const char *,unsigned,const char *,
                     int (*)(void *,const char *),void *,int *);
#endif
