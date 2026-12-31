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
#include <dirent.h>
#include <pwd.h>
#include <stdint.h>
#include "../../kernel/include/kilons/version.h"
#include <sys/stat.h>
#include <sys/ioctl.h>
#define LINE_CAP 1024u
/* pksh is an ordinary Ring 3 ELF64 executable. No privileged shell code is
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
#define HISTORY_CAP 256u
static char history[HISTORY_CAP][LINE_CAP];
static unsigned history_len,history_written;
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
        if(history_written)history_written--;
    }
    copy_line(history[history_len++],s);
}
static const char *history_path(struct shell *sh,const char *arg,char path[4096]) {
    if(arg)return arg;
    const char *file=sh_value(sh,"HISTFILE");
    if(file)return file;
    const char *home=sh_value(sh,"HOME");
    if(!home || !*home)return NULL;
    int n=snprintf(path,4096,"%s/.pksh_history",home);
    return n>=0 && n<4096?path:NULL;
}
static int history_read(struct shell *sh,const char *arg,int silent) {
    char path[4096];
    const char *file=history_path(sh,arg,path);
    if(!file || !*file)return 0;
    int fd=open(file,O_RDONLY|O_CLOEXEC);
    if(fd<0){if(silent && (errno==ENOENT || errno==EACCES || errno==EROFS))return 0;failure("history",file);return 1;}
    char line[LINE_CAP];unsigned len=0;int overflow=0,rc=0;
    for(;;) {
        char c;
        ssize_t n=read(fd,&c,1);
        if(n<0 && errno==EINTR)continue;
        if(n<0){rc=1;break;}
        if(!n || c=='\n') {
            if(!overflow && len){line[len]=0;save_command(line);}
            len=0;overflow=0;
            if(!n)break;
        } else if(c && len+1<sizeof line)line[len++]=c;
        else overflow=1;
    }
    close(fd);
    return rc;
}
static int history_write(struct shell *sh,const char *arg,int append_only,int silent) {
    char path[4096];
    const char *file=history_path(sh,arg,path);
    if(!file || !*file)return 0;
    int fd=open(file,O_WRONLY|O_CREAT|O_CLOEXEC|(append_only?O_APPEND:O_TRUNC),0600);
    if(fd<0){if(!silent)failure("history",file);return 1;}
    int rc=0;
    for(unsigned i=append_only?history_written:0;i<history_len;i++)
        if(send_bytes(fd,history[i],length(history[i]))<0 || send_bytes(fd,"\n",1)<0){rc=1;break;}
    if(close(fd)<0)rc=1;
    if(!rc)history_written=history_len;
    return rc;
}
void sh_history_start(struct shell *sh) {
    (void)history_read(sh,NULL,1);
    history_written=history_len;
}
void sh_history_finish(struct shell *sh) {
    if(sh->interactive && sh->pid==getpid())(void)history_write(sh,NULL,1,1);
}
static int history_number(const char *s,unsigned *out) {
    if(!*s)return -1;
    unsigned n=0;
    for(;*s;s++) {
        if(*s<'0' || *s>'9' || n>1000000u)return -1;
        n=n*10u+(unsigned)(*s-'0');
    }
    *out=n;return 0;
}
int sh_history_builtin(struct shell *sh,int n,char **v) {
    if(n>1 && v[1][0]=='-' && v[1][1]) {
        const char *op=v[1];
        if(equal(op,"-c") && n==2){history_len=history_written=0;return 0;}
        if(equal(op,"-d") && n==3) {
            unsigned i;
            if(history_number(v[2],&i)<0 || !i || i>history_len)return 1;
            for(unsigned j=i;j<history_len;j++)copy_line(history[j-1],history[j]);
            history_len--;
            if(i<=history_written)history_written--;
            return 0;
        }
        if(equal(op,"-s") && n>=3) {
            char line[LINE_CAP];unsigned used=0;
            for(int i=2;i<n;i++) {
                if(i>2){if(used+1>=sizeof line)return 1;line[used++]=' ';}
                size_t len=length(v[i]);
                if(len>=sizeof line-used)return 1;
                memcpy(line+used,v[i],len);used+=(unsigned)len;
            }
            line[used]=0;save_command(line);return 0;
        }
        if((equal(op,"-r") || equal(op,"-w") || equal(op,"-a")) && n<=3) {
            const char *file=n==3?v[2]:NULL;
            return equal(op,"-r")?history_read(sh,file,0):history_write(sh,file,equal(op,"-a"),0);
        }
        return 2;
    }
    unsigned count=history_len;
    if(n>2 || (n==2 && history_number(v[1],&count)<0))return 2;
    unsigned first=count<history_len?history_len-count:0;
    for(unsigned i=first;i<history_len;i++)
        if(dprintf(1,"%5u  %s\n",i+1,history[i])<0)return 1;
    return 0;
}
/* History selections are resolved against the same list used by the editor.
 * In an interactive shell the fc invocation itself is the newest entry. */
