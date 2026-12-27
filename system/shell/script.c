#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
#include <stdint.h>
#include <ctype.h>
#include <sched.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include "shell.h"

#define SOURCE_LIMIT 65536U
#define MAX_NESTING 32U
#define MAX_PIPE_STAGES 8U

enum token_kind {
    T_END,T_MORE,T_WORD,T_IO,T_NL,T_SEMI,T_ENDARM,T_AND,T_OR,T_AMP,T_PIPE,
    T_IN,T_OUT,T_APPEND,T_DUPIN,T_DUPOUT,T_INOUT,T_HERE,T_HERE_TABS,T_CLOBBER,T_LPAREN,T_RPAREN
};

struct word { const char *start; size_t length; };
struct token { enum token_kind kind; struct word word; };
struct chunk {
    struct chunk *next;
    size_t used;
    _Alignas(max_align_t) char data[2048];
};
struct pool { struct chunk *head; int failed; };

static void *allocate(struct pool *pool,size_t size)
{
    const size_t alignment=_Alignof(max_align_t);
    size=(size+alignment-1)&~(alignment-1);
    struct chunk *chunk=pool->head;
    if(size>sizeof chunk->data){pool->failed=1;return NULL;}
    if(!chunk || size>sizeof chunk->data-chunk->used) {
        chunk=malloc(sizeof *chunk);
        if(!chunk){pool->failed=1;return NULL;}
        *chunk=(struct chunk){.next=pool->head};
        pool->head=chunk;
    }
    void *result=chunk->data+chunk->used;
    chunk->used+=size;
    memset(result,0,size);
    return result;
}

static void discard(struct pool *pool)
{
    while(pool->head) {
        struct chunk *next=pool->head->next;
        free(pool->head);
        pool->head=next;
    }
}

struct text { char *bytes; size_t used,capacity; };

static int append(struct text *buffer,const char *data,size_t size)
{
    if(size>SOURCE_LIMIT-buffer->used){errno=E2BIG;return -1;}
    if(buffer->used+size+1>buffer->capacity) {
        size_t capacity=buffer->capacity?buffer->capacity:64;
        while(capacity<buffer->used+size+1)capacity*=2;
        if(capacity>SOURCE_LIMIT+1)capacity=SOURCE_LIMIT+1;
        char *bytes=realloc(buffer->bytes,capacity);
        if(!bytes)return -1;
        buffer->bytes=bytes;
        buffer->capacity=capacity;
    }
    if(size)memcpy(buffer->bytes+buffer->used,data,size);
    buffer->used+=size;
    buffer->bytes[buffer->used]=0;
    return 0;
}



static void error(const char *operation,const char *name)
{
    int saved=errno;
    dprintf(2,"%s: %s: %s\n",operation,name,strerror(saved));
    errno=saved;
}

static int word_is(struct word word,const char *str)
{
    return strlen(str)==word.length && !memcmp(word.start,str,word.length);
}

static int blank(char c){return c==' ' || c=='\t';}
static int name_start(char c){return c=='_' || (c>='A' && c<='Z') || (c>='a' && c<='z');}
static int digit(char c){return c>='0' && c<='9';}
static int name_char(char c){return name_start(c) || digit(c);}

static int name_valid(const char *name)
{
    if(!name_start(*name++))return 0;
    while(name_char(*name))name++;
    return !*name;
}

static int boundary(char ch)
{
    return !ch || blank(ch) || strchr("\n;|&<>()",ch)!=NULL;
}

/* Locate an expansion delimiter without treating quoted operators as syntax. */
static const char *word_end(const char *start,char stop,unsigned depth);
static const char *substitution_end(const char *p,char stop,unsigned depth)
{
    if(depth>=MAX_NESTING)return NULL;
    while(*p && *p!=stop) {
        if(stop==')' && *p=='(') {
            const char *end=substitution_end(p+1,')',depth+1);
            if(!end)return NULL;
            p=end+1;
        } else if(stop==')' && boundary(*p))p++;
        else {
            const char *end=word_end(p,stop,depth+1);
            if(!end)return NULL;
            p=end;
        }
    }
    return *p?p:NULL;
}

static const char *word_end(const char *p,char stop,unsigned depth)
{
    if(depth>MAX_NESTING)return NULL;
    char quote=0;
    for(;*p;p++) {
        char c=*p;
        if(!quote && ((stop && c==stop) || ((!stop || stop==')') && boundary(c))))return p;
        if(c=='\\' && quote!='\'') {
            if(!p[1])return NULL;
            p++;
        } else if(c==quote)quote=0;
        else if(!quote && (c=='\'' || c=='"'))quote=c;
        else if(quote!='\'' && c=='$' && (p[1]=='(' || p[1]=='{')) {
            p=substitution_end(p+2,p[1]=='('?')':'}',depth);
            if(!p)return NULL;
        } else if(quote!='\'' && c=='`') {
            for(p++;*p && *p!='`';p++)if(*p=='\\' && p[1])p++;
            if(!*p)return NULL;
        }
    }
    return quote?NULL:p;
}

static struct token lexer(const char **cursor)
{
    const char *p=*cursor;
    for(;;) {
        if(blank(*p))p++;
        else if(p[0]=='\\' && p[1]=='\n')p+=2;
        else break;
    }
    if(*p=='#')while(*p && *p!='\n')p++;
    const char *start=p;
    enum token_kind t=T_WORD;
    switch(*p) {
    case '\0':t=T_END;break;
    case '\n':t=T_NL;p++;break;
    case ';':t=T_SEMI;p++;if(*p==';'){t=T_ENDARM;p++;}break;
    case '(':t=T_LPAREN;p++;break;
    case ')':t=T_RPAREN;p++;break;
    case '&':t=T_AMP;p++;if(*p=='&'){t=T_AND;p++;}break;
    case '|':t=T_PIPE;p++;if(*p=='|'){t=T_OR;p++;}break;
    case '<':
        t=T_IN;p++;
        if(*p=='&'){t=T_DUPIN;p++;}
        else if(*p=='>'){t=T_INOUT;p++;}
        else if(*p=='<') {
            t=T_HERE;p++;
            if(*p=='-'){t=T_HERE_TABS;p++;}
        }
        break;
    case '>':
        t=T_OUT;p++;
        if(*p=='>'){t=T_APPEND;p++;}
        else if(*p=='&'){t=T_DUPOUT;p++;}
        else if(*p=='|'){t=T_CLOBBER;p++;}
        break;
    default: {
        while(digit(*p))p++;
        if(p>start && (*p=='>' || *p=='<'))t=T_IO;
        else {
            p=word_end(start,0,0);
            if(!p)return (struct token){T_MORE,{start,0}};
        }
        break;
    }
    }
    *cursor=p;
    return (struct token){t,{start,(size_t)(p-start)}};
}

enum command_kind { SIMPLE, GROUP, SUBSHELL, IF, WHILE, UNTIL, FOR, CASE, FUNCTION };
struct words { struct words *next; struct word word; };
struct redirect {
    struct redirect *next,*pending;
    enum token_kind kind;
    struct word word,body;
    int fd,literal;
};
struct arm { struct arm *next;struct words *patterns;struct list *body; };
struct command {
    struct command *next;
    enum command_kind kind;
    struct words *words;
    struct redirect *redirects;
    struct list *test,*body,*otherwise;
    struct word name;
    int explicit_words;
    struct arm *arms;
    struct word source;
};
struct pipeline {
    struct pipeline *next;
    struct command *commands;
    unsigned count;
    enum token_kind test;
    int invert;
};
struct list {
    struct list *next;
    struct pipeline *pipes;
    int background;
};
struct parser {
    struct pool pool;
    struct token current;
    const char *cursor;
    unsigned nesting;
    int error;
    struct redirect *first_here,*last_here;
};

/* Delimiters undergo quote removal only. Collect bodies in lexical order
 * at the following newline. Expansion waits until a command is executed. */
static int collect_here(struct parser *p,struct redirect *r)
{
    char *marker=malloc(r->word.length+1);
    if(!marker){p->pool.failed=1;return -1;}
    size_t length=0;
    char quote=0;
    for(size_t i=0;i<r->word.length;i++) {
        char c=r->word.start[i];
        if(c==quote){quote=0;continue;}
        if(!quote && (c=='\'' || c=='"')){r->literal=1;quote=c;continue;}
        if(c=='\\' && quote!='\'' && i+1<r->word.length &&
           (!quote || strchr("\\\"$`\n",r->word.start[i+1]))) {
            c=r->word.start[++i];r->literal=1;
            if(c=='\n')continue;
        }
        marker[length++]=c;
    }
    const char *start=p->cursor,*line=start;
    while(*line) {
        const char *end=strchr(line,'\n');
        if(!end)end=line+strlen(line);
        const char *text=line;
        if(r->kind==T_HERE_TABS)while(*text=='\t')text++;
        if((size_t)(end-text)==length && !memcmp(text,marker,length)) {
            r->body=(struct word){start,(size_t)(line-start)};
            p->cursor=end+(*end=='\n');
            free(marker);return 0;
        }
        line=end+(*end=='\n');
    }
    free(marker);
    p->error=SH_INCOMPLETE;
    return -1;
}

static void advance(struct parser *p)
{
    if(p->current.kind==T_NL) {
        while(p->first_here) {
            if(collect_here(p,p->first_here)<0) {
                p->current=(struct token){T_END,{p->cursor,0}};
                return;
            }
            p->first_here=p->first_here->pending;
        }
        p->last_here=NULL;
    }
    p->current=lexer(&p->cursor);
    if(p->current.kind==T_END && p->first_here)p->error=SH_INCOMPLETE;
}
static int keyword(struct parser *p,const char *kw)
{
    return p->current.kind==T_WORD && word_is(p->current.word,kw);
}
static void syntax(struct parser *p)
{
    if(!p->error)p->error=(p->current.kind==T_END || p->current.kind==T_MORE)?
        SH_INCOMPLETE:SH_INVALID;
}
static int require_word(struct parser *p,const char *kw)
{
    if(keyword(p,kw)){advance(p);return 1;}
    syntax(p);
    return 0;
}
static void newlines(struct parser *p){while(p->current.kind==T_NL)advance(p);}
static int redirection(enum token_kind token){return token>=T_IN && token<=T_CLOBBER;}
static int separator(enum token_kind token){return token==T_NL || token==T_SEMI || token==T_AMP;}
static struct list *parse_list(struct parser *,const char *const *,enum token_kind);

static int add_word(struct parser *p,struct words ***tail)
{
    struct words *word=allocate(&p->pool,sizeof *word);
    if(!word)return 0;
    word->word=p->current.word;
    **tail=word;
    *tail=&word->next;
    advance(p);
    return 1;
}

