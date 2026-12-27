#include "shell.h"
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>
#include <termios.h>
#define LINE_CAP 1024u
/* PKS is an ordinary Ring 3 ELF64 executable. No privileged shell code is
 * entered during normal boot. Input arrives through the keyboard-backed TTY. */
static size_t length(const char *s) {
    size_t n=0;
    while(s[n])n++;
    return n;
}
static int send_bytes(int fd,const char *data,size_t size) {
    while(size) {
        long n=write(fd,data,size);
        if(n<0 && errno==EINTR)continue;
        if(n<0 && errno==EAGAIN){sched_yield();continue;}
        if(n<=0)return -1;
        data+=n;
        size-=(size_t)n;
    }
    return 0;
}
static void out(const char *s) { (void)send_bytes(1,s,length(s)); }
static void err(const char *s) { (void)send_bytes(2,s,length(s)); }
static void failure(const char *operation,const char *path) {
    int code=errno;
    char digits[12];
    unsigned n=sizeof digits;
    unsigned value=(unsigned)code;
    do {digits[--n]=(char)('0'+value%10);value/=10;}while(value);
    err(operation);err(": ");err(path);err(" (errno ");
    (void)send_bytes(2,digits+n,sizeof digits-n);
    err(")\n");
}
static int equal(const char *a,const char *b) {
    while(*a && *a==*b) {a++;b++;}return *a==*b;
}

static void number(unsigned long n) {
    char buf[21];unsigned i=20;buf[i]=0;
    do {buf[--i]=(char)('0'+n%10);n/=10;}while(n);
    out(buf+i);
}
#define HISTORY_CAP 16u
static char history[HISTORY_CAP][LINE_CAP];
static unsigned history_len;
static char draft[LINE_CAP];
static volatile sig_atomic_t shell_interrupted;

static void interactive_signal(int sig) {
    if(sig==SIGINT)shell_interrupted=1;
}

void sh_child_reset_interactive_signals(void) {
    const int signals[]={SIGINT,SIGQUIT,SIGTSTP,SIGTTIN,SIGTTOU};
    struct sigaction reset={.sa_handler=SIG_DFL};
    for(unsigned i=0;i<sizeof signals/sizeof signals[0];i++) {
        struct sigaction current;
        if(sigaction(signals[i],NULL,&current)==0 &&
           current.sa_handler==interactive_signal)
            (void)sigaction(signals[i],&reset,NULL);
    }
}

static void copy_line(char *to, const char *from) {
    unsigned i=0;
    while(from[i] && i<LINE_CAP-1u) {to[i]=from[i];i++;}
    to[i]=0;
}
static void save_command(const char *s) {
    if(!*s)return;
    if(history_len && equal(history[history_len-1u],s))return;
    if(history_len==HISTORY_CAP) {
        for(unsigned i=1;i<HISTORY_CAP;i++)copy_line(history[i-1u],history[i]);
        history_len--;
    }
    copy_line(history[history_len++],s);
}
/* A single-row viewport also works on serial terminals whose CSI D/C
 * stop at the margin. Leave room for the prompt and the hardware cursor. */