static int fc_index(const char *arg,int current)
{
    if(!arg || !*arg)return current;
    char *end;long number_arg=strtol(arg,&end,10);
    if(!*end && end!=arg) {
        long index=number_arg<0?(long)current+number_arg:number_arg-1;
        return index>=0 && index<=current?(int)index:-1;
    }
    size_t len=length(arg);
    for(int i=current;i>=0;i--)if(!strncmp(history[i],arg,len))return i;
    return -1;
}
static int fc_replace(const char *source,const char *sub,char **out_value)
{
    const char *eq=sub;
    while(*eq && *eq!='=')eq++;
    if(!*eq || eq==sub)return 1;
    size_t before=(size_t)(eq-sub),after=length(eq+1);
    const char *match=source;
    while(*match && strncmp(match,sub,before))match++;
    if(!*match)return 1;
    size_t prefix=(size_t)(match-source),suffix=length(match+before);
    char *result=malloc(prefix+after+suffix+1);
    if(!result)return 1;
    memcpy(result,source,prefix);memcpy(result+prefix,eq+1,after);
    memcpy(result+prefix+after,match+before,suffix+1);
    *out_value=result;return 0;
}
int sh_fc_builtin(struct shell *sh,int n,char **v)
{
    int list=0,numbered=1,reverse=0,substitute=0,i=1;
    const char *editor=NULL;
    for(;i<n && v[i][0]=='-' && v[i][1] && !(v[i][1]>='0' && v[i][1]<='9');i++) {
        if(!strcmp(v[i],"--")){i++;break;}
        for(const char *p=v[i]+1;*p;p++) {
            if(*p=='l')list=1;
            else if(*p=='n')numbered=0;
            else if(*p=='r')reverse=1;
            else if(*p=='s')substitute=1;
            else if(*p=='e' && !p[1] && i+1<n){editor=v[++i];break;}
            else return 2;
        }
    }
    if((substitute && (list || editor || reverse || !numbered)) || (list && editor))return 2;
    int current=(int)history_len-1-(sh->interactive?1:0);
    if(current<0)return 1;
    if(substitute) {
        const char *replacement=NULL;
        if(i<n && strchr(v[i],'='))replacement=v[i++];
        if(n-i>1)return 2;
        int index=fc_index(i<n?v[i]:NULL,current);
        if(index<0)return 1;
        char *text=NULL;
        if(replacement) {
            if(fc_replace(history[index],replacement,&text))return 1;
        } else if(!(text=strdup(history[index])))return 1;
        out(text);out("\n");
        if(sh->interactive)save_command(text);
        int rc=sh_eval_lines(sh,text);free(text);return rc;
    }
    if(n-i>2)return 2;
    int first=fc_index(i<n?v[i]:NULL,current);
    if(list && i==n && first>15)first-=15;
    int last=i+1<n?fc_index(v[i+1],current):list?current:first;
    if(first<0 || last<0)return 1;
    if(reverse){int tmp=first;first=last;last=tmp;}
    int step=first<=last?1:-1;
    if(list) {
        for(int j=first;;j+=step) {
            if(numbered && dprintf(1,"%5d  ",j+1)<0)return 1;
            out(history[j]);out("\n");
            if(j==last)break;
        }
        return 0;
    }
    char path[]="/tmp/pksh-fc-XXXXXX";
    int fd=mkstemp(path);
    if(fd<0)return 1;
    int rc=0;
    for(int j=first;;j+=step) {
        if(send_bytes(fd,history[j],length(history[j]))<0 || send_bytes(fd,"\n",1)<0){rc=1;break;}
        if(j==last)break;
    }
    if(close(fd)<0)rc=1;
    if(!rc) {
        if(editor && equal(editor,"-"))rc=0;
        else {
            if(!editor)editor=sh_value(sh,"FCEDIT");
            if(!editor)editor=sh_value(sh,"EDITOR");
            if(!editor)editor="vi";
            size_t size=length(editor)+sizeof path+2;
            char *cmd=malloc(size);
            if(!cmd)rc=1;
            else {
                snprintf(cmd,size,"%s %s",editor,path);
                rc=sh_eval_lines(sh,cmd);free(cmd);
            }
        }
        if(!rc)rc=sh_script(sh,path);
    }
    (void)unlink(path);
    return rc;
}