static int add_redirect(struct parser *p,struct redirect ***tail)
{
    int fd=-1;
    if(p->current.kind==T_IO) {
        struct word n=p->current.word;
        fd=0;
        for(size_t i=0;i<n.length;i++) {
            int number=n.start[i]-'0';
            if(fd>(INT_MAX-number)/10){p->error=SH_INVALID;return 0;}
            fd=fd*10+number;
        }
        advance(p);
    }
    enum token_kind op=p->current.kind;
    if(!redirection(op)){syntax(p);return 0;}
    if(fd<0)fd=op==T_IN || op==T_DUPIN || op==T_INOUT || op==T_HERE || op==T_HERE_TABS?0:1;
    advance(p);
    if(p->current.kind!=T_WORD){syntax(p);return 0;}
    struct redirect *entry=allocate(&p->pool,sizeof *entry);
    if(!entry)return 0;
    *entry=(struct redirect){.kind=op,.word=p->current.word,.fd=fd};
    if(op==T_HERE || op==T_HERE_TABS) {
        if(p->last_here)p->last_here->pending=entry;
        else p->first_here=entry;
        p->last_here=entry;
    }
    **tail=entry;
    *tail=&entry->next;
    advance(p);
    return 1;
}

static int end_kind(struct parser *p,const char *const *stops,enum token_kind closing)
{
    if(closing!=T_END && p->current.kind==closing)return 1;
    if(stops)for(;*stops;stops++)if(keyword(p,*stops))return 1;
    return 0;
}

static int if_clause(struct parser *p,struct command *cmd)
{
    static const char *const then[]={"then",NULL};
    static const char *const end[]={"elif","else","fi",NULL};
    static const char *const fi[]={"fi",NULL};
    cmd->test=parse_list(p,then,T_END);
    if(!cmd->test || !require_word(p,"then")){syntax(p);return 0;}
    cmd->body=parse_list(p,end,T_END);
    if(!cmd->body){syntax(p);return 0;}
    if(keyword(p,"elif")) {
        if(++p->nesting>=MAX_NESTING){p->error=SH_INVALID;return 0;}
        advance(p);
        struct list *list=allocate(&p->pool,sizeof *list);
        struct pipeline *pipe=allocate(&p->pool,sizeof *pipe);
        struct command *next=allocate(&p->pool,sizeof *next);
        if(!list || !pipe || !next)return 0;
        cmd->otherwise=list;list->pipes=pipe;pipe->commands=next;pipe->count=1;
        next->kind=IF;
        int ok=if_clause(p,next);
        p->nesting--;
        return ok;
    }
    if(keyword(p,"else")) {
        advance(p);
        cmd->otherwise=parse_list(p,fi,T_END);
        if(!cmd->otherwise){syntax(p);return 0;}
    }
    return require_word(p,"fi");
}

static int for_clause(struct parser *p,struct command *cmd)
{
    static const char *const done[]={"done",NULL};
    if(p->current.kind!=T_WORD){syntax(p);return 0;}
    cmd->name=p->current.word;
    if(!cmd->name.length || !name_start(cmd->name.start[0])){p->error=SH_INVALID;return 0;}
    for(size_t i=1;i<cmd->name.length;i++)
        if(!name_char(cmd->name.start[i])){p->error=SH_INVALID;return 0;}
    advance(p);
    if(keyword(p,"in")) {
        cmd->explicit_words=1;
        advance(p);
        struct words **tail=&cmd->words;
        while(p->current.kind==T_WORD)if(!add_word(p,&tail))return 0;
    }
    if(p->current.kind!=T_NL && p->current.kind!=T_SEMI){syntax(p);return 0;}
    advance(p);
    newlines(p);
    if(!require_word(p,"do"))return 0;
    cmd->body=parse_list(p,done,T_END);
    if(!cmd->body){syntax(p);return 0;}
    return require_word(p,"done");
}

static int is_control_word(struct parser *p)
{
    static const char *const words[]={"then","else","elif","fi","do","done","}","esac",NULL};
    for(unsigned i=0;words[i];i++)if(keyword(p,words[i]))return 1;
    return 0;
}

static int case_clause(struct parser *p,struct command *cmd)
{
    static const char *const end[]={"esac",NULL};
    if(p->current.kind!=T_WORD){syntax(p);return 0;}
    cmd->name=p->current.word;
    advance(p);newlines(p);
    if(!require_word(p,"in"))return 0;
    newlines(p);
    struct arm **tail=&cmd->arms;
    while(!keyword(p,"esac")) {
        struct arm *arm=allocate(&p->pool,sizeof *arm);
        if(!arm)return 0;
        *tail=arm;
        tail=&arm->next;
        if(p->current.kind==T_LPAREN)advance(p);
        struct words **words=&arm->patterns;
        for(;;) {
            if(p->current.kind!=T_WORD){syntax(p);return 0;}
            if(!add_word(p,&words))return 0;
            if(p->current.kind!=T_PIPE)break;
            advance(p);
        }
        if(p->current.kind!=T_RPAREN){syntax(p);return 0;}
        advance(p);
        arm->body=parse_list(p,end,T_ENDARM);
        if(p->error || p->pool.failed)return 0;
        if(p->current.kind!=T_ENDARM)break;
        advance(p);newlines(p);
    }
    return require_word(p,"esac");
}

static int function_name(struct parser *p)
{
    if(p->current.kind!=T_WORD)return 0;
    struct word name=p->current.word;
    if(!name.length || !name_start(name.start[0]))return 0;
    for(size_t i=1;i<name.length;i++)if(!name_char(name.start[i]))return 0;
    const char *scan=p->cursor;
    return lexer(&scan).kind==T_LPAREN;
}

static struct command *parse_command(struct parser *p)
{
    if(p->nesting>=MAX_NESTING){p->error=SH_INVALID;return NULL;}
    struct command *cmd=allocate(&p->pool,sizeof *cmd);
    if(!cmd)return NULL;
    struct redirect **redirs=&cmd->redirects;
    p->nesting++;
    if(keyword(p,"case")) {
        cmd->kind=CASE;
        advance(p);
        if(!case_clause(p,cmd))return NULL;
    } else if(function_name(p) && !keyword(p,"if") && !keyword(p,"while") && !keyword(p,"until")) {
        cmd->kind=FUNCTION;
        cmd->name=p->current.word;
        advance(p);advance(p);
        if(p->current.kind!=T_RPAREN){syntax(p);return NULL;}
        advance(p);newlines(p);
        const char *start=p->current.word.start;
        struct command *body=parse_command(p);
        if(!body || body->kind==SIMPLE || body->kind==FUNCTION) {syntax(p);return NULL;}
        cmd->source=(struct word){start,(size_t)(p->current.word.start-start)};
    } else if(keyword(p,"if")) {
        cmd->kind=IF;
        advance(p);
        if(!if_clause(p,cmd))return NULL;
    } else if(keyword(p,"while") || keyword(p,"until")) {
        static const char *const do_word[]={"do",NULL};
        static const char *const done[]={"done",NULL};
        cmd->kind=keyword(p,"while")?WHILE:UNTIL;
        advance(p);
        cmd->test=parse_list(p,do_word,T_END);
        if(!cmd->test || !require_word(p,"do")){syntax(p);return NULL;}
        cmd->body=parse_list(p,done,T_END);
        if(!cmd->body || !require_word(p,"done")){syntax(p);return NULL;}
    } else if(keyword(p,"for")) {
        cmd->kind=FOR;
        advance(p);
        if(!for_clause(p,cmd))return NULL;
    } else if(keyword(p,"{") || p->current.kind==T_LPAREN) {
        static const char *const brace[]={"}",NULL};
        cmd->kind=keyword(p,"{")?GROUP:SUBSHELL;
        advance(p);
        cmd->body=parse_list(p,cmd->kind==GROUP?brace:NULL,
                            cmd->kind==GROUP?T_END:T_RPAREN);
        if(!cmd->body){syntax(p);return NULL;}
        if(cmd->kind==GROUP) {
            if(!require_word(p,"}"))return NULL;
        } else if(p->current.kind==T_RPAREN)advance(p);
        else {syntax(p);return NULL;}
    } else {
        struct words **tail=&cmd->words;
        if(is_control_word(p)){p->error=SH_INVALID;return NULL;}
        while(p->current.kind==T_WORD || p->current.kind==T_IO || redirection(p->current.kind)) {
            if(p->current.kind==T_WORD) {
                if(!add_word(p,&tail))return NULL;
            } else if(!add_redirect(p,&redirs))return NULL;
        }
        if(!cmd->words && !cmd->redirects){syntax(p);return NULL;}
    }
    while(p->current.kind==T_IO || redirection(p->current.kind))
        if(!add_redirect(p,&redirs))return NULL;
    p->nesting--;
    return cmd;
}

static struct pipeline *parse_pipes(struct parser *p)
{
    struct pipeline *head=NULL,**tail=&head;
    enum token_kind condition=T_END;
    for(;;) {
        struct pipeline *pipe=allocate(&p->pool,sizeof *pipe);
        if(!pipe)return NULL;
        *tail=pipe;
        tail=&pipe->next;
        pipe->test=condition;
        if(keyword(p,"!")){pipe->invert=1;advance(p);}
        struct command **right=&pipe->commands;
        for(;;) {
            if(pipe->count==MAX_PIPE_STAGES){p->error=SH_INVALID;return NULL;}
            struct command *cmd=parse_command(p);
            if(!cmd)return NULL;
            *right=cmd;
            right=&cmd->next;
            pipe->count++;
            if(p->current.kind!=T_PIPE)break;
            advance(p);newlines(p);
        }
        condition=p->current.kind;
        if(condition!=T_AND && condition!=T_OR)return head;
        advance(p);
        newlines(p);
    }
}

static struct list *parse_list(struct parser *p,const char *const *stops,enum token_kind closing)
{
    struct list *head=NULL,**tail=&head;
    newlines(p);
    while(!p->error && p->current.kind!=T_END && !end_kind(p,stops,closing)) {
        struct list *line=allocate(&p->pool,sizeof *line);
        if(!line)return NULL;
        line->pipes=parse_pipes(p);
        if(!line->pipes)return NULL;
        *tail=line;
        tail=&line->next;
        if(p->current.kind==T_END || p->current.kind==closing)break;
        if(!separator(p->current.kind)){syntax(p);return NULL;}
        line->background=p->current.kind==T_AMP;
        advance(p);
        newlines(p);
    }
    return head;
}

struct sh_var { struct sh_var *next;char *name,*value;int exported; };
enum {SH_PROC_RUNNING,SH_PROC_STOPPED,SH_PROC_EXITED};
struct sh_job {
    struct sh_job *next;
    pid_t pgid,pids[MAX_PIPE_STAGES];
    int statuses[MAX_PIPE_STAGES];
    unsigned char states[MAX_PIPE_STAGES];
    struct termios terminal;
    unsigned count,id;
    int done,stopped,notified,terminal_saved;
};
static unsigned next_job_id=1;
static struct termios shell_terminal;
static int shell_terminal_saved;

