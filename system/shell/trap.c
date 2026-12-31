/* Signal handlers only mark work. Evaluate shell code at a command
 * boundary, after the foreground command and its redirections are done. */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shell.h"

static volatile sig_atomic_t pending[SH_NSIG];
static const struct {int number; const char *name;} names[]={
    {0,"EXIT"},
#define ENTRY(s) {SIG##s,#s}
    ENTRY(HUP),ENTRY(INT),ENTRY(QUIT),ENTRY(ABRT),ENTRY(ALRM),ENTRY(FPE),
    ENTRY(ILL),ENTRY(PIPE),ENTRY(TERM),ENTRY(USR1),ENTRY(USR2),ENTRY(CHLD),
    ENTRY(CONT),ENTRY(TSTP),ENTRY(TTIN),ENTRY(TTOU),ENTRY(XCPU),ENTRY(XFSZ),
    ENTRY(VTALRM),ENTRY(PROF),ENTRY(URG),ENTRY(TRAP),ENTRY(WINCH),
#undef ENTRY
    {-1,NULL}
};

static int condition(const char *s)
{
    if(!strncmp(s,"SIG",3))s+=3;
    if(!*s)return -1;
    char *end;
    long value=strtol(s,&end,10);
    for(unsigned i=0;names[i].name;i++) {
        if((!*end && value==names[i].number) || !strcmp(s,names[i].name))
            return names[i].number;
    }
    return -1;
}

static void mark(int sig)
{
    if(sig>0 && sig<SH_NSIG)pending[sig]=1;
}

int sh_trap_pending(void)
{
    for(int i=1;i<SH_NSIG;i++)if(pending[i])return i;
    return 0;
}

static int show(struct shell *sh,int sig)
{
    const char *action=sh->traps[sig];
    if(!action)return 0;
    const char *name=NULL;
    for(unsigned i=0;names[i].name;i++)if(names[i].number==sig)name=names[i].name;
    if(!name || sh_send(1,"trap -- '",9)<0)return 1;
    for(;*action;action++) {
        if(*action=='\'') {
            if(sh_send(1,"'\\''",4)<0)return 1;
        } else if(sh_send(1,action,1)<0)return 1;
    }
    return dprintf(1,"' %s\n",name)<0;
}

static int install(struct shell *sh,int sig,const char *action)
{
    char *text=action?strdup(action):NULL;
    if(action && !text)return 1;
    if(sig) {
        struct sigaction a={0};
        sigemptyset(&a.sa_mask);
        a.sa_handler=!text?SIG_DFL:*text?mark:SIG_IGN;
        if(sigaction(sig,&a,NULL)<0){free(text);return 1;}
    }
    free(sh->traps[sig]);
    sh->traps[sig]=text;
    pending[sig]=0;
    return 0;
}

int sh_trap(struct shell *sh,int n,char **v)
{
    int list=n>1 && !strcmp(v[1],"-p");
    int pos=1+(n>1 && (list || !strcmp(v[1],"--")));
    if(pos==n) {
        for(int i=0;i<SH_NSIG;i++)if(show(sh,i))return 1;
        return 0;
    }
    const char *action=NULL;
    if(!list && (!*v[pos] || strspn(v[pos],"0123456789")!=strlen(v[pos]))) {
        if(strcmp(v[pos],"-"))action=v[pos];
        pos++;
    }
    if(pos==n)return 2;
    int rc=0;
    for(;pos<n;pos++) {
        int sig=condition(v[pos]);
        if(sig<0 || sig>=SH_NSIG) {
            dprintf(2,"trap: invalid condition: %s\n",v[pos]);
            rc=1;
        } else if(list?show(sh,sig):install(sh,sig,action))rc=1;
    }
    return rc;
}

void sh_trap_child(struct shell *sh)
{
    for(int i=0;i<SH_NSIG;i++) {
        pending[i]=0;
        /* Explicitly ignored signals stay ignored in a subshell. */
        if(sh->traps[i] && (i==0 || *sh->traps[i]))(void)install(sh,i,NULL);
    }
    sh->in_trap=0;
}

void sh_trap_dispatch(struct shell *sh)
{
    if(sh->in_trap)return;
    for(int sig=1;sig<SH_NSIG;sig++) {
        if(!pending[sig])continue;
        pending[sig]=0;
        if(!sh->traps[sig] || !*sh->traps[sig])continue;
        /* The action may replace or remove its own trap. */
        char *source=strdup(sh->traps[sig]);
        if(!source)continue;
        int status=sh->status,syntax=sh->syntax_error;
        sh->in_trap=1;
        sh_eval(sh,source,1);
        sh->in_trap=0;
        sh->syntax_error=syntax;
        sh->status=status;
        free(source);
    }
}

int sh_finish(struct shell *sh,int status)
{
    char *action=sh->traps[0];
    sh->traps[0]=NULL;
    if(action && *action) {
        sh->status=status;
        sh->flow=0;
        sh->abort=0;
        sh_eval_lines(sh,action);
    }
    free(action);
    sh_history_finish(sh);
    return status;
}
