#include "common.h"
#include <sys/wait.h>

/* Each batch is executed directly, without passing input through a shell. */
#define MAX_ARGS 4096u
#define XARGS_INPUT_LIMIT 65536u
struct item {char *s;size_t n;};
static int trace;
static int run(char **args)
{
    if(trace) {
        for(size_t i=0;args[i];i++)fprintf(stderr,"%s%s",i?" ":"",args[i]);
        fputc('\n',stderr);
    }
    pid_t pid=fork();
    if(pid<0){complain("xargs");return 1;}
    if(!pid) {
        /* Commands must not consume the argument stream. This also works
           on systems without a /dev/null device. */
        int fds[2];
        if(pipe(fds)<0){perror("xargs: pipe");_exit(126);}
        close(fds[1]);
        if(fds[0]!=0) {
            if(dup2(fds[0],0)<0){perror("xargs: dup2");_exit(126);}
            close(fds[0]);
        }
        execvp(args[0],args);
        int e=errno;perror(args[0]);_exit(e==ENOENT?127:126);
    }
    int status;
    while(waitpid(pid,&status,0)<0) {
        if(errno==EINTR)continue;
        complain("xargs: wait");return 1;
    }
    if(WIFSIGNALED(status))return 125;
    if(!WIFEXITED(status))return 125;
    int code=WEXITSTATUS(status);
    return code==255?124:code==127?127:code==126?126:code?123:0;
}
static int read_item(struct item *item,int zero)
{
    size_t cap=64,n=0;char *s=malloc(cap);
    if(!s)return -1;
    int c,quote=0,escape=0,started=0;
    while((c=getchar())!=EOF) {
        if(!zero && !quote && !escape && isspace((unsigned char)c)) {
            if(started)break;
            continue;
        }
        if(zero && !c){started=1;break;}
        started=1;
        if(!zero) {
            if(escape)escape=0;
            else if(c=='\\' && quote!='\''){escape=1;continue;}
            else if(quote) {if(c==quote){quote=0;continue;}}
            else if(c=='\'' || c=='"'){quote=c;continue;}
        }
        if(n>=XARGS_INPUT_LIMIT-1){free(s);errno=E2BIG;return -1;}
        if(n+1>=cap){cap*=2;char *p=realloc(s,cap);if(!p){free(s);return -1;}s=p;}
        s[n++]=(char)c;
    }
    if(quote || escape){free(s);errno=EINVAL;return -1;}
    if(!started){free(s);return ferror(stdin)?-1:0;}
    s[n]=0;*item=(struct item){s,n};return 1;
}
int main(int argc,char **argv)
{
    int zero=0,no_empty=0,c,failed=0;unsigned long max=MAX_ARGS-1;
    while((c=getopt(argc,argv,"0rtn:"))!=-1) {
        if(c=='0')zero=1;else if(c=='r')no_empty=1;else if(c=='t')trace=1;
        else if(c!='n' || number(optarg,10,&max)<0 || !max || max>=MAX_ARGS)
            return usage("xargs [-0rt] [-n max-args] [command [argument ...]]");
    }
    char *fallback[]={"echo",NULL};
    char **base=optind==argc?fallback:argv+optind;
    size_t fixed=0;while(base[fixed])fixed++;
    if(fixed>=MAX_ARGS-1)return usage("xargs: too many initial arguments");
    if(max>MAX_ARGS-fixed-1)max=MAX_ARGS-fixed-1;
    char **args=calloc(MAX_ARGS,sizeof *args);
    if(!args)return complain("xargs");
    for(size_t i=0;i<fixed;i++)args[i]=base[i];
    size_t n=0,bytes=0;int ran=0;
    for(;;) {
        struct item item={0};int rc=read_item(&item,zero);
        if(rc<0){failed=complain("xargs");break;}
        if(!rc)break;
        if(n && (n==max || bytes+item.n+1>XARGS_INPUT_LIMIT)) {
            args[fixed+n]=NULL;int result=run(args);ran=1;
            for(size_t i=0;i<n;i++)free(args[fixed+i]);
            n=bytes=0;
            if(result){failed=result;free(item.s);break;}
        }
        args[fixed+n++]=item.s;bytes+=item.n+1;
    }
    if(!failed && (n || (!ran && !no_empty))) {
        args[fixed+n]=NULL;failed=run(args);
    }
    for(size_t i=0;i<n;i++)free(args[fixed+i]);
    free(args);return failed;
}