static struct sh_var *variable(struct shell *sh,const char *name)
{
    for(struct sh_var *var=sh->variables;var;var=var->next)
        if(!strcmp(name,var->name))return var;
    return NULL;
}

const char *sh_value(struct shell *sh,const char *name)
{
    struct sh_var *var=variable(sh,name);
    return var?var->value:getenv(name);
}

static int assign(struct shell *sh,const char *name,const char *value,int exported)
{
    if(sh->options&SH_ALLEXPORT)exported=1;
    struct sh_var *var=variable(sh,name);
    char *copy=strdup(value);
    if(!copy)return -1;
    struct sh_var *created=NULL;
    if(!var) {
        created=calloc(1,sizeof *created);
        if(!created || !(created->name=strdup(name))){free(created);free(copy);return -1;}
        created->exported=getenv(name)!=NULL;
        var=created;
    }
    if((exported || var->exported) && setenv(name,value,1)<0) {
        if(created){free(created->name);free(created);}
        free(copy);
        return -1;
    }
    if(created){var->next=sh->variables;sh->variables=var;}
    free(var->value);
    var->value=copy;
    if(!strcmp(name,"OPTIND"))sh->opt_offset=0;
    var->exported|=exported;
    return 0;
}

static int unassign(struct shell *sh,const char *name)
{
    if(unsetenv(name)<0)return -1;
    struct sh_var **link=&sh->variables;
    while(*link && strcmp(name,(*link)->name))link=&(*link)->next;
    if(*link) {
        struct sh_var *var=*link;
        *link=var->next;
        free(var->name);free(var->value);free(var);
    }
    return 0;
}

static int wait_result(int raw)
{
    if(WIFEXITED(raw))return WEXITSTATUS(raw);
    if(WIFSTOPPED(raw))return 128+WSTOPSIG(raw);
    if(WIFCONTINUED(raw))return 0;
    return 128+WTERMSIG(raw);
}

static int collect(pid_t pid)
{
    int raw;
    pid_t got;
    do {got=waitpid(pid,&raw,0);}while(got<0 && errno==EINTR);
    return got<0?127:wait_result(raw);
}

static char *capture(struct shell *sh,const char *begin,size_t length)
{
    char *source=strndup(begin,length);
    int fds[2];
    if(!source)return NULL;
    if(pipe(fds)<0){free(source);return NULL;}
    pid_t child=fork();
    if(child==0) {
        close(fds[0]);
        if(fds[1]!=1) {
            if(dup2(fds[1],1)<0)_exit(1);
            close(fds[1]);
        }
        if(sh->boot_console){close(3);sh->boot_console=0;}
        sh_trap_child(sh);
        sh->jobs=NULL;
        int result=sh_eval(sh,source,1);
        _exit(sh_finish(sh,result<0?2:result));
    }
    free(source);
    close(fds[1]);
    if(child<0){close(fds[0]);return NULL;}
    struct text output={0};
    char buffer[512];
    int saved=0;
    for(;;) {
        ssize_t n=read(fds[0],buffer,sizeof buffer);
        if(n<0 && errno==EINTR)continue;
        if(n<0){saved=errno;break;}
        if(!n)break;
        for(ssize_t i=0;i<n;i++)
            if(buffer[i] && append(&output,buffer+i,1)<0){saved=errno;break;}
        if(saved)break;
    }
    close(fds[0]);
    sh->last_substitution=collect(child);
    sh->substituted=1;
    if(saved){free(output.bytes);errno=saved;return NULL;}
    if(!output.bytes)return strdup("");
    while(output.used && output.bytes[output.used-1]=='\n')output.used--;
    output.bytes[output.used]=0;
    return output.bytes;
}

struct arguments { char **v; unsigned count,capacity; };

static void release(struct arguments *a)
{
    for(unsigned i=0;i<a->count;i++)free(a->v[i]);
    free(a->v);
    *a=(struct arguments){0};
}

static int push(struct arguments *a,const char *s)
{
    if(a->count>=SOURCE_LIMIT/2){errno=E2BIG;return -1;}
    if(a->count+2>a->capacity) {
        unsigned cap=a->capacity?a->capacity*2:8;
        char **v=realloc(a->v,cap*sizeof *v);
        if(!v)return -1;
        a->v=v;a->capacity=cap;
    }
    char *copy=strdup(s);
    if(!copy)return -1;
    a->v[a->count++]=copy;
    a->v[a->count]=NULL;
    return 0;
}

enum expansion { NORMAL, SCALAR, PATTERN, HEREDOC };
struct field {
    struct text text,pattern;
    int present,magic,pending,noglob;
    enum expansion mode;
    struct arguments *args;
};

static int finish_field(struct field *f)
{
    if(!f->present && f->mode==NORMAL)return 0;
    const char *s=f->text.bytes?f->text.bytes:"";
    int rc=0;
    if(f->mode==PATTERN)s=f->pattern.bytes?f->pattern.bytes:"";
    if(f->mode==NORMAL && f->magic && !f->noglob) {
        glob_t result={0};
        int match=glob(f->pattern.bytes,0,NULL,&result);
        if(match==GLOB_NOMATCH)rc=push(f->args,s);
        else if(match){errno=ENOMEM;rc=-1;}
        else for(size_t i=0;i<result.gl_pathc;i++) {
            rc=push(f->args,result.gl_pathv[i]);
            if(rc<0)break;
        }
        globfree(&result);
    } else rc=push(f->args,s);
    if(f->text.bytes)f->text.bytes[0]=0;
    if(f->pattern.bytes)f->pattern.bytes[0]=0;
    f->text.used=f->pattern.used=0;
    f->present=f->magic=f->pending=0;
    return rc;
}

static int field_char(struct field *f,char c,int quoted)
{
    if(f->pending && finish_field(f)<0)return -1;
    f->pending=0;
    f->present=1;
    if(append(&f->text,&c,1)<0)return -1;
    if(f->mode==SCALAR || f->mode==HEREDOC)return 0;
    if(!quoted && strchr("*?[",c))f->magic=1;
    if((c=='\\' || (quoted && strchr("*?[]-",c))) && append(&f->pattern,"\\",1)<0)return -1;
    return append(&f->pattern,&c,1);
}

static const char *ifs(struct shell *sh)
{
    const char *s=sh_value(sh,"IFS");
    return s?s:" \t\n";
}

static int field_string(struct shell *sh,struct field *f,const char *s,int quoted)
{
    const char *delim=ifs(sh);
    if(quoted && !*s) {
        if(f->pending && finish_field(f)<0)return -1;
        f->present=1;
    }
    for(;*s;s++) {
        if(!quoted && f->mode==NORMAL && strchr(delim,*s)) {
            if(blank(*s) || *s=='\n')f->pending=f->present;
            else {
                f->present=1;
                if(finish_field(f)<0)return -1;
            }
        } else if(field_char(f,*s,quoted)<0)return -1;
    }
    return 0;
}

static int expand(struct shell *,struct word,enum expansion,struct arguments *,unsigned);

static char *scalar(struct shell *sh,struct word word,enum expansion mode,unsigned depth)
{
    struct arguments args={0};
    if(expand(sh,word,mode,&args,depth)<0){release(&args);return NULL;}
    char *result=args.v[0];
    free(args.v);
    return result;
}

static const struct { const char *name; char letter; unsigned flag; } options[]={
    {"allexport",'a',SH_ALLEXPORT},{"noclobber",'C',SH_NOCLOBBER},
    {"noglob",'f',SH_NOGLOB},{"pipefail",0,SH_PIPEFAIL},{NULL,0,0}
};

static const char *special(struct shell *sh,const char *key,char buf[32])
{
    if(!strcmp(key,"0"))return sh->name;
    if(!strcmp(key,"$"))snprintf(buf,32,"%ld",(long)sh->pid);
    else if(!strcmp(key,"?"))snprintf(buf,32,"%d",sh->status);
    else if(!strcmp(key,"#"))snprintf(buf,32,"%u",sh->argc);
    else if(!strcmp(key,"-")){
        unsigned len=0;
        for(unsigned i=0;options[i].name;i++)
            if(options[i].letter && (sh->options&options[i].flag))buf[len++]=options[i].letter;
        buf[len]=0;
    }
    else if(!strcmp(key,"!")) {
        if(!sh->background)return NULL;
        snprintf(buf,32,"%ld",(long)sh->background);
    } else if(digit(*key)) {
        unsigned long n=strtoul(key,NULL,10);
        return n && n<=sh->argc?sh->args[n-1]:NULL;
    } else return sh_value(sh,key);
    return buf;
}

static int positional(struct shell *sh,struct field *f,int quoted,int separate)
{
    char join=*ifs(sh);
    for(unsigned i=0;i<sh->argc;i++) {
        if(i) {
            if(separate && f->mode==NORMAL) {
                if(finish_field(f)<0)return -1;
            } else if(join && field_char(f,join,quoted)<0)return -1;
        }
        if(field_string(sh,f,sh->args[i],quoted)<0)return -1;
    }
    if(!sh->argc && quoted && !separate)f->present=1;
    return 0;
}

static int trim(struct shell *sh,struct field *f,const char *s,char op,int longest,
                struct word pattern,int quoted,unsigned depth)
{
    char *pat=scalar(sh,pattern,PATTERN,depth+1);
    char *copy=strdup(s);
    if(!pat || !copy){free(pat);free(copy);return -1;}
    size_t len=strlen(s);
    const char *result=s;
    for(size_t i=0;i<=len;i++) {
        size_t n=longest?len-i:i;
        if(op=='#') {
            copy[n]=0;
            if(!fnmatch(pat,copy,0)){result=s+n;break;}
            copy[n]=s[n];
        } else if(!fnmatch(pat,s+len-n,0)) {
            copy[len-n]=0;result=copy;break;
        }
    }
    int rc=field_string(sh,f,result,quoted);
    free(pat);free(copy);
    return rc;
}