#define VIEW_WIDTH 72u
static void repaint(const char *line,unsigned len,unsigned cursor) {
    unsigned left=cursor>VIEW_WIDTH?cursor-VIEW_WIDTH:0;
    unsigned shown=len-left;
    if(shown>VIEW_WIDTH)shown=VIEW_WIDTH;
    out("\rpks$ ");
    (void)send_bytes(1,line+left,shown);
    out("\033[K");
    unsigned back=shown-(cursor-left);
    if(back){out("\033[");number(back);out("D");}
}
enum key { UP=256,DOWN,LEFT,RIGHT,HOME,END_KEY,DELETE_KEY };
static int key_event(int ch){
    static unsigned state,param;
    if(ch==27){state=1;return 0;}
    if(state==1){state=ch=='['?2:0;param=0;return 0;}
    if(state==2){
        if(ch>='0' && ch<='9'){if(param<100)param=param*10+(unsigned)(ch-'0');return 0;}
        state=0;
        switch(ch){
        case 'A':return UP;case 'B':return DOWN;case 'C':return RIGHT;case 'D':return LEFT;
        case 'H':return HOME;case 'F':return END_KEY;case '~':return param==3?DELETE_KEY:0;
        default:return 0;
        }
    }
    return ch;
}
static int edit_mode(struct termios *original)
{
    if(tcgetattr(0,original)<0)return -1;
    struct termios edit=*original;
    edit.c_lflag&=~(tcflag_t)(ICANON|ECHO|ECHONL);
    edit.c_cc[VMIN]=1;
    edit.c_cc[VTIME]=0;
    return tcsetattr(0,TCSANOW,&edit);
}
static int run(struct shell *sh,int argc,char **argv) {
    sh->name=argv[0];sh->pid=getpid();
    if(sh_init_options(sh)<0)return 1;
    if(argc>1 && equal(argv[1],"-c")) {
        if(argc==2)return 2;
        if(argc>3){sh->name=argv[3];sh->args=argv+4;sh->argc=(unsigned)argc-4;}
        return sh_eval(sh,argv[2],1);
    }
    if(argc==2 && equal(argv[1],"--boot-console") && getppid()==1){
        int flags=FD_CLOEXEC;
#ifdef FD_CLOFORK
        flags|=FD_CLOFORK;
#endif
        if(fcntl(3,F_SETFD,flags)<0)return 1;
        sh->boot_console=1;
    }else if(argc>1) {
        int pos=1;
        int use_stdin=equal(argv[1],"-s");
        if(use_stdin || equal(argv[1],"--"))pos++;
        const char *path=NULL;
        if(!use_stdin && pos<argc)sh->name=path=argv[pos++];
        sh->args=argv+pos;sh->argc=(unsigned)(argc-pos);
        return sh_script(sh,path);
    }
    if(!isatty(0))return sh_script(sh,NULL);
    if(tcgetpgrp(0)<0){failure("tcgetpgrp","stdin");return 1;}
    sh->interactive=1;
    if(signal(SIGINT,interactive_signal)==SIG_ERR ||
       signal(SIGQUIT,interactive_signal)==SIG_ERR ||
       signal(SIGTSTP,interactive_signal)==SIG_ERR ||
       signal(SIGTTIN,interactive_signal)==SIG_ERR ||
       signal(SIGTTOU,interactive_signal)==SIG_ERR) {
        failure("signal","interactive job control");return 1;
    }
    struct termios input;
    if(edit_mode(&input)<0){failure("tcsetattr","stdin");return 1;}
    if(sh->boot_console && send_bytes(3,"R",1)<0)return 1;
    char *pending=NULL;
    size_t used=0;
    out("\nkilons PKS: Ring 3 interactive shell\n");
    out("Type a command name or pathname.\n");
    char line[LINE_CAP]={0};
    unsigned len=0,cursor=0,history_pos=0,draft_cursor=0;
    int overflow=0;
    out("pks$ ");
    for(;;) {
        unsigned char byte=0;
        long n=read(0,&byte,1);
        if(n<0 && errno==EINTR){
            if(shell_interrupted) {
                shell_interrupted=0;
                len=cursor=0;line[0]=0;overflow=0;
                free(pending);pending=NULL;used=0;
                out("^C\npks$ ");
            }
            sh_trap_dispatch(sh);continue;
        }
        if(n<0 && errno==EAGAIN){sched_yield();continue;}
        if(n<=0 || (byte==4 && !len)) {
            if(n<0)failure("read","stdin");
            tcsetattr(0,TCSANOW,&input);
            free(pending);
            return n<0?1:0;
        }
        if(byte==3 || byte==21) {
            len=cursor=0;line[0]=0;overflow=0;
            if(byte==3) {
                free(pending);pending=NULL;used=0;sh->status=130;
                out("^C\npks$ ");
            } else repaint(line,len,cursor);
            continue;
        }
        int ch=key_event(byte);
        if(!ch)continue;
        if(ch=='\r' || ch=='\n') {
            out("\n");line[len]=0;
            if(overflow)err("PKS: line too long; command discarded\n");
            else {
                save_command(line);
                char *next=used+len+2<=65537?realloc(pending,used+len+2):NULL;
                if(!next){err("pks: command too long\n");overflow=1;}
                else {
                    pending=next;
                    memcpy(pending+used,line,len);used+=len;
                    pending[used++]='\n';pending[used]=0;
                    /* Other programs inherit the user's terminal settings.
                     * Only the interactive editor reads individual keys. */
                    if(tcsetattr(0,TCSANOW,&input)<0){free(pending);return 1;}
                    if(sh_eval(sh,pending,0)!=SH_INCOMPLETE)used=0;
                    if(edit_mode(&input)<0){free(pending);return 1;}
                }
            }
            if(overflow || !used){free(pending);pending=NULL;used=0;}
            overflow=0;
            line[0]=0;len=0;cursor=0;
            history_pos=history_len;draft[0]=0;
            out(used?"> ":"pks$ ");
            continue;
        }
        if(overflow)continue;
        if(ch==UP || ch==DOWN) { /* Up / Down */
            if(ch==UP && history_pos) {
                if(history_pos==history_len){copy_line(draft,line);draft_cursor=cursor;}
                history_pos--;
                copy_line(line,history[history_pos]);
            } else if(ch==DOWN && history_pos<history_len) {
                history_pos++;
                copy_line(line,history_pos==history_len?draft:history[history_pos]);
            } else continue;
            len=(unsigned)length(line);cursor=history_pos==history_len?draft_cursor:len;
        } else if(ch==LEFT) { /* Left */
            if(cursor)cursor--;
        } else if(ch==RIGHT) {
            if(cursor<len)cursor++;
        } else if(ch==HOME) {
            cursor=0;
        } else if(ch==END_KEY) {
            cursor=len;
        } else if(ch==DELETE_KEY) { /* Delete at cursor */
            if(cursor==len)continue;
            for(unsigned i=cursor;i<len;i++)line[i]=line[i+1u];
            len--;
        } else if(ch=='\b' || (unsigned char)ch==127) {
            if(!cursor)continue;
            for(unsigned i=cursor-1u;i<len;i++)line[i]=line[i+1u];
            cursor--;len--;
        } else if(ch=='\t' || ((unsigned char)ch>=32 && (unsigned char)ch<127)) {
            if(ch=='\t')ch=' ';
            if(len==LINE_CAP-1u){overflow=1;out("\a");continue;}
            if(cursor==len && len<VIEW_WIDTH){
                line[len++]=ch;line[len]=0;cursor=len;
                (void)send_bytes(1,line+len-1,1);continue;
            }
            for(unsigned i=len;i>cursor;i--)line[i]=line[i-1u];
            line[cursor++]=ch;len++;line[len]=0;
        } else continue;
        repaint(line,len,cursor);
    }
}

int main(int argc,char **argv)
{
    struct shell sh={0};
    int rc=run(&sh,argc,argv);
    rc=sh_finish(&sh,rc);
    sh_cleanup(&sh);
    return rc;
}