/* Retain the original quoting of selected history words. */
static int history_selection(const char *line,const char **cursor,char *outbuf,size_t *used,size_t cap)
{
    const char *starts[256];size_t sizes[256];
    unsigned count=0;
    for(const char *p=line;*p;) {
        while(*p && strchr(" \t\n;|&<>",*p))p++;
        if(!*p)break;
        if(count==256)return -1;
        const char *start=p;int quote=0;
        while(*p) {
            if(*p=='\\' && quote!='\'' && p[1]){p+=2;continue;}
            if(quote){if(*p==quote)quote=0;p++;continue;}
            if(*p=='\'' || *p=='"'){quote=*p++;continue;}
            if(strchr(" \t\n;|&<>",*p))break;
            p++;
        }
        starts[count]=start;sizes[count++]=(size_t)(p-start);
    }
    if(!count)return -1;
    const char *p=*cursor;
    int first=0,last=0;
    if(*p=='^'){first=last=1;p++;}
    else if(*p=='$'){first=last=(int)count-1;p++;}
    else if(*p=='*'){first=1;last=(int)count-1;p++;}
    else if(*p>='0' && *p<='9') {
        while(*p>='0' && *p<='9') {
            if(first>256)return -1;
            first=first*10+(*p++-'0');
        }
        last=first;
        if(*p=='-') {
            p++;
            if(*p=='$'){last=(int)count-1;p++;}
            else {
                last=0;
                while(*p>='0' && *p<='9') {
                    if(last>256)return -1;
                    last=last*10+(*p++-'0');
                }
            }
        }
    } else return -1;
    if(first<0 || first>=(int)count || last<first || last>=(int)count)return -1;
    for(int i=first;i<=last;i++) {
        if(i>first){if(*used+1>=cap)return -1;outbuf[(*used)++]=' ';}
        if(sizes[i]>=cap-*used)return -1;
        memcpy(outbuf+*used,starts[i],sizes[i]);*used+=sizes[i];
    }
    *cursor=p;return 0;
}
/* History substitution is interactive only. Single quotes and backslashes
 * protect event characters. An expansion never re-scans its own output. */
static int history_expand(char line[LINE_CAP]) {
    char result[LINE_CAP];size_t used=0;int quote=0,changed=0,print_only=0;
    for(size_t i=0;line[i];) {
        char c=line[i++];
        if(c=='\\' && line[i]) {
            if(used+2>=sizeof result)return -1;
            result[used++]=c;result[used++]=line[i++];continue;
        }
        if(c=='\'' || c=='"') {
            if(!quote)quote=c;
            else if(quote==c)quote=0;
        }
        if(c=='!' && quote!='\'' && (i<2 || line[i-2]!='$') && line[i] && line[i]!='"' &&
           line[i]!='=' &&
           line[i]!=' ' && line[i]!='\t' && line[i]!='\n') {
            size_t start=i;int found=-1;
            if(line[i]=='!') {i++;if(history_len)found=(int)history_len-1;}
            else if(line[i]=='-' || (line[i]>='0' && line[i]<='9')) {
                int relative=line[i]=='-';if(relative)i++;
                size_t digits=i;
                while(line[i]>='0' && line[i]<='9')i++;
                char number[24];size_t n=i-digits;unsigned event=0;
                if(n && n<sizeof number) {
                    memcpy(number,line+digits,n);number[n]=0;
                    if(!history_number(number,&event) && event && event<=history_len)
                        found=relative?(int)(history_len-event):(int)event-1;
                }
            } else if(line[i]=='?') {
                start=++i;while(line[i] && line[i]!='?')i++;
                size_t n=i-start;char query[LINE_CAP];
                memcpy(query,line+start,n);query[n]=0;
                for(int j=(int)history_len-1;j>=0;j--)if(strstr(history[j],query)){found=j;break;}
                if(line[i]=='?')i++;
            } else if(line[i]=='$' || line[i]=='^' || line[i]=='*') {
                if(history_len)found=(int)history_len-1;
            } else {
                while(line[i] && !strchr(" \t\n:;|&()<>\\\"'",line[i]))i++;
                size_t n=i-start;
                for(int j=(int)history_len-1;j>=0;j--)
                    if(!strncmp(history[j],line+start,n)){found=j;break;}
            }
            if(found<0){err("pksh: history event not found\n");return -1;}
            const char *modifier=line+i;
            int select=0;
            if(line[start]=='$' || line[start]=='^' || line[start]=='*') {
                modifier=line+start;select=1;
            } else if(*modifier==':' && modifier[1] && strchr("^$*0123456789",modifier[1])) {
                modifier++;select=1;
            }
            if(select) {
                if(history_selection(history[found],&modifier,result,&used,sizeof result)<0) {
                    err("pksh: history word not found\n");return -1;
                }
                i=(size_t)(modifier-line);
            } else {
                size_t n=length(history[found]);
                if(n>=sizeof result-used)return -1;
                memcpy(result+used,history[found],n);used+=n;
            }
            if(line[i]==':' && line[i+1]=='p' &&
               (!line[i+2] || strchr(" \t\n;|&",line[i+2]))) {i+=2;print_only=1;}
            changed=1;
        } else {
            if(used+1>=sizeof result)return -1;
            result[used++]=c;
        }
    }
    result[used]=0;
    if(changed){copy_line(line,result);out(line);out("\n");}
    return print_only?2:changed;
}
/* A single-row viewport also works on serial terminals whose CSI D/C
 * stop at the margin. Leave room for the prompt and the hardware cursor. */