static int parameter(struct shell *sh,struct field *f,const char *p,const char *end,
                     int quoted,unsigned depth)
{
    int length=p+1<end && *p=='#';
    if(length)p++;
    const char *start=p;
    if(p<end && name_start(*p))while(p<end && name_char(*p))p++;
    else if(p<end && digit(*p))while(p<end && digit(*p))p++;
    else if(p<end && strchr("!@*#?$-",*p))p++;
    else {errno=EINVAL;return -1;}
    if(p==end && (*start=='@' || *start=='*') && !length)
        return positional(sh,f,quoted,*start=='@');
    char *name=strndup(start,(size_t)(p-start));
    if(!name)return -1;
    char buf[32];
    const char *s=special(sh,name,buf);
    int rc=0;
    if(length) {
        if(p!=end){errno=EINVAL;rc=-1;}
        else {
            size_t n=(*start=='@' || *start=='*')?sh->argc:s?strlen(s):0;
            snprintf(buf,sizeof buf,"%zu",n);
            rc=field_string(sh,f,buf,quoted);
        }
    } else if(p==end)rc=field_string(sh,f,s?s:"",quoted);
    else if(*p=='%' || *p=='#') {
        char op=*p++;
        int longest=p<end && *p==op;
        p+=longest;
        rc=trim(sh,f,s?s:"",op,longest,(struct word){p,(size_t)(end-p)},quoted,depth);
    } else {
        int colon=*p==':';
        p+=colon;
        int empty=!s || (colon && !*s);
        if(p==end || !strchr("-=+?",*p)){errno=EINVAL;rc=-1;}
        else {
            char op=*p++;
            if(empty!=(op=='+')) {
                char *replacement=scalar(sh,(struct word){p,(size_t)(end-p)},SCALAR,depth+1);
                if(!replacement)rc=-1;
                else if(op=='?') {
                    dprintf(2,"pks: %s: %s\n",name,*replacement?replacement:"unset parameter");
                    errno=EINVAL;rc=-1;
                } else if(op=='=' && (!name_valid(name) || assign(sh,name,replacement,0)<0))rc=-1;
                else rc=field_string(sh,f,replacement,quoted);
                free(replacement);
            } else rc=field_string(sh,f,op=='+'?"":s,quoted);
        }
    }
    free(name);
    return rc;
}

static int expand(struct shell *sh,struct word word,enum expansion mode,
                  struct arguments *args,unsigned depth)
{
    if(depth>=MAX_NESTING){errno=ELOOP;return -1;}
    const char *p=word.start,*end=p+word.length;
    struct field f={.args=args,.mode=mode,.noglob=sh->options&SH_NOGLOB};
    int rc=-1;
    char quote=0;
    if(mode!=HEREDOC && p<end && *p=='~' && (p+1==end || p[1]=='/')) {
        const char *home=sh_value(sh,"HOME");
        if(home) {
            if(field_string(sh,&f,home,1)<0)goto done;
            p++;
        }
    }
    while(p<end) {
        char c=*p++;
        if(c==quote){quote=0;continue;}
        if(mode!=HEREDOC && !quote && (c=='\'' || c=='"')) {
            quote=c;
            if(p<end && *p==c && field_string(sh,&f,"",1)<0)goto done;
            continue;
        }
        if(c=='\\' && quote!='\'' && p<end &&
           (mode==HEREDOC?strchr("\\$`\n",*p)!=NULL:(!quote || strchr("\\\"$`\n",*p)))) {
            if(*p!='\n' && field_char(&f,*p,1)<0)goto done;
            p++;
            continue;
        }
        if(c=='`' && quote!='\'') {
            const char *start=p;
            while(p<end && *p!='`') {
                if(*p=='\\' && p+1<end)p++;
                p++;
            }
            if(p==end){errno=EINVAL;goto done;}
            char *output=capture(sh,start,(size_t)(p-start));
            if(!output)goto done;
            int bad=field_string(sh,&f,output,quote);
            free(output);
            if(bad<0)goto done;
            p++;
            continue;
        }
        if(c!='$' || quote=='\'' || p==end) {
            if(field_char(&f,c,quote)<0)goto done;
            continue;
        }
        if(*p=='(' || *p=='{') {
            char open=*p++;
            const char *close=substitution_end(p,open=='('?')':'}',0);
            if(!close || close>=end){errno=EINVAL;goto done;}
            if(open=='{') {
                if(parameter(sh,&f,p,close,quote,depth)<0)goto done;
            } else if(p+1<close && *p=='(' && close[-1]==')') {
                char *formula=scalar(sh,(struct word){p+1,(size_t)(close-p-2)},SCALAR,depth+1);
                if(!formula)goto done;
                long number;
                int bad=sh_arithmetic(sh,formula,&number);
                free(formula);
                if(bad<0)goto done;
                char buf[32];
                snprintf(buf,sizeof buf,"%ld",number);
                if(field_string(sh,&f,buf,quote)<0)goto done;
            } else {
                char *output=capture(sh,p,(size_t)(close-p));
                if(!output)goto done;
                int bad=field_string(sh,&f,output,quote);
                free(output);
                if(bad<0)goto done;
            }
            p=close+1;
        } else {
            const char *start=p;
            if(name_start(*p))while(p<end && name_char(*p))p++;
            else if(digit(*p) || strchr("@*!?#$-",*p))p++;
            else {if(field_char(&f,'$',quote)<0)goto done;continue;}
            if(parameter(sh,&f,start,p,quote,depth)<0)goto done;
        }
    }
    rc=finish_field(&f);
done:
    free(f.text.bytes);
    free(f.pattern.bytes);
    return rc;
}

struct sh_function {struct sh_function *next;char *name,*body;};
enum control { NORMAL_FLOW, BREAK_LOOP, NEXT_LOOP, RETURN_FUNCTION };

static int define_function(struct shell *sh,struct command *cmd)
{
    char *name=strndup(cmd->name.start,cmd->name.length);
    char *body=strndup(cmd->source.start,cmd->source.length);
    if(!name || !body){free(name);free(body);return 1;}
    struct sh_function *fn=sh->functions;
    while(fn && strcmp(fn->name,name))fn=fn->next;
    if(fn){free(name);free(fn->body);}
    else {
        fn=malloc(sizeof *fn);
        if(!fn){free(name);free(body);return 1;}
        fn->name=name;fn->next=sh->functions;sh->functions=fn;
    }
    fn->body=body;
    return 0;
}

static void free_vector(char **v)
{
    if(v)for(unsigned i=0;v[i];i++)free(v[i]);
    free(v);
}

static int set_arguments(struct shell *sh,char **args)
{
    struct arguments a={0};
    for(;*args;args++)if(push(&a,*args)<0){release(&a);return 1;}
    free_vector(sh->owned_args);
    sh->owned_args=sh->args=a.v;sh->argc=a.count;
    return 0;
}

static int call_function(struct shell *sh,struct sh_function *fn,unsigned n,char **v)
{
    char *source=strdup(fn->body);
    if(!source)return 1;
    char **old=sh->args,**owned=sh->owned_args;
    unsigned count=sh->argc;
    sh->args=v;sh->argc=n;sh->owned_args=NULL;
    sh->call_depth++;
    int result=sh_eval(sh,source,1);
    sh->call_depth--;
    if(sh->flow==RETURN_FUNCTION)sh->flow=NORMAL_FLOW;
    free_vector(sh->owned_args);
    sh->args=old;sh->argc=count;sh->owned_args=owned;
    free(source);
    return result;
}

static int parse_number(const char *s,int *out,int base)
{
    char *end;
    errno=0;
    long n=strtol(s,&end,base);
    if(errno || end==s || *end || n<0 || n>INT_MAX)return -1;
    *out=(int)n;
    return 0;
}

static void job_update(struct sh_job *job,unsigned i,int raw)
{
    job->statuses[i]=raw;
    if(WIFSTOPPED(raw))job->states[i]=SH_PROC_STOPPED;
    else if(WIFCONTINUED(raw))job->states[i]=SH_PROC_RUNNING;
    else job->states[i]=SH_PROC_EXITED;
}

static void job_state(struct sh_job *job)
{
    unsigned live=0,running=0;
    for(unsigned i=0;i<job->count;i++) {
        if(job->states[i]==SH_PROC_EXITED)continue;
        live++;
        if(job->states[i]==SH_PROC_RUNNING)running++;
    }
    job->done=!live;
    job->stopped=live && !running;
}

static void job_refresh(struct sh_job *job)
{
    for(unsigned i=0;i<job->count;i++) {
        if(job->states[i]==SH_PROC_EXITED)continue;
        int raw;
        for(;;) {
            pid_t got=waitpid(job->pids[i],&raw,WNOHANG|WUNTRACED|WCONTINUED);
            if(got!=job->pids[i]) {
                if(got<0 && errno==ECHILD)job->states[i]=SH_PROC_EXITED;
                break;
            }
            job_update(job,i,raw);
            if(job->states[i]==SH_PROC_EXITED)break;
        }
    }
    job_state(job);
}

static int job_result(const struct sh_job *job,int pipefail)
{
    if(job->stopped) {
        for(unsigned i=0;i<job->count;i++)
            if(job->states[i]==SH_PROC_STOPPED)return wait_result(job->statuses[i]);
    }
    if(pipefail) {
        for(unsigned i=job->count;i;i--) {
            int status=wait_result(job->statuses[i-1]);
            if(status)return status;
        }
        return 0;
    }
    return job->count?wait_result(job->statuses[job->count-1]):0;
}

static void job_link(struct shell *sh,struct sh_job *job)
{
    for(struct sh_job *it=sh->jobs;it;it=it->next)if(it==job)return;
    if(!job->id) {
        job->id=next_job_id++;
        if(!next_job_id)next_job_id=1;
    }
    job->next=sh->jobs;
    sh->jobs=job;
}

static void job_unlink(struct shell *sh,struct sh_job *job)
{
    struct sh_job **link=&sh->jobs;
    while(*link && *link!=job)link=&(*link)->next;
    if(*link)*link=job->next;
    job->next=NULL;
}

static int foreground_group(pid_t pgid)
{
    pid_t previous=tcgetpgrp(0);
    int save_shell=previous>0 && previous==getpgrp() && pgid!=previous;
    struct termios prior;
    int have_shell=save_shell && tcgetattr(0,&prior)==0;
    sigset_t block,old;
    sigemptyset(&block);sigaddset(&block,SIGTTOU);
    if(sigprocmask(SIG_BLOCK,&block,&old)<0)return -1;
    int result=tcsetpgrp(0,pgid),saved=errno;
    if(sigprocmask(SIG_SETMASK,&old,NULL)<0 && !result)return -1;
    errno=saved;
    if(!result && have_shell){shell_terminal=prior;shell_terminal_saved=1;}
    return result;
}

static void restore_shell_terminal(void)
{
    if(shell_terminal_saved) {
        (void)tcsetattr(0,TCSADRAIN,&shell_terminal);
        shell_terminal_saved=0;
    }
}

static void collect_jobs(struct shell *sh,int verbose)
{
    for(struct sh_job *job=sh->jobs;job;job=job->next) {
        int was_done=job->done,was_stopped=job->stopped;
        job_refresh(job);
        if(verbose && job->done && !was_done) {
            dprintf(1,"[%u] Done %ld\n",job->id,(long)job->pgid);
            job->notified=1;
        } else if(verbose && job->stopped && !was_stopped) {
            dprintf(1,"[%u] Stopped %ld\n",job->id,(long)job->pgid);
            job->notified=1;
        }
    }
}

static struct sh_job *job_find(struct shell *sh,pid_t pid)
{
    for(struct sh_job *job=sh->jobs;job;job=job->next) {
        if(!pid || job->pgid==pid)return job;
        for(unsigned i=0;i<job->count;i++)if(job->pids[i]==pid)return job;
    }
    return NULL;
}

