#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int wait_shell(pid_t pid)
{
    int status;
    pid_t result;
    do {result=waitpid(pid,&status,0);}while(result<0 && errno==EINTR);
    return result<0?-1:status;
}

int system(const char *command)
{
    if(!command)return access("/bin/sh",X_OK)==0;
    struct sigaction ignore={.sa_handler=SIG_IGN},intr,quit;
    sigset_t block,previous;
    sigemptyset(&block);
    sigaddset(&block,SIGCHLD);
    if(sigaction(SIGINT,&ignore,&intr)<0)return -1;
    int result=-1;
    if(sigaction(SIGQUIT,&ignore,&quit)<0)goto restore_int;
    if(sigprocmask(SIG_BLOCK,&block,&previous)<0)goto restore_quit;
    pid_t child=fork();
    if(!child) {
        sigaction(SIGINT,&intr,NULL);
        sigaction(SIGQUIT,&quit,NULL);
        sigprocmask(SIG_SETMASK,&previous,NULL);
        execl("/bin/sh","sh","-c",command,(char *)NULL);
        _exit(127);
    }
    if(child>0)result=wait_shell(child);
    sigprocmask(SIG_SETMASK,&previous,NULL);
restore_quit:
    sigaction(SIGQUIT,&quit,NULL);
restore_int:
    sigaction(SIGINT,&intr,NULL);
    return result;
}

struct process_stream { struct process_stream *next; FILE *file; pid_t child; };
static struct process_stream *commands;

FILE *popen(const char *command,const char *mode)
{
    if(strcmp(mode,"r") && strcmp(mode,"w")){errno=EINVAL;return NULL;}
    struct process_stream *entry=malloc(sizeof *entry);
    if(!entry)return NULL;
    int pipes[2],out=*mode=='w';
    if(pipe(pipes)<0){free(entry);return NULL;}
    FILE *file=fdopen(pipes[out],mode);
    if(!file){int saved=errno;close(pipes[0]);close(pipes[1]);free(entry);errno=saved;return NULL;}
    pid_t child=fork();
    if(child==0) {
        close(pipes[out]);
        for(struct process_stream *it=commands;it;it=it->next)close(fileno(it->file));
        if(pipes[!out]!=!out) {
            if(dup2(pipes[!out],!out)<0)_exit(127);
            close(pipes[!out]);
        }
        execl("/bin/sh","sh","-c",command,(char *)NULL);
        _exit(127);
    }
    int saved=errno;
    close(pipes[!out]);
    if(child<0){fclose(file);free(entry);errno=saved;return NULL;}
    *entry=(struct process_stream){commands,file,child};
    commands=entry;
    return file;
}

int pclose(FILE *file)
{
    struct process_stream **it=&commands;
    while(*it && (*it)->file!=file)it=&(*it)->next;
    if(!*it){errno=EINVAL;return -1;}
    struct process_stream *entry=*it;
    *it=entry->next;
    pid_t child=entry->child;
    free(entry);
    int result=fclose(file),saved=errno;
    int status=wait_shell(child);
    if(result==EOF){errno=saved;return -1;}
    return status;
}
