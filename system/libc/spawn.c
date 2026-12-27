#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum action_kind { OPEN, CLOSE, DUPLICATE, CHDIR, FCHDIR };
struct spawn_file_action {
    enum action_kind kind;
    int fd,target,flags;
    mode_t mode;
    char *path;
    struct spawn_file_action *next;
};

int posix_spawn_file_actions_init(posix_spawn_file_actions_t *actions)
{
    *actions=(posix_spawn_file_actions_t){0};
    return 0;
}

int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *actions)
{
    while(actions->first) {
        struct spawn_file_action *action=actions->first;
        actions->first=action->next;
        free(action->path);free(action);
    }
    actions->last=NULL;
    return 0;
}

static int add(posix_spawn_file_actions_t *actions,enum action_kind kind,int fd,int target,
               const char *path,int flags,mode_t mode)
{
    if(kind!=CHDIR && (fd<0 || fd>=OPEN_MAX))return EBADF;
    if(kind==DUPLICATE && (target<0 || target>=OPEN_MAX))return EBADF;
    struct spawn_file_action *a=malloc(sizeof *a);
    if(!a)return ENOMEM;
    *a=(struct spawn_file_action){kind,fd,target,flags,mode,NULL,NULL};
    if(path && !(a->path=strdup(path))){free(a);return ENOMEM;}
    if(actions->last)actions->last->next=a;
    else actions->first=a;
    actions->last=a;
    return 0;
}

int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *restrict a,int fd,
                                     const char *restrict path,int flags,mode_t mode)
{
    return add(a,OPEN,fd,-1,path,flags,mode);
}
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *a,int fd)
{
    return add(a,CLOSE,fd,-1,NULL,0,0);
}
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *a,int fd,int target)
{
    return add(a,DUPLICATE,fd,target,NULL,0,0);
}
int posix_spawn_file_actions_addchdir(posix_spawn_file_actions_t *restrict a,const char *restrict path)
{
    return add(a,CHDIR,-1,-1,path,0,0);
}
int posix_spawn_file_actions_addfchdir(posix_spawn_file_actions_t *a,int fd)
{
    return add(a,FCHDIR,fd,-1,NULL,0,0);
}

int posix_spawnattr_init(posix_spawnattr_t *a){*a=(posix_spawnattr_t){0};return 0;}
int posix_spawnattr_destroy(posix_spawnattr_t *a){return posix_spawnattr_init(a);}
int posix_spawnattr_getflags(const posix_spawnattr_t *restrict a,short *restrict flags)
{
    *flags=a->flags;
    return 0;
}
int posix_spawnattr_setflags(posix_spawnattr_t *a,short flags)
{
    if(flags&~(POSIX_SPAWN_RESETIDS|POSIX_SPAWN_SETPGROUP|POSIX_SPAWN_SETSIGDEF|
               POSIX_SPAWN_SETSIGMASK|POSIX_SPAWN_SETSID))return EINVAL;
    if((flags&POSIX_SPAWN_SETSID) && (flags&POSIX_SPAWN_SETPGROUP))return EINVAL;
    a->flags=flags;
    return 0;
}
int posix_spawnattr_getpgroup(const posix_spawnattr_t *restrict a,pid_t *restrict group)
{
    *group=a->pgroup;
    return 0;
}
int posix_spawnattr_setpgroup(posix_spawnattr_t *a,pid_t group)
{
    if(group<0)return EINVAL;
    a->pgroup=group;
    return 0;
}
int posix_spawnattr_getsigdefault(const posix_spawnattr_t *restrict a,sigset_t *restrict set)
{
    *set=a->defaults;
    return 0;
}
int posix_spawnattr_setsigdefault(posix_spawnattr_t *restrict a,const sigset_t *restrict set)
{
    a->defaults=*set;
    return 0;
}
int posix_spawnattr_getsigmask(const posix_spawnattr_t *restrict a,sigset_t *restrict set)
{
    *set=a->mask;
    return 0;
}
int posix_spawnattr_setsigmask(posix_spawnattr_t *restrict a,const sigset_t *restrict set)
{
    a->mask=*set;
    return 0;
}

static int configure(const posix_spawnattr_t *a)
{
    if(!a)return 0;
    if((a->flags&POSIX_SPAWN_SETSID) && setsid()<0)return -1;
    if((a->flags&POSIX_SPAWN_SETPGROUP) && setpgid(0,a->pgroup)<0)return -1;
    if((a->flags&POSIX_SPAWN_RESETIDS) && (setegid(getgid())<0 || seteuid(getuid())<0))return -1;
    if(a->flags&POSIX_SPAWN_SETSIGDEF) {
        struct sigaction action={.sa_handler=SIG_DFL};
        for(int sig=1;sig<32;sig++)
            if(sig!=SIGKILL && sig!=SIGSTOP && (a->defaults&(1UL<<sig)) &&
               sigaction(sig,&action,NULL)<0)return -1;
    }
    if((a->flags&POSIX_SPAWN_SETSIGMASK) && sigprocmask(SIG_SETMASK,&a->mask,NULL)<0)return -1;
    return 0;
}