static int job_wait(struct shell *sh,struct sh_job *job,int foreground)
{
    if(foreground && sh->interactive) {
        pid_t current=tcgetpgrp(0);
        if(current<0 || (current!=job->pgid && foreground_group(job->pgid)<0)) {
            job_link(sh,job);
            return 1;
        }
    }
    int interrupted=0;
    job_refresh(job);
    while(!job->done && !job->stopped) {
        unsigned i=0;
        while(i<job->count && job->states[i]!=SH_PROC_RUNNING)i++;
        if(i==job->count)break;
        int raw;
        pid_t got=waitpid(job->pids[i],&raw,WUNTRACED|WCONTINUED);
        if(got==job->pids[i])job_update(job,i,raw);
        else if(got<0 && errno==EINTR)continue;
        else if(got<0 && errno==ECHILD)job->states[i]=SH_PROC_EXITED;
        else if(got<0){interrupted=127;break;}
        job_state(job);
    }
    job_refresh(job);
    if(foreground && sh->interactive) {
        if(job->stopped && tcgetattr(0,&job->terminal)==0)job->terminal_saved=1;
        if(foreground_group(getpgrp())<0 && !interrupted)interrupted=1;
        restore_shell_terminal();
    }
    if(interrupted) {
        job_link(sh,job);
        return interrupted;
    }
    if(job->done) {
        int result=job_result(job,!!(sh->options&SH_PIPEFAIL));
        job_unlink(sh,job);free(job);
        return result;
    }
    if(job->stopped) {
        job_link(sh,job);
        if(!job->notified) {
            dprintf(1,"[%u] Stopped %ld\n",job->id,(long)job->pgid);
            job->notified=1;
        }
        return job_result(job,!!(sh->options&SH_PIPEFAIL));
    }
    return 127;
}

static int wait_job(struct shell *sh,pid_t pid)
{
    struct sh_job *job=job_find(sh,pid);
    return job?job_wait(sh,job,0):127;
}

static struct sh_job *job_spec(struct shell *sh,const char *spec)
{
    if(!spec)return sh->jobs;
    if(*spec=='%') {
        if(!spec[1] || !strcmp(spec,"%" ) || !strcmp(spec,"%+"))return sh->jobs;
        if(!strcmp(spec,"%-"))return sh->jobs?sh->jobs->next:NULL;
        int id;
        if(parse_number(spec+1,&id,10)<0 || !id)return NULL;
        for(struct sh_job *job=sh->jobs;job;job=job->next)
            if(job->id==(unsigned)id)return job;
        return NULL;
    }
    int pid;
    return parse_number(spec,&pid,10)<0 || !pid?NULL:job_find(sh,pid);
}

static int list_jobs(struct shell *sh,int n,char **v)
{
    int mode=0,pos=1;
    if(pos<n && v[pos][0]=='-' && v[pos][1]) {
        if(!strcmp(v[pos],"-l"))mode=1;
        else if(!strcmp(v[pos],"-p"))mode=2;
        else return 2;
        pos++;
    }
    collect_jobs(sh,0);
    if(pos==n) {
        for(struct sh_job *job=sh->jobs;job;job=job->next) {
            if(mode==2) {if(dprintf(1,"%ld\n",(long)job->pgid)<0)return 1;continue;}
            const char *state=job->done?"Done":job->stopped?"Stopped":"Running";
            if(mode==1) {
                for(unsigned i=0;i<job->count;i++)
                    if(dprintf(1,"[%u] %-7s %ld\n",job->id,state,(long)job->pids[i])<0)return 1;
            } else if(dprintf(1,"[%u] %-7s %ld\n",job->id,state,(long)job->pgid)<0)return 1;
        }
        return 0;
    }
    int result=0;
    for(;pos<n;pos++) {
        struct sh_job *job=job_spec(sh,v[pos]);
        if(!job){result=1;continue;}
        if(mode==2) {if(dprintf(1,"%ld\n",(long)job->pgid)<0)return 1;continue;}
        const char *state=job->done?"Done":job->stopped?"Stopped":"Running";
        if(mode==1) {
            for(unsigned i=0;i<job->count;i++)
                if(dprintf(1,"[%u] %-7s %ld\n",job->id,state,(long)job->pids[i])<0)return 1;
        } else if(dprintf(1,"[%u] %-7s %ld\n",job->id,state,(long)job->pgid)<0)return 1;
    }
    return result;
}

static int foreground_job(struct shell *sh,int n,char **v)
{
    if(!sh->interactive || n>2)return 1;
    collect_jobs(sh,0);
    struct sh_job *job=job_spec(sh,n==2?v[1]:NULL);
    if(!job)return 1;
    if(foreground_group(job->pgid)<0)return 1;
    if(job->terminal_saved)(void)tcsetattr(0,TCSADRAIN,&job->terminal);
    if(job->stopped) {
        if(kill(-job->pgid,SIGCONT)<0)return 1;
        for(unsigned i=0;i<job->count;i++)
            if(job->states[i]==SH_PROC_STOPPED)job->states[i]=SH_PROC_RUNNING;
        job->stopped=0;job->notified=0;
    }
    return job_wait(sh,job,1);
}

static int background_job(struct shell *sh,int n,char **v)
{
    if(!sh->interactive || n>2)return 1;
    collect_jobs(sh,0);
    struct sh_job *job=job_spec(sh,n==2?v[1]:NULL);
    if(!job || job->done)return 1;
    if(kill(-job->pgid,SIGCONT)<0)return 1;
    for(unsigned i=0;i<job->count;i++)
        if(job->states[i]==SH_PROC_STOPPED)job->states[i]=SH_PROC_RUNNING;
    job->stopped=0;job->notified=0;
    return dprintf(1,"[%u] %ld\n",job->id,(long)job->pgid)<0;
}

static int change_directory(struct shell *sh,int n,char **args)
{
    int pos=1;
    if(n>1 && (!strcmp(args[pos],"--") || !strcmp(args[pos],"-P")))pos++;
    const char *path=pos==n?sh_value(sh,"HOME"):args[pos];
    int print=path && !strcmp(path,"-");
    if(print)path=sh_value(sh,"OLDPWD");
    if(n>pos+1 || !path || !*path){dprintf(2,"cd: expected directory\n");return 2;}
    char old[PATH_MAX],now[PATH_MAX];
    int previous=getcwd(old,sizeof old)!=NULL;
    if(chdir(path)<0){error("cd",path);return 1;}
    if(!getcwd(now,sizeof now))return 1;
    if(previous && assign(sh,"OLDPWD",old,1)<0)return 1;
    if(assign(sh,"PWD",now,1)<0)return 1;
    if(print)dprintf(1,"%s\n",now);
    return 0;
}

/* Classify characters while we still know which separators were quoted. */
static int read_fields(struct shell *sh,int count,char **v)
{
    int first=1,raw=count>1 && !strcmp(v[1],"-r");
    if(raw)first++;
    if(first<count && !strcmp(v[first],"--"))first++;
    if(first>=count)return 2;
    for(int i=first;i<count;i++)if(!name_valid(v[i]))return 2;
    struct text line={0},classes={0};
    const char *delim=ifs(sh);
    int rc=0,escape=0;
    for(;;) {
        char c;
        ssize_t size=read(0,&c,1);
        if(size<0 && errno==EINTR) {
            int sig=sh_trap_pending();
            if(!sig || sh->in_trap)continue;
            rc=128+sig;goto done;
        }
        if(size<=0){rc=1;break;}
        if(!c)continue;
        if(!escape && !raw && c=='\\'){escape=1;continue;}
        if(c=='\n') {
            if(!escape)break;
            escape=0;continue;
        }
        char kind=(escape || !strchr(delim,c))?'x':(blank(c)?'w':'s');
        if(append(&line,&c,1)<0 || append(&classes,&kind,1)<0){rc=1;goto done;}
        escape=0;
    }
    size_t pos=0;
    for(int i=first;i<count;i++) {
        while(pos<line.used && classes.bytes[pos]=='w')pos++;
        size_t start=pos;
        while(pos<line.used && classes.bytes[pos]=='x')pos++;
        size_t end=pos;
        while(pos<line.used && classes.bytes[pos]=='w')pos++;
        if(pos<line.used && classes.bytes[pos]=='s')pos++;
        while(pos<line.used && classes.bytes[pos]=='w')pos++;
        if(i+1==count && pos<line.used) {
            end=line.used;
            while(end>start && classes.bytes[end-1]=='w')end--;
        }
        if(line.bytes)line.bytes[end]=0;
        if(assign(sh,v[i],line.bytes?line.bytes+start:"",0)<0){rc=1;break;}
    }
done:
    free(classes.bytes);free(line.bytes);
    return rc;
}

static int export_args(struct shell *sh,int n,char **v)
{
    if(n==1 || (n==2 && !strcmp(v[1],"-p"))) {
        extern char **environ;
        for(char **entry=environ;entry && *entry;entry++) {
            const char *s=*entry,*eq=strchr(s,'=');
            if(!eq)continue;
            dprintf(1,"export %.*s='",(int)(eq-s),s);
            for(s=eq+1;*s;s++) {
                if(*s=='\'')sh_send(1,"'\\''",4);
                else sh_send(1,s,1);
            }
            sh_send(1,"'\n",2);
        }
        return 0;
    }
    for(int i=1;i<n;i++) {
        char *eq=strchr(v[i],'=');
        if(eq)*eq=0;
        if(!name_valid(v[i]))return 2;
        const char *data=eq?eq+1:sh_value(sh,v[i]);
        if(assign(sh,v[i],data?data:"",1)<0){error("export",v[i]);return 1;}
    }
    return 0;
}

int sh_init_options(struct shell *sh)
{
    return assign(sh,"OPTIND","1",0);
}

/* OPTIND counts arguments. A separate cursor remembers where a group
 * such as -abc stopped. An explicit assignment to OPTIND resets it. */