static unsigned view_width=72, prompt_width=5;
static char prompt[512];

/* The default follows the familiar [user@host directory]$ convention.
 * Keep escape sequences outside the final ]$ / ]# so serial logs remain
 * recognizable. Never put control characters from a pathname in the prompt. */
static void prompt_component(char *dst,size_t capacity,const char *src) {
    size_t n=0;
    if(!src)src="?";
    while(*src && n+1<capacity) {
        unsigned char c=(unsigned char)*src++;
        dst[n++]=(c>=32 && c<127 && c!=27)?(char)c:'?';
    }
    dst[n]=0;
}
static void default_prompt(void) {
    char user[48],host[64],cwd[1024],location[160];
    uid_t uid=geteuid();
    struct passwd *pw=getpwuid(uid);
    if(pw && pw->pw_name && *pw->pw_name)prompt_component(user,sizeof user,pw->pw_name);
    else if(!uid)strcpy(user,"root");
    else snprintf(user,sizeof user,"%lu",(unsigned long)uid);
    if(gethostname(host,sizeof host)<0 || !host[0])strcpy(host,"kilons");
    host[sizeof host-1]=0;
    char safe_host[sizeof host];prompt_component(safe_host,sizeof safe_host,host);
    if(!getcwd(cwd,sizeof cwd))strcpy(cwd,"?");
    const char *display=cwd;
    if(pw && pw->pw_dir && strcmp(pw->pw_dir,"/")) {
        size_t n=strlen(pw->pw_dir);
        if(n && !strncmp(cwd,pw->pw_dir,n) && (cwd[n]==0 || cwd[n]=='/')) {
            /* Reserve room for the tilde and terminating NUL. */
            if(strlen(cwd+n)+2<=sizeof location) {
                location[0]='~';strcpy(location+1,cwd+n);display=NULL;
            }
        }
    }
    if(display) {
        size_t n=strlen(display);
        if(n>=sizeof location) {
            display+=n-(sizeof location-4);
            location[0]='.';location[1]='.';location[2]='.';
            prompt_component(location+3,sizeof location-3,display);
        } else prompt_component(location,sizeof location,display);
    } else {
        char safe[sizeof location];prompt_component(safe,sizeof safe,location);
        strcpy(location,safe);
    }
    /* Leave at least 12 columns for editing, even on a narrow serial TTY. */
    struct winsize ws;
    unsigned columns=80;
    if(ioctl(0,TIOCGWINSZ,&ws)==0 && ws.ws_col)columns=ws.ws_col;
    size_t fixed=strlen(user)+strlen(safe_host)+5; /* [, @, space, ], sigil and space */
    if(columns>fixed+12 && strlen(location)>columns-fixed-12) {
        size_t keep=columns-fixed-12;
        if(keep>3) {
            char short_path[sizeof location];
            snprintf(short_path,sizeof short_path,"...%s",location+strlen(location)-(keep-3));
            strcpy(location,short_path);
        }
    }
    const char *term=getenv("TERM"),*colors=getenv("CLICOLOR");
    int color=isatty(1) && !getenv("NO_COLOR") &&
        (!term || strcmp(term,"dumb")) && (!colors || strcmp(colors,"0"));
    char sigil=uid?'$':'#';
    if(color)
        snprintf(prompt,sizeof prompt,"[\033[%sm%s@%s\033[0m \033[1;34m%s\033[0m]%c ",
                 uid?"1;32":"1;31",user,safe_host,location,sigil);
    else snprintf(prompt,sizeof prompt,"[%s@%s %s]%c ",user,safe_host,location,sigil);
}
static void refresh_prompt(struct shell *sh) {
    const char *format=sh_value(sh,"PS1");
    if(!format) {
        default_prompt();
        format="";
        goto measure;
    }
    size_t n=0;
    while(*format && n+1<sizeof prompt) {
        if(*format=='$' && format[1]=='?') {
            char number_text[24];
            snprintf(number_text,sizeof number_text,"%d",sh->status);
            for(size_t i=0;number_text[i] && n+1<sizeof prompt;i++)prompt[n++]=number_text[i];
            format+=2;
        } else if(*format=='$' && format[1]=='$') {
            char number_text[24];
            snprintf(number_text,sizeof number_text,"%ld",(long)getpid());
            for(size_t i=0;number_text[i] && n+1<sizeof prompt;i++)prompt[n++]=number_text[i];
            format+=2;
        } else if(*format=='$' && (format[1]=='{' || format[1]=='_' ||
                  (format[1]>='A' && format[1]<='Z') || (format[1]>='a' && format[1]<='z'))) {
            const char *begin=format+1,*end;
            int braces=*begin=='{';
            if(braces)begin++;
            end=begin;
            while(*end=='_' || (*end>='a' && *end<='z') ||
                  (*end>='A' && *end<='Z') || (*end>='0' && *end<='9'))end++;
            if(end==begin || (braces && *end!='}') || (size_t)(end-begin)>=128) {
                prompt[n++]=*format++;continue;
            }
            char key[128];memcpy(key,begin,(size_t)(end-begin));key[end-begin]=0;
            const char *value=sh_value(sh,key);
            if(value)while(*value && n+1<sizeof prompt)prompt[n++]=*value++;
            format=end+braces;
        } else prompt[n++]=*format++;
    }
    prompt[n]=0;
measure:
    n=length(prompt);
    prompt_width=0;
    for(size_t i=0;i<n;i++) {
        if(prompt[i]==27 && i+1<n && prompt[i+1]=='[') {
            i+=2;while(i<n && !(prompt[i]>=0x40 && prompt[i]<=0x7e))i++;
        } else prompt_width++;
    }
}
static void update_view_width(void) {
    struct winsize ws;
    if(ioctl(0,TIOCGWINSZ,&ws)==0 && ws.ws_col) {
        unsigned n=ws.ws_col>prompt_width+1u?ws.ws_col-prompt_width-1u:1u;
        view_width=n>240?240:n;
    } else view_width=72;
}
static void repaint(const char *line,unsigned len,unsigned cursor) {
    unsigned left=cursor>view_width?cursor-view_width:0;
    unsigned shown=len-left;
    if(shown>view_width)shown=view_width;
    out("\r");out(prompt);
    (void)send_bytes(1,line+left,shown);
    out("\033[K");
    unsigned back=shown-(cursor-left);
    if(back){out("\033[");number(back);out("D");}
}
/* Reverse history search. Control-R repeats toward older entries. */
struct history_search {
    int active,match;
    unsigned length;
    char query[128],saved[LINE_CAP];
    unsigned saved_cursor;
};
static void search_update(struct history_search *search,int older) {
    int i=older && search->match>=0?search->match-1:(int)history_len-1;
    search->match=-1;
    for(;i>=0;i--)if(strstr(history[i],search->query)){search->match=i;break;}
    out("\r\033[2K");
    out(search->match<0?"(failed reverse-i-search) \x60":"(reverse-i-search) \x60");
    out(search->query);out("': ");
    if(search->match>=0) {
        const char *entry=history[search->match];
        struct winsize ws;unsigned columns=80;
        if(ioctl(0,TIOCGWINSZ,&ws)==0 && ws.ws_col)columns=ws.ws_col;
        size_t prefix=search->length+23;
        size_t available=columns>prefix+1?columns-prefix-1:0;
        size_t n=length(entry);
        if(n>available)n=available;
        (void)send_bytes(1,entry,n);
    }
}

