#ifndef KILONS_EXEC_ARGS_H
#define KILONS_EXEC_ARGS_H
#include <kilons/vm.h>
#include "../../../include/exec_limits.h"
struct exec_args {
    unsigned argc, count, used;
    char text[EXEC_ARG_BYTES];
};
struct exec_aux { uint64_t type,value; };
#define KILONS_AT_INIT 0x6b01ULL
#define KILONS_AT_FINI 0x6b02ULL
int exec_args_read(struct exec_args *,const struct vm_space *,uint64_t argv,uint64_t envp);
/* Prepend interpreter, optional argument and script, dropping the original argv[0]. */
int exec_args_script(struct exec_args *,const char *interpreter,const char *option,const char *script);
bool exec_args_stack(const struct exec_args *,struct vm_space *,uint64_t top,uint64_t *rsp);
bool exec_args_stack_aux(const struct exec_args *,struct vm_space *,uint64_t,uint64_t *,
                         const struct exec_aux *,unsigned);
#endif