static int get_options(struct shell *sh,int n,char **v)
{
    if(n<3 || !name_valid(v[2]))return 2;
    const char *spec=v[1],*index=sh_value(sh,"OPTIND");
    char **args=n>3?v+3:sh->args;
    unsigned count=n>3?(unsigned)n-3:sh->argc;
    int start=1;
    if(index && (parse_number(index,&start,10)<0 || start<1))start=1;
    unsigned next=(unsigned)start;
    size_t cursor=sh->opt_offset;
    char opt[2]={'?',0},bad[2]={0};
    int silent=*spec==':',result=1;
    const char *argument=NULL;
    spec+=silent;
    const char *arg=next<=count?args[next-1]:NULL;
    if(cursor && next>1 && next-2<count && cursor<strlen(args[next-2]))arg=args[next-2];
    else {
        cursor=0;
        if(arg && arg[0]=='-' && arg[1]) {
            next++;
            if(strcmp(arg,"--"))cursor=1;
        }
    }
    if(cursor) {
        result=0;
        char c=arg[cursor++];
        const char *definition=c==':'?NULL:strchr(spec,c);
        if(!arg[cursor])cursor=0;
        if(!definition) {
            if(silent){bad[0]=c;argument=bad;}
            else dprintf(2,"%s: illegal option -%c\n",sh->name,c);
        } else {
            opt[0]=c;
            if(definition[1]==':') {
                if(cursor){argument=arg+cursor;cursor=0;}
                else if(next<=count)argument=args[next++-1];
                else if(silent){opt[0]=':';bad[0]=c;argument=bad;}
                else {opt[0]='?';dprintf(2,"%s: option -%c needs an argument\n",sh->name,c);}
            }
        }
    }
    char number[32];
    snprintf(number,sizeof number,"%u",next);
    if(assign(sh,"OPTIND",number,0)<0 || assign(sh,v[2],opt,0)<0)return 2;
    if(!result && (argument?assign(sh,"OPTARG",argument,0):unassign(sh,"OPTARG"))<0)return 2;
    sh->opt_offset=cursor;
    return result;
}

static int in_names(const char *name,const char *const *table)
{
    for(;*table;table++)if(!strcmp(*table,name))return 1;
    return 0;
}

static int describe(struct shell *sh,const char *name,int verbose,int standard_path)
{
    static const char *const builtins[]={
        ":",".","[","break","cd","command","continue","echo","eval","exec",
        "bg","exit","export","false","fg","getopts","jobs","printf","pwd","read","reap","return",
        "set","shift","shutdown","test","trap","true","type","umask","unset","wait",NULL
    };
    static const char *const keywords[]={
        "!","{","}","case","do","done","elif","else","esac","fi","for","if",
        "in","then","until","while",NULL
    };
    const char *kind=NULL,*found=name;
    if(in_names(name,keywords))kind="a shell keyword";
    for(struct sh_function *fn=sh->functions;!kind && fn;fn=fn->next)
        if(!strcmp(fn->name,name))kind="a shell function";
    if(!kind && in_names(name,builtins))kind="a shell builtin";
    char candidate[PATH_MAX];
    if(!kind) {
        const char *part=standard_path?NULL:sh_value(sh,"PATH");
        if(!part)part="/bin";
        if(strchr(name,'/'))part="";
        for(;;) {
            size_t len=strcspn(part,":");
            int written=snprintf(candidate,sizeof candidate,"%.*s%s%s",(int)len,part,len?"/":"",name);
            struct stat st;
            if(written>=0 && (size_t)written<sizeof candidate && !stat(candidate,&st) &&
               S_ISREG(st.st_mode) && access(candidate,X_OK)==0) {
                found=kind=candidate;break;
            }
            if(!part[len])break;
            part+=len+1;
        }
    }
    if(!kind) {
        if(verbose)dprintf(2,"%s: not found\n",name);
        return 127;
    }
    return (verbose?dprintf(1,"%s is %s\n",name,kind):dprintf(1,"%s\n",found))<0;
}

static int set_options(struct shell *sh,int n,char **v)
{
    unsigned flags=sh->options;
    int i=1,reset=0;
    while(i<n && (*v[i]=='-' || *v[i]=='+') && v[i][1]) {
        if(!strcmp(v[i],"--")){i++;reset=1;break;}
        int enable=*v[i]=='-';
        const char *letters=v[i++]+1;
        while(*letters){
            char letter=*letters++;
            const char *name=NULL;
            if(letter=='o'){
                if(*letters)return 2;
                if(i==n){
                    for(unsigned j=0;options[j].name;j++){
                        int on=!!(flags&options[j].flag);
                        if(enable)dprintf(1,"%s %s\n",options[j].name,on?"on":"off");
                        else dprintf(1,"set %so %s\n",on?"-":"+",options[j].name);
                    }
                    break;
                }
                name=v[i++];
            }
            unsigned j=0;
            while(options[j].name && (name?strcmp(options[j].name,name):options[j].letter!=letter))j++;
            if(!options[j].name)return 2;
            if(enable)flags|=options[j].flag;
            else flags&=~options[j].flag;
        }
    }
    if((reset || i<n) && set_arguments(sh,v+i))return 1;
    sh->options=flags;
    return 0;
}

static int builtin(struct shell *sh,int n,char **v)
{
    const char *name=v[0];
    if(!strcmp(name,":") || !strcmp(name,"true"))return 0;
    if(!strcmp(name,"false"))return 1;
    if(!strcmp(name,"test") || !strcmp(name,"["))return sh_test(n,v);
    if(!strcmp(name,"printf"))return sh_printf(n,v);
    if(!strcmp(name,"echo")) {
        for(int i=1;i<n;i++) {
            if(i>1 && sh_send(1," ",1)<0)return 1;
            if(sh_send(1,v[i],strlen(v[i]))<0)return 1;
        }
        return sh_send(1,"\n",1)<0;
    }
    if(!strcmp(name,"pwd")) {
        char buf[PATH_MAX];
        if(!getcwd(buf,sizeof buf)){error("pwd",".");return 1;}
        return dprintf(1,"%s\n",buf)<0;
    }
    if(!strcmp(name,"cd"))return change_directory(sh,n,v);
    if(!strcmp(name,"export"))return export_args(sh,n,v);
    if(!strcmp(name,"unset")) {
        int function=n>1 && !strcmp(v[1],"-f");
        int pos=1+(function || (n>1 && !strcmp(v[1],"-v")));
        for(int i=pos;i<n;i++) {
            if(!name_valid(v[i]))return 2;
            if(function) {
                struct sh_function **link=&sh->functions;
                while(*link && strcmp((*link)->name,v[i]))link=&(*link)->next;
                if(*link) {
                    struct sh_function *fn=*link;*link=fn->next;
                    free(fn->body);free(fn->name);free(fn);
                }
            } else if(unassign(sh,v[i])<0)return 1;
        }
        return 0;
    }
    if(!strcmp(name,"getopts"))return get_options(sh,n,v);
    if(!strcmp(name,"type")) {
        int rc=0;
        for(int i=1;i<n;i++)if(describe(sh,v[i],1,0))rc=1;
        return rc;
    }
    if(!strcmp(name,"trap"))return sh_trap(sh,n,v);
    if(!strcmp(name,"read"))return read_fields(sh,n,v);
    if(!strcmp(name,"umask")) {
        int mode=0;
        if(n==1){mode=(int)umask(0);umask((mode_t)mode);return dprintf(1,"%04o\n",(unsigned)mode)<0;}
        if(n!=2 || parse_number(v[1],&mode,8)<0 || mode>0777)return 2;
        umask((mode_t)mode);
        return 0;
    }
    if(!strcmp(name,"set")) {
        if(n==1) {
            for(struct sh_var *var=sh->variables;var;var=var->next)dprintf(1,"%s=%s\n",var->name,var->value);
            return 0;
        }
        return set_options(sh,n,v);
    }
    if(!strcmp(name,"shift")) {
        int shift=1;
        if(n>2 || (n==2 && parse_number(v[1],&shift,10)<0) || (unsigned)shift>sh->argc)return 2;
        if(shift)sh->args+=shift;
        sh->argc-=(unsigned)shift;
        return 0;
    }
    if(!strcmp(name,"exit") || !strcmp(name,"return")) {
        int status=sh->status;
        if(n>2 || (n==2 && parse_number(v[1],&status,10)<0))status=2;
        if(*name=='e')_exit(sh_finish(sh,status&255));
        if(!sh->call_depth)return 2;
        sh->flow=RETURN_FUNCTION;
        return status&255;
    }
    if(!strcmp(name,"break") || !strcmp(name,"continue")) {
        int levels=1;
        if(!sh->loop_depth || n>2 || (n==2 && parse_number(v[1],&levels,10)<0) || !levels)return 2;
        sh->levels=(unsigned)(levels>sh->loop_depth?sh->loop_depth:levels);
        sh->flow=*name=='b'?BREAK_LOOP:NEXT_LOOP;
        return 0;
    }
    if(!strcmp(name,"reap")){collect_jobs(sh,1);return 0;}
    if(!strcmp(name,"jobs"))return list_jobs(sh,n,v);
    if(!strcmp(name,"fg"))return foreground_job(sh,n,v);
    if(!strcmp(name,"bg"))return background_job(sh,n,v);
    if(!strcmp(name,"wait")) {
        int result=0;
        if(n==1)while(sh->jobs) {
            pid_t pgid=sh->jobs->pgid;
            result=wait_job(sh,pgid);
            if(job_find(sh,pgid) || (sh_trap_pending() && !sh->in_trap))break;
        }
        for(int i=1;i<n;i++) {
            if(v[i][0]=='%') {
                struct sh_job *job=job_spec(sh,v[i]);
                if(!job)return 127;
                result=wait_job(sh,job->pgid);
                if(sh_trap_pending() && !sh->in_trap)break;
                continue;
            }
            int pid;
            if(parse_number(v[i],&pid,10)<0 || !pid)return 127;
            result=wait_job(sh,pid);
            if(sh_trap_pending() && !sh->in_trap)break;
        }
        return result;
    }
    if(!strcmp(name,"eval")) {
        struct text combined={0};
        for(int i=1;i<n;i++) {
            if((i>1 && append(&combined," ",1)<0) || append(&combined,v[i],strlen(v[i]))<0) {
                free(combined.bytes);return 1;
            }
        }
        int result=combined.used?sh_eval(sh,combined.bytes,1):0;
        free(combined.bytes);
        return result;
    }
    if(!strcmp(name,".")) {
        if(n!=2)return 2;
        sh->call_depth++;
        int result=sh_script(sh,v[1]);
        sh->call_depth--;
        if(sh->flow==RETURN_FUNCTION)sh->flow=NORMAL_FLOW;
        return result;
    }
    if(!strcmp(name,"shutdown")) {
        if(n!=1)return 2;
        if(!sh->boot_console){dprintf(2,"shutdown: use the boot console directly\n");return 1;}
        if(sh_send(3,"S",1)<0)return 1;
        _exit(0);
    }
    return -1;
}

struct backup {struct backup *next;int fd,saved,flags;};

/* An unlinked, private file avoids blocking on PIPE_BUF before an
 * external reader has started, and closes on every redirection error. */
static int here_input(struct shell *sh,const struct redirect *r)
{
    const char *src=r->body.start;
    char *raw=malloc(r->body.length+1);
    if(!raw)return -1;
    size_t size=0;
    int leading=1;
    for(size_t i=0;i<r->body.length;i++) {
        if(r->kind==T_HERE_TABS && leading && src[i]=='\t')continue;
        raw[size++]=src[i];
        leading=src[i]=='\n';
    }
    raw[size]=0;
    char *body=raw;
    if(!r->literal) {
        body=scalar(sh,(struct word){raw,size},HEREDOC,0);
        free(raw);
        if(!body)return -1;
    }
    char path[]="/tmp/sh-XXXXXX";
    int fd=mkstemp(path);
    if(fd>=0 && (unlink(path)<0 || sh_send(fd,body,strlen(body))<0 || lseek(fd,0,SEEK_SET)<0)) {
        int saved=errno;
        close(fd);fd=-1;errno=saved;
    }
    free(body);
    return fd;
}