/* Complete unquoted paths and command names using the current PATH.
 * Keep the editor's buffer bounded even for very large directories. */
#define COMPLETION_MAX 128u
static char matches[COMPLETION_MAX][256];
static unsigned match_count;
static int keep_match_order;
static void add_match(const char *name,int directory,const char *prefix) {
    size_t n=length(name),p=length(prefix);
    if(n<p || n+2>sizeof matches[0])return;
    for(size_t i=0;i<p;i++)if(name[i]!=prefix[i])return;
    for(unsigned i=0;i<match_count;i++)
        if(equal(matches[i],name) || (directory && length(matches[i])==n+1 &&
           matches[i][n]=='/' && !memcmp(matches[i],name,n)))return;
    if(match_count==COMPLETION_MAX)return;
    char entry[256];memcpy(entry,name,n);if(directory)entry[n++]='/';entry[n]=0;
    unsigned i=match_count++;
    while(!keep_match_order && i && strcmp(matches[i-1],entry)>0){strcpy(matches[i],matches[i-1]);i--;}
    strcpy(matches[i],entry);
}
static void sort_matches(void) {
    for(unsigned i=1;i<match_count;i++) {
        char entry[sizeof matches[0]];
        strcpy(entry,matches[i]);
        unsigned j=i;
        while(j && strcmp(matches[j-1],entry)>0){strcpy(matches[j],matches[j-1]);j--;}
        strcpy(matches[j],entry);
    }
}
static void scan_matches(const char *dir,const char *prefix,int command) {
    DIR *stream=opendir(*dir?dir:".");
    if(!stream)return;
    struct dirent *entry;
    while((entry=readdir(stream))) {
        const char *name=entry->d_name;
        if(*name=='.' && *prefix!='.')continue;
        if(strncmp(name,prefix,length(prefix)))continue;
        char path[LINE_CAP];
        int n=snprintf(path,sizeof path,"%s/%s",*dir?dir:".",name);
        struct stat st;
        if(n<0 || (size_t)n>=sizeof path || stat(path,&st)<0)continue;
        int directory=S_ISDIR(st.st_mode);
        if(command==3 && !directory)continue;
        if(command==1 && !directory && (!S_ISREG(st.st_mode) || access(path,X_OK)<0))continue;
        if(command && directory && command==1)continue;
        add_match(name,directory,prefix);
    }
    closedir(stream);
}
static int collect_completion(void *unused,const char *name) {
    (void)unused;
    add_match(name,0,"");
    return 0;
}
static void complete_line(struct shell *sh,char *line,unsigned *len,unsigned *cursor) {
    unsigned start=*cursor;
    while(start && line[start-1]!=' ' && line[start-1]!='\t' &&
          line[start-1]!='|' && line[start-1]!=';' && line[start-1]!='&')start--;
    /* Quoted words require the shell parser; leave them untouched. */
    for(unsigned i=start;i<*cursor;i++)if(line[i]=='\'' || line[i]=='"' || line[i]=='\\')return;
    unsigned base=start;
    for(unsigned i=start;i<*cursor;i++)if(line[i]=='/')base=i+1;
    char prefix[LINE_CAP],dir[LINE_CAP];
    memcpy(prefix,line+base,*cursor-base);prefix[*cursor-base]=0;
    int command=1;
    unsigned before=start;
    while(before && (line[before-1]==' ' || line[before-1]=='\t'))before--;
    if(before && line[before-1]!='|' && line[before-1]!=';' && line[before-1]!='&')command=0;
    match_count=0;
    int opts=0,custom=-1;
    unsigned command_start=0,command_end=0;
    for(unsigned i=0;i<*cursor;i++)if(line[i]==';' || line[i]=='|' || line[i]=='&')command_start=i+1;
    while(command_start<*cursor && (line[command_start]==' ' || line[command_start]=='\t'))command_start++;
    command_end=command_start;
    while(command_end<*cursor && line[command_end]!=' ' && line[command_end]!='\t')command_end++;
    char command_name[LINE_CAP];
    memcpy(command_name,line+command_start,command_end-command_start);
    command_name[command_end-command_start]=0;
    keep_match_order=1;
    if(command_name[0] || !*cursor)
        custom=sh_complete_line(sh,command_name,*cursor,line,collect_completion,NULL,&opts);
    keep_match_order=0;
    if(custom>=0) {
        if(opts&16) {
            for(unsigned i=0;i<match_count;i++) {
                size_t n=length(matches[i]);
                struct stat st;
                if(n && n+1<sizeof matches[i] && matches[i][n-1]!='/' &&
                   !stat(matches[i],&st) && S_ISDIR(st.st_mode)) {
                    matches[i][n]='/';matches[i][n+1]=0;
                }
            }
        }
        if(!(opts&64))sort_matches();
    }
    if(custom>=0 && (match_count || !(opts&(1|128)))) {
        /* Programmable results replace the entire word, including any path. */
        base=start;
        memcpy(prefix,line+base,*cursor-base);prefix[*cursor-base]=0;
    }
    if(custom<0 || (!match_count && (opts&(1|128)))) {
        if(custom>=0) {
            base=start;
            for(unsigned i=start;i<*cursor;i++)if(line[i]=='/')base=i+1;
            unsigned n=*cursor-base;
            memcpy(prefix,line+base,n);prefix[n]=0;
        }
        if(base!=start) {
            unsigned n=base-start;
            memcpy(dir,line+start,n);dir[n]=0;
            scan_matches(dir,prefix,2);
        } else if(command) {
            const char *name;
            for(unsigned i=0;(name=sh_completion_name(sh,i));i++)add_match(name,0,prefix);
            const char *path=sh_value(sh,"PATH");if(!path)path="/bin";
            for(;;) {
                size_t n=strcspn(path,":");
                if(n<sizeof dir){memcpy(dir,path,n);dir[n]=0;scan_matches(dir,prefix,1);}
                if(!path[n])break;
                path+=n+1;
            }
        } else scan_matches(".",prefix,0);
    }
    if(custom>=0 && (opts&(2|4))) {
        if(!match_count || (opts&4)) {
            unsigned leaf=start;
            for(unsigned i=start;i<*cursor;i++)if(line[i]=='/')leaf=i+1;
            unsigned n=*cursor-leaf;
            memcpy(prefix,line+leaf,n);prefix[n]=0;
            /* Scan the typed directory, then restore the complete word in
             * each result so insertion uses the same replacement range. */
            if(leaf>start) {
                char directory[LINE_CAP];
                n=leaf-start;
                memcpy(directory,line+start,n);directory[n]=0;
                DIR *stream=opendir(directory);
                if(stream) {
                    struct dirent *entry;
                    while((entry=readdir(stream))) {
                        const char *name=entry->d_name;
                        if(!strcmp(name,".") || !strcmp(name,"..") ||
                           (*name=='.' && *prefix!='.') || strncmp(name,prefix,length(prefix)))continue;
                        char path[LINE_CAP];
                        int written=snprintf(path,sizeof path,"%s%s",directory,name);
                        struct stat st;
                        if(written>=0 && (size_t)written<sizeof path && !stat(path,&st) && S_ISDIR(st.st_mode))
                            add_match(path,1,"");
                    }
                    closedir(stream);
                }
            } else scan_matches(".",prefix,3);
            n=*cursor-base;
            memcpy(prefix,line+base,n);prefix[n]=0;
        }
    }
    if(!match_count)return;
    size_t common=length(matches[0]),old=length(prefix);
    for(unsigned i=1;i<match_count;i++) {
        size_t j=0;while(j<common && matches[0][j]==matches[i][j])j++;
        common=j;
    }
    if(common>old || match_count==1) {
        char replacement[512];size_t n=0;
        for(size_t i=0;i<common;i++) {
            char c=matches[0][i];
            if(!(custom>=0 && (opts&32)) && (c==' ' || c=='\t' || c=='\\' || c=='\'' || c=='"' || c=='$' ||
               c=='&' || c=='|' || c==';' || c=='(' || c==')' || c=='*' || c=='?')) {
                if(n+2>=sizeof replacement)return;
                replacement[n++]='\\';
            }
            if(n+1>=sizeof replacement)return;
            replacement[n++]=c;
        }
        if(match_count==1 && common && !(custom>=0 && (opts&8)) && matches[0][common-1]!='/' && *cursor==*len)
            replacement[n++]=' ';
        if(*len-old+n>=LINE_CAP)return;
        memmove(line+base+n,line+*cursor,*len-*cursor+1);
        memcpy(line+base,replacement,n);
        *len=(unsigned)(*len-old+n);*cursor=(unsigned)(base+n);
        repaint(line,*len,*cursor);
    } else {
        out("\n");
        for(unsigned i=0;i<match_count;i++){out(matches[i]);out(i+1==match_count?"\n":"  ");}
        repaint(line,*len,*cursor);
    }
}