static int perform(const struct spawn_file_action *a)
{
    switch(a->kind) {
    case CHDIR:return chdir(a->path);
    case FCHDIR:return fchdir(a->fd);
    case CLOSE:return close(a->fd);
    case DUPLICATE:
        if(a->fd!=a->target)return dup2(a->fd,a->target);
        else {
            int flags=fcntl(a->fd,F_GETFD);
            return flags<0?-1:fcntl(a->fd,F_SETFD,flags&~FD_CLOEXEC);
        }
    case OPEN: {
        close(a->fd);
        int fd=open(a->path,a->flags,a->mode);
        if(fd<0 || fd==a->fd)return fd;
        int rc=dup2(fd,a->fd);
        close(fd);
        return rc;
    }
    }
    errno=EINVAL;
    return -1;
}

/* Keep a close-on-exec error channel out of the caller's entire action list.
 * A zero-byte read means exec closed it. On a setup failure, reap internally. */
static int reserved(const struct spawn_file_action *action,int fd)
{
    for(;action;action=action->next)if(fd==action->fd || fd==action->target)return 1;
    return 0;
}

static void launch(const char *name,char *const argv[],char *const env[],int search)
{
    if(!*name){errno=ENOENT;return;}
    if(!search || strchr(name,'/')){execve(name,argv,env);return;}
    const char *path=getenv("PATH");
    if(!path)path="/bin";
    int failure=ENOENT;
    for(;;) {
        size_t len=strcspn(path,":");
        char full[PATH_MAX];
        if(len+!!len+strlen(name)<sizeof full) {
            memcpy(full,path,len);
            if(len)full[len]='/';
            strcpy(full+len+!!len,name);
            execve(full,argv,env);
            if(errno==EACCES)failure=EACCES;
            else if(errno!=ENOENT && errno!=ENOTDIR)return;
        } else if(failure==ENOENT)failure=ENAMETOOLONG;
        if(!path[len])break;
        path+=len+1;
    }
    errno=failure;
}

static int spawn(pid_t *pid,const char *name,const posix_spawn_file_actions_t *actions,
                 const posix_spawnattr_t *attributes,char *const argv[],char *const env[],int search)
{
    int fds[2];
    if(pipe2(fds,O_CLOEXEC)<0)return errno;
    const struct spawn_file_action *first=actions?actions->first:NULL;
    if(reserved(first,fds[1])) {
        int minimum=0;
        while(minimum<OPEN_MAX) {
            if(!reserved(first,minimum) && fcntl(minimum,F_GETFD)<0 && errno==EBADF)break;
            minimum++;
        }
        int target=minimum<OPEN_MAX?fcntl(fds[1],F_DUPFD_CLOEXEC,minimum):-1;
        if(target<0){close(fds[0]);close(fds[1]);return EMFILE;}
        close(fds[1]);fds[1]=target;
    }
    pid_t child=fork();
    if(child<0){int rc=errno;close(fds[0]);close(fds[1]);return rc;}
    if(!child) {
        close(fds[0]);
        int rc=configure(attributes);
        for(const struct spawn_file_action *a=first;a && rc>=0;a=a->next)rc=perform(a);
        if(rc>=0)launch(name,argv,env,search);
        int problem=errno;
        while(write(fds[1],&problem,sizeof problem)<0 && errno==EINTR){}
        _exit(127);
    }
    close(fds[1]);
    int problem=0;
    ssize_t n;
    do {n=read(fds[0],&problem,sizeof problem);}while(n<0 && errno==EINTR);
    int saved=errno;
    close(fds[0]);
    if(n==0){if(pid)*pid=child;return 0;}
    if(n<0)kill(child,SIGKILL);
    while(waitpid(child,NULL,0)<0 && errno==EINTR){}
    return n<0?saved:n==(ssize_t)sizeof problem?problem:EIO;
}

int posix_spawn(pid_t *restrict pid,const char *restrict path,const posix_spawn_file_actions_t *actions,
                const posix_spawnattr_t *restrict attr,char *const argv[],char *const env[])
{
    return spawn(pid,path,actions,attr,argv,env,0);
}
int posix_spawnp(pid_t *restrict pid,const char *restrict name,const posix_spawn_file_actions_t *actions,
                 const posix_spawnattr_t *restrict attr,char *const argv[],char *const env[])
{
    return spawn(pid,name,actions,attr,argv,env,1);
}