/* Never truncate before checking a pre-existing destination. */
static int open_exclusive(const char *path)
{
    int fd=open(path,O_CREAT|O_EXCL|O_WRONLY,0666);
    if(fd>=0 || errno!=EEXIST)return fd;
    struct stat st;
    if(stat(path,&st)<0)return -1;
    if(S_ISREG(st.st_mode)){errno=EEXIST;return -1;}
    fd=open(path,O_WRONLY);
    if(fd>=0 && (fstat(fd,&st)<0 || S_ISREG(st.st_mode))){
        close(fd);errno=EEXIST;return -1;
    }
    return fd;
}

static int redirect(struct shell *sh,struct redirect *r,struct backup **stack)
{
    int floor=10;
    for(struct redirect *node=r;node;node=node->next) {
        if(node->fd==INT_MAX){errno=EBADF;return -1;}
        if(node->fd>=floor)floor=node->fd+1;
    }
    for(;r;r=r->next) {
        if(sh->boot_console && r->fd==3){errno=EBADF;return -1;}
        if(stack) {
            struct backup *b=malloc(sizeof *b);
            if(!b)return -1;
            b->fd=r->fd;
            b->flags=fcntl(r->fd,F_GETFD);
            b->saved=-1;
            if(b->flags>=0) {
                b->saved=fcntl(r->fd,F_DUPFD_CLOEXEC,floor);
                if(b->saved<0){free(b);return -1;}
            } else if(errno!=EBADF){free(b);return -1;}
            b->next=*stack;*stack=b;
        }
        if(r->kind==T_HERE || r->kind==T_HERE_TABS) {
            int fd=here_input(sh,r);
            if(fd<0){error("pks","here-document");return -1;}
            if(fd!=r->fd) {
                int rc=dup2(fd,r->fd),saved=errno;
                close(fd);
                if(rc<0){errno=saved;return -1;}
            }
            continue;
        }
        char *path=scalar(sh,r->word,SCALAR,0);
        if(!path)return -1;
        int result=0;
        if(r->kind==T_DUPIN || r->kind==T_DUPOUT) {
            int from;
            if(!strcmp(path,"-")) {
                if(close(r->fd)<0 && errno!=EBADF)result=-1;
            } else if(parse_number(path,&from,10)<0 || (sh->boot_console && from==3)) {
                errno=EBADF;result=-1;
            } else if(dup2(from,r->fd)<0)result=-1;
        } else {
            int flags=O_CREAT|O_WRONLY|O_TRUNC;
            if(r->kind==T_APPEND)flags=O_CREAT|O_WRONLY|O_APPEND;
            if(r->kind==T_INOUT)flags=O_CREAT|O_RDWR;
            if(r->kind==T_IN)flags=O_RDONLY;
            int fd=(r->kind==T_OUT && (sh->options&SH_NOCLOBBER))?
                   open_exclusive(path):open(path,flags,0666);
            if(fd<0)result=-1;
            else if(fd!=r->fd) {
                result=dup2(fd,r->fd)<0?-1:0;
                close(fd);
            }
        }
        if(result<0)error("redirect",path);
        free(path);
        if(result<0)return -1;
    }
    return 0;
}

static int restore(struct backup *stack)
{
    int rc=0;
    while(stack) {
        struct backup *b=stack;
        if(b->saved<0)close(b->fd);
        else {
            if(dup2(b->saved,b->fd)<0 || fcntl(b->fd,F_SETFD,b->flags)<0)rc=-1;
            close(b->saved);
        }
        stack=b->next;
        free(b);
    }
    return rc;
}

static int execute_list(struct shell *,struct list *);

static void child_state(struct shell *sh)
{
    if(sh->boot_console){close(3);sh->boot_console=0;}
    sh_trap_child(sh);
    sh_child_reset_interactive_signals();
    sh->jobs=NULL;
    sh->background=0;
    sh->interactive=0;
}

static int assignment_word(struct word w)
{
    if(!w.length || !name_start(w.start[0]))return 0;
    size_t i=1;
    while(i<w.length && name_char(w.start[i]))i++;
    return i<w.length && w.start[i]=='='?(int)i:0;
}

static int assignment(struct shell *sh,struct word w,int length,int exported)
{
    char *name=strndup(w.start,(size_t)length);
    if(!name)return -1;
    w.start+=length+1;w.length-=(size_t)length+1;
    char *data=scalar(sh,w,SCALAR,0);
    int rc=data?assign(sh,name,data,exported):-1;
    free(name);free(data);
    return rc;
}

struct binding {struct binding *next;char *name,*old;int exported;};
static int save_binding(struct shell *sh,struct binding **stack,struct word w,int length)
{
    struct binding *binding=calloc(1,sizeof *binding);
    if(!binding)return -1;
    binding->name=strndup(w.start,(size_t)length);
    if(!binding->name){free(binding);return -1;}
    const char *old=sh_value(sh,binding->name);
    binding->exported=getenv(binding->name)!=NULL;
    if(old && !(binding->old=strdup(old))){free(binding->name);free(binding);return -1;}
    binding->next=*stack;
    *stack=binding;
    return 0;
}
static void restore_bindings(struct shell *sh,struct binding *stack)
{
    while(stack) {
        struct binding *b=stack;
        unassign(sh,b->name);
        unsigned saved=sh->options;
        sh->options&=~SH_ALLEXPORT;
        if(b->old)assign(sh,b->name,b->old,b->exported);
        sh->options=saved;
        stack=b->next;
        free(b->name);free(b->old);free(b);
    }
}

static int simple(struct shell *sh,struct command *cmd,int child)
{
    struct arguments argv={0};
    struct binding *saved=NULL;
    struct words *first=cmd->words;
    while(first && assignment_word(first->word))first=first->next;
    sh->substituted=0;
    int rc=1;
    for(struct words *w=first;w;w=w->next) {
        int declaration=argv.count && !strcmp(argv.v[0],"export") && assignment_word(w->word);
        if(expand(sh,w->word,declaration?SCALAR:NORMAL,&argv,0)<0) {
            error("pks","expansion");goto done;
        }
    }
    char **v=argv.v;
    unsigned n=argv.count;
    int keep=!n || !strcmp(v[0],"export") || !strcmp(v[0],":") || !strcmp(v[0],"unset") ||
             !strcmp(v[0],"eval") || !strcmp(v[0],"trap") || !strcmp(v[0],".") || !strcmp(v[0],"set") ||
             !strcmp(v[0],"exec");
    for(struct words *w=cmd->words;w!=first;w=w->next) {
        int length=assignment_word(w->word);
        if((!keep && save_binding(sh,&saved,w->word,length)<0) ||
           assignment(sh,w->word,length,n!=0)<0){error("pks","assignment");goto done;}
    }
    if(!n){rc=sh->substituted?sh->last_substitution:0;goto done;}
    int replace=!strcmp(v[0],"exec");
    int command=!strcmp(v[0],"command");
    if(!replace && !command) {
        for(struct sh_function *fn=sh->functions;fn;fn=fn->next) {
            if(!strcmp(fn->name,v[0])){rc=call_function(sh,fn,n-1,v+1);goto done;}
        }
    }
    int standard_path=0;
    if(command || replace){v++;n--;if(!n){rc=0;goto done;}}
    if(command) {
        int query=0;
        while(n && v[0][0]=='-' && v[0][1]) {
            const char *arg=*v++;n--;
            if(!strcmp(arg,"--"))break;
            while(*++arg) {
                if(*arg=='p')standard_path=1;
                else if(*arg=='v' || *arg=='V')query=*arg;
                else {rc=2;goto done;}
            }
        }
        if(!n){rc=query?2:0;goto done;}
        if(query) {
            for(unsigned i=0;i<n;i++)rc=describe(sh,v[i],query=='V',standard_path);
            goto done;
        }
    }
    if(!replace) {
        rc=builtin(sh,(int)n,v);
        if(rc>=0)goto done;
    }
    struct sh_job *job=!child && !replace && sh->interactive?calloc(1,sizeof *job):NULL;
    if(!child && !replace && sh->interactive && !job){rc=1;goto done;}
    int gate[2]={-1,-1};
    if(job && pipe(gate)<0){free(job);rc=1;goto done;}
    pid_t pid=child || replace?0:fork();
    if(pid<0){if(gate[0]>=0)close(gate[0]);if(gate[1]>=0)close(gate[1]);free(job);error("fork",v[0]);rc=1;goto done;}
    if(!pid) {
        if(job) {
            close(gate[1]);
            if(setpgid(0,0)<0)_exit(126);
            sh_child_reset_interactive_signals();
            char byte;
            ssize_t released;
            do {released=read(gate[0],&byte,1);}while(released<0 && errno==EINTR);
            close(gate[0]);
            if(released<0)_exit(126);
        }
        if(standard_path && !strchr(v[0],'/')) {
            char path[PATH_MAX];
            int size=snprintf(path,sizeof path,"/bin/%s",v[0]);
            if(size<0 || (size_t)size>=sizeof path)errno=ENAMETOOLONG;
            else execvp(path,v);
        } else execvp(v[0],v);
        rc=errno==ENOENT?127:126;
        error("exec",v[0]);
        if(!replace || child)_exit(rc);
    } else if(job) {
        close(gate[0]);gate[0]=-1;
        if(setpgid(pid,pid)<0 || foreground_group(pid)<0) {
            int saved=errno;
            close(gate[1]);gate[1]=-1;
            (void)kill(pid,SIGTERM);(void)collect(pid);free(job);
            errno=saved;rc=1;goto done;
        }
        close(gate[1]);gate[1]=-1;
        job->pgid=pid;job->pids[0]=pid;job->count=1;job->states[0]=SH_PROC_RUNNING;
        rc=job_wait(sh,job,1);
    } else rc=collect(pid);
done:
    restore_bindings(sh,saved);
    release(&argv);
    return rc;
}

static int loop_done(struct shell *sh)
{
    if(sh->flow==NORMAL_FLOW)return 0;
    if(sh->flow==RETURN_FUNCTION || --sh->levels)return 1;
    int done=sh->flow==BREAK_LOOP;
    sh->flow=NORMAL_FLOW;
    return done;
}