enum key { UP=256,DOWN,LEFT,RIGHT,HOME,END_KEY,DELETE_KEY };
static int key_event(int ch){
    static unsigned state,param;
    if(ch==27){state=1;return 0;}
    if(state==1) {
        state=(ch=='[' || ch=='O')?2:0;param=0;
        return state?0:ch;
    }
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
    int arg=1,use_stdin=0;
    /* Apply invocation options before selecting a command or script. */
    while(arg<argc && argv[arg][0]=='-' && argv[arg][1] && !equal(argv[arg],"--boot-console")) {
        if(equal(argv[arg],"--")){arg++;break;}
        if(equal(argv[arg],"-c")) {
            if(++arg>=argc)return 2;
            if(arg+1<argc){sh->name=argv[arg+1];sh->args=argv+arg+2;sh->argc=(unsigned)(argc-arg-2);}
            return sh_eval_lines(sh,argv[arg]);
        }
        if(equal(argv[arg],"-s")){use_stdin=1;arg++;break;}
        int has_o=0;
        for(const char *p=argv[arg]+1;*p;p++)if(*p=='o')has_o=1;
        int count=has_o && arg+1<argc?3:2;
        char *options[]={argv[0],argv[arg],count==3?argv[arg+1]:NULL,NULL};
        if(sh_set_options(sh,count,options))return 2;
        arg+=count-1;
    }
    if(argc==2 && equal(argv[1],"--boot-console") && getppid()==1){
        int flags=FD_CLOEXEC;
#ifdef FD_CLOFORK
        flags|=FD_CLOFORK;
#endif
        if(fcntl(3,F_SETFD,flags)<0)return 1;
        sh->boot_console=1;
    }else if(arg<argc || use_stdin) {
        const char *path=NULL;
        if(!use_stdin && arg<argc)sh->name=path=argv[arg++];
        sh->args=argv+arg;sh->argc=(unsigned)(argc-arg);
        return sh_script(sh,path);
    }
    if(!isatty(0))return sh_script(sh,NULL);
    if(tcgetpgrp(0)<0){failure("tcgetpgrp","stdin");return 1;}
    sh->interactive=1;
    sh->options|=SH_EXPAND_ALIASES;
    sh_history_start(sh);
    refresh_prompt(sh);update_view_width();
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
    out("\nkilons " KILONS_VERSION_STRING " (pksh)\n");
    out("Type 'help' for available commands.\n\n");
    char line[LINE_CAP]={0};
    unsigned len=0,cursor=0,history_pos=0,draft_cursor=0;
    int overflow=0;
    struct history_search search={.match=-1};
    out(prompt);
    for(;;) {
        unsigned char byte=0;
        long n=read(0,&byte,1);
        if(n<0 && errno==EINTR){
            if(shell_interrupted) {
                shell_interrupted=0;
                len=cursor=0;line[0]=0;overflow=0;
                free(pending);pending=NULL;used=0;
                refresh_prompt(sh);update_view_width();out("^C\n");out(prompt);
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
        if(search.active) {
            if(byte==18) {search_update(&search,1);continue;}
            if(byte==8 || byte==127) {
                if(search.length)search.query[--search.length]=0;
                search_update(&search,0);continue;
            }
            if(byte>=32 && byte<127) {
                if(search.length+1<sizeof search.query) {
                    search.query[search.length++]=(char)byte;
                    search.query[search.length]=0;search_update(&search,0);
                } else out("\a");
                continue;
            }
            if(byte=='\r' || byte=='\n') {
                if(search.match>=0) {
                    copy_line(line,history[search.match]);len=cursor=(unsigned)length(line);
                } else {
                    copy_line(line,search.saved);len=(unsigned)length(line);cursor=search.saved_cursor;
                }
                search.active=0;repaint(line,len,cursor);
                /* Enter accepts and executes the selected command. */
            } else if(byte==7 || byte==27 || byte==3) {
                copy_line(line,search.saved);len=(unsigned)length(line);cursor=search.saved_cursor;
                search.active=0;
                if(byte==27)(void)key_event(byte);
                repaint(line,len,cursor);
                if(byte!=3)continue;
            } else continue;
        } else if(byte==18) {
            search.active=1;search.match=-1;search.length=0;search.query[0]=0;
            copy_line(search.saved,line);search.saved_cursor=cursor;
            search_update(&search,0);continue;
        }
        if(byte==9){complete_line(sh,line,&len,&cursor);continue;}
        if(byte==1 || byte==5) {
            cursor=byte==1?0:len;
            repaint(line,len,cursor);continue;
        }
        if(byte==12) {
            out("\033[2J\033[H");
            repaint(line,len,cursor);continue;
        }
        if(byte==11) {
            len=cursor;line[len]=0;repaint(line,len,cursor);continue;
        }
        if(byte==23) {
            unsigned start=cursor;
            while(start && line[start-1]==' ')start--;
            while(start && line[start-1]!=' ')start--;
            for(unsigned i=start;i<=len-(cursor-start);i++)line[i]=line[i+cursor-start];
            len-=cursor-start;cursor=start;
            repaint(line,len,cursor);continue;
        }
        if(byte==21) {
            memmove(line,line+cursor,len-cursor+1);
            len-=cursor;cursor=0;overflow=0;
            repaint(line,len,cursor);continue;
        }
        if(byte==3) {
            len=cursor=0;line[0]=0;overflow=0;
            if(byte==3) {
                free(pending);pending=NULL;used=0;sh->status=130;
                refresh_prompt(sh);update_view_width();out("^C\n");out(prompt);
            } else repaint(line,len,cursor);
            continue;
        }
        int ch=key_event(byte);
        if(!ch)continue;
        if(ch=='\r' || ch=='\n') {
            out("\n");line[len]=0;
            if(overflow)err("pksh: line too long; command discarded\n");
            else {
                int expanded=history_expand(line);
                if(expanded<0 || expanded==2) {
                    line[0]=0;len=cursor=0;
                    refresh_prompt(sh);out(prompt);continue;
                }
                len=(unsigned)length(line);
                save_command(line);
                char *next=used+len+2<=65537?realloc(pending,used+len+2):NULL;
                if(!next){err("pksh: command too long\n");overflow=1;}
                else {
                    pending=next;
                    memcpy(pending+used,line,len);used+=len;
                    pending[used++]='\n';pending[used]=0;
                    /* Other programs inherit the user's terminal settings.
                     * Only the interactive editor reads individual keys. */
                    if(tcsetattr(0,TCSANOW,&input)<0){free(pending);return 1;}
                    if(sh_eval(sh,pending,0)!=SH_INCOMPLETE)used=0;
                    sh->abort=0;
                    if(edit_mode(&input)<0){free(pending);return 1;}
                    update_view_width();
                }
            }
            if(overflow || !used){free(pending);pending=NULL;used=0;}
            overflow=0;
            line[0]=0;len=0;cursor=0;
            history_pos=history_len;draft[0]=0;
            if(used)out("> ");
            else {refresh_prompt(sh);update_view_width();out(prompt);}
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
            if(cursor==len && len<view_width){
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