static int loop(struct shell *sh,struct command *cmd)
{
    struct arguments args={0};
    char *name=NULL;
    int result=1;
    if(cmd->kind==FOR) {
        name=strndup(cmd->name.start,cmd->name.length);
        if(!name)goto done;
        if(cmd->explicit_words) {
            for(struct words *w=cmd->words;w;w=w->next)
                if(expand(sh,w->word,NORMAL,&args,0)<0)goto done;
        } else for(unsigned i=0;i<sh->argc;i++)if(push(&args,sh->args[i])<0)goto done;
    }
    result=0;
    sh->loop_depth++;
    for(unsigned i=0;;i++) {
        if(cmd->kind==FOR) {
            if(i>=args.count)break;
            if(assign(sh,name,args.v[i],0)<0){result=1;break;}
        } else {
            int test=execute_list(sh,cmd->test);
            if(sh->flow){if(loop_done(sh))break;continue;}
            if((test==0)!=(cmd->kind==WHILE))break;
        }
        result=execute_list(sh,cmd->body);
        if(loop_done(sh))break;
    }
    sh->loop_depth--;
done:
    free(name);release(&args);
    return result;
}

static int choose(struct shell *sh,struct command *cmd)
{
    char *subject=scalar(sh,cmd->name,SCALAR,0);
    if(!subject)return 1;
    for(struct arm *a=cmd->arms;a;a=a->next)for(struct words *w=a->patterns;w;w=w->next) {
        char *pattern=scalar(sh,w->word,PATTERN,0);
        if(!pattern){free(subject);return 1;}
        int match=!fnmatch(pattern,subject,0);
        free(pattern);
        if(match){free(subject);return execute_list(sh,a->body);}
    }
    free(subject);
    return 0;
}

static int run_command(struct shell *sh,struct command *cmd,int child)
{
    if(cmd->kind==SUBSHELL && !child) {
        struct sh_job *job=sh->interactive?calloc(1,sizeof *job):NULL;
        int gate[2]={-1,-1};
        if(sh->interactive && (!job || pipe(gate)<0)){free(job);return 1;}
        pid_t pid=fork();
        if(pid<0){if(gate[0]>=0)close(gate[0]);if(gate[1]>=0)close(gate[1]);free(job);error("pks","subshell");return 1;}
        if(pid) {
            if(!job)return collect(pid);
            close(gate[0]);
            if(setpgid(pid,pid)<0 || foreground_group(pid)<0) {
                int saved=errno;close(gate[1]);(void)kill(pid,SIGTERM);(void)collect(pid);free(job);errno=saved;return 1;
            }
            close(gate[1]);
            job->pgid=pid;job->pids[0]=pid;job->count=1;job->states[0]=SH_PROC_RUNNING;
            return job_wait(sh,job,1);
        }
        child_state(sh);
        if(job) {
            close(gate[1]);
            if(setpgid(0,0)<0)_exit(126);
            char byte;
            ssize_t released;
            do {released=read(gate[0],&byte,1);}while(released<0 && errno==EINTR);
            close(gate[0]);
            if(released<0)_exit(126);
        }
        _exit(sh_finish(sh,run_command(sh,cmd,1)));
    }
    struct backup *stack=NULL;
    int result=1;
    int persist=cmd->kind==SIMPLE && cmd->words && !cmd->words->next &&
                word_is(cmd->words->word,"exec");
    if(redirect(sh,cmd->redirects,child || persist?NULL:&stack)<0)goto done;
    switch(cmd->kind) {
    case SIMPLE:result=simple(sh,cmd,child);break;
    case FUNCTION:result=define_function(sh,cmd);break;
    case GROUP:case SUBSHELL:result=execute_list(sh,cmd->body);break;
    case CASE:result=choose(sh,cmd);break;
    case IF:
        result=execute_list(sh,cmd->test);
        if(!sh->flow)result=execute_list(sh,result?cmd->otherwise:cmd->body);
        break;
    case WHILE:case UNTIL:case FOR:result=loop(sh,cmd);break;
    }
done:
    if(restore(stack)<0)result=1;
    return result;
}

static int attach(int fd,int target)
{
    if(fd==target)return 0;
    int rc=dup2(fd,target);
    close(fd);
    return rc<0?-1:0;
}

/* Close both unused ends as each process is launched, so the last reader
 * sees EOF even when a pipeline mixes builtins and external programs. */
static int pipeline(struct shell *sh,struct pipeline *p)
{
    if(p->count==1)return run_command(sh,p->commands,0);
    struct sh_job *job=calloc(1,sizeof *job);
    if(!job)return 1;
    int gate[2]={-1,-1},input=-1,failed=0;
    int job_control=sh->interactive;
    unsigned started=0;
    if(job_control && pipe(gate)<0){free(job);return 1;}
    for(struct command *cmd=p->commands;cmd;cmd=cmd->next) {
        int fds[2]={-1,-1};
        if(cmd->next && pipe(fds)<0){error("pks","pipe");failed=1;break;}
        pid_t child=fork();
        if(!child) {
            child_state(sh);
            if(job_control) {
                pid_t group=job->pgid;
                close(gate[1]);
                if(setpgid(0,group)<0)_exit(126);
                char byte;
                ssize_t released;
                do {released=read(gate[0],&byte,1);}while(released<0 && errno==EINTR);
                close(gate[0]);
                if(released<0)_exit(126);
            }
            if(fds[0]>=0)close(fds[0]);
            if(input>=0 && attach(input,0)<0)_exit(126);
            if(fds[1]>=0 && attach(fds[1],1)<0)_exit(126);
            _exit(sh_finish(sh,run_command(sh,cmd,1)));
        }
        if(input>=0)close(input);
        if(fds[1]>=0)close(fds[1]);
        if(child<0) {
            if(fds[0]>=0)close(fds[0]);
            error("pks","fork");failed=1;break;
        }
        if(!started)job->pgid=child;
        job->pids[started]=child;
        job->states[started]=SH_PROC_RUNNING;
        started++;
        if(job_control) {
            if(setpgid(child,job->pgid)<0) {
                if(fds[0]>=0)close(fds[0]);
                failed=1;break;
            }
            if(started==1 && foreground_group(job->pgid)<0) {
                if(fds[0]>=0)close(fds[0]);
                failed=1;break;
            }
        }
        input=fds[0];
    }
    if(input>=0)close(input);
    if(gate[0]>=0)close(gate[0]);
    if(gate[1]>=0)close(gate[1]);
    job->count=started;
    if(failed || started!=p->count) {
        if(job_control && job->pgid>0)(void)kill(-job->pgid,SIGTERM);
        else for(unsigned i=0;i<started;i++)(void)kill(job->pids[i],SIGTERM);
        for(unsigned i=0;i<started;i++)(void)collect(job->pids[i]);
        if(job_control && started)(void)foreground_group(getpgrp());
        free(job);
        return 1;
    }
    return job_wait(sh,job,job_control);
}

static int and_or(struct shell *sh,struct pipeline *pipes)
{
    for(struct pipeline *p=pipes;p && !sh->flow;p=p->next) {
        if((p->test==T_AND && sh->status) || (p->test==T_OR && !sh->status))continue;
        int result=pipeline(sh,p);
        sh->status=p->invert?!result:result;
        sh_trap_dispatch(sh);
    }
    return sh->status;
}

static int background(struct shell *sh,struct pipeline *pipes)
{
    struct sh_job *job=calloc(1,sizeof *job);
    if(!job)return 1;
    int job_control=sh->interactive;
    pid_t child=fork();
    if(child<0){free(job);return 1;}
    if(!child) {
        if(job_control && setpgid(0,0)<0)_exit(126);
        child_state(sh);
        if(!job_control) {
            int empty[2];
            if(pipe(empty)<0)_exit(1);
            close(empty[1]);
            if(attach(empty[0],0)<0)_exit(1);
        }
        _exit(sh_finish(sh,and_or(sh,pipes)));
    }
    if(job_control && setpgid(child,child)<0){(void)kill(child,SIGTERM);(void)collect(child);free(job);return 1;}
    job->pgid=sh->background=child;job->pids[0]=child;job->count=1;
    job->states[0]=SH_PROC_RUNNING;
    job_link(sh,job);
    return 0;
}

static int execute_list(struct shell *sh,struct list *list)
{
    if(!list)return 0;
    for(;list && !sh->flow;list=list->next) {
        collect_jobs(sh,0);
        sh->status=list->background?background(sh,list->pipes):and_or(sh,list->pipes);
    }
    return sh->status;
}

int sh_eval(struct shell *sh,const char *source,int final)
{
    if(sh->eval_depth>=16 || strlen(source)>SOURCE_LIMIT) {
        dprintf(2,"pks: input or nesting limit exceeded\n");
        return sh->status=2;
    }
    sh->syntax_error=0;
    struct parser p={.cursor=source};
    advance(&p);
    struct list *list=parse_list(&p,NULL,T_END);
    int result=sh->status;
    if(p.pool.failed){error("pks","parser");result=sh->status=1;}
    else if(p.error==SH_INCOMPLETE && !final)result=SH_INCOMPLETE;
    else if(p.error || p.current.kind!=T_END) {
        sh->syntax_error=1;
        dprintf(2,"pks: invalid or incomplete syntax\n");
        result=sh->status=2;
    } else if(list) {
        sh->eval_depth++;
        result=execute_list(sh,list);
        sh->eval_depth--;
    }
    discard(&p.pool);
    return result;
}

int sh_script(struct shell *sh,const char *path)
{
    int fd=path?open(path,O_RDONLY|O_CLOEXEC):0;
    if(fd<0){error("open",path);return 1;}
    struct text input={0};
    int result=0;
    for(;;) {
        char c=0;
        ssize_t n=read(fd,&c,1);
        if(n<0 && errno==EINTR){sh_trap_dispatch(sh);continue;}
        if(n<0 && errno==EAGAIN){sched_yield();continue;}
        if(n<0){error("read",path?path:"stdin");result=1;break;}
        if(n && (!c || append(&input,&c,1)<0)){result=2;break;}
        if(!n || c=='\n') {
            if(input.used) {
                size_t backslashes=0;
                if(n)while(backslashes+1<input.used && input.bytes[input.used-backslashes-2]=='\\')
                    backslashes++;
                if(n && backslashes%2)continue;
                result=sh_eval(sh,input.bytes,!n);
                if(result==SH_INCOMPLETE)continue;
                input.used=0;
                if(sh->flow || sh->syntax_error)break;
            }
            if(!n)break;
        }
    }
    free(input.bytes);
    if(path)close(fd);
    return result;
}

void sh_cleanup(struct shell *sh)
{
    for(int sig=0;sig<SH_NSIG;sig++)free(sh->traps[sig]);
    free_vector(sh->owned_args);
    while(sh->variables) {
        struct sh_var *var=sh->variables;
        sh->variables=var->next;
        free(var->name);free(var->value);free(var);
    }
    while(sh->jobs) {
        struct sh_job *next=sh->jobs->next;
        free(sh->jobs);sh->jobs=next;
    }
    while(sh->functions) {
        struct sh_function *fn=sh->functions;sh->functions=fn->next;
        free(fn->name);free(fn->body);free(fn);
    }
}
