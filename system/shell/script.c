#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <glob.h>
#include <stdint.h>
#include <ctype.h>
#include <sched.h>
#include <limits.h>
#include <poll.h>
#include <regex.h>
#include <time.h>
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
    T_PIPEERR,T_IN,T_OUT,T_APPEND,T_DUPIN,T_DUPOUT,T_INOUT,T_HERE,T_HERE_TABS,
    T_CLOBBER,T_HERE_STRING,T_BOTH,T_BOTH_APPEND,T_LPAREN,T_RPAREN,T_FALLTHROUGH,T_RETEST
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
        if(!quote && c=='$' && p[1]=='\'') {
            p+=2;
            while(*p && *p!='\'') {
                if(*p=='\\' && p[1])p++;
                p++;
            }
            if(!*p)return NULL;
        } else if(c=='\\' && quote!='\'') {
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
    case ';':
        t=T_SEMI;p++;
        if(*p==';'){t=T_ENDARM;p++;}
        else if(*p=='&'){t=T_FALLTHROUGH;p++;}
        if(t==T_ENDARM && *p=='&'){t=T_RETEST;p++;}
        break;
    case '(':t=T_LPAREN;p++;break;
    case ')':t=T_RPAREN;p++;break;
    case '&':
        t=T_AMP;p++;
        if(*p=='&'){t=T_AND;p++;}
        else if(*p=='>'){t=T_BOTH;p++;if(*p=='>'){t=T_BOTH_APPEND;p++;}}
        break;
    case '|':
        t=T_PIPE;p++;
        if(*p=='|'){t=T_OR;p++;}
        else if(*p=='&'){t=T_PIPEERR;p++;}
        break;
    case '<':
        t=T_IN;p++;
        if(*p=='&'){t=T_DUPIN;p++;}
        else if(*p=='>'){t=T_INOUT;p++;}
        else if(*p=='<') {
            t=T_HERE;p++;
            if(*p=='-'){t=T_HERE_TABS;p++;}
            else if(*p=='<'){t=T_HERE_STRING;p++;}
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

enum command_kind { SIMPLE, GROUP, SUBSHELL, IF, WHILE, UNTIL, FOR, CASE, FUNCTION, ARITH, CONDITIONAL, ARITH_FOR };
struct words { struct words *next; struct word word; };
struct redirect {
    struct redirect *next,*pending;
    enum token_kind kind;
    struct word word,body;
    int fd,literal;
};
struct arm { struct arm *next;struct words *patterns;struct list *body;enum token_kind ending; };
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
struct alias_input {
    struct alias_input *next;
    char *text,*name;
    size_t prefix;
    int pending;
    const char *origin,*parent_word;
};
struct parser {
    struct pool pool;
    struct shell *sh;
    struct alias_input *alias_inputs;
    unsigned alias_count;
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
static int redirection(enum token_kind token){return token>=T_IN && token<=T_BOTH_APPEND;}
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
    if(fd<0)fd=op==T_IN || op==T_DUPIN || op==T_INOUT || op==T_HERE || op==T_HERE_TABS ||
                        op==T_HERE_STRING?0:1;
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
    if(op==T_BOTH || op==T_BOTH_APPEND) {
        entry->kind=op==T_BOTH?T_OUT:T_APPEND;
        struct redirect *dup=allocate(&p->pool,sizeof *dup);
        if(!dup)return 0;
        *dup=(struct redirect){.kind=T_DUPOUT,.word={"1",1},.fd=2};
        **tail=dup;
        *tail=&dup->next;
    }
    advance(p);
    return 1;
}

static int end_kind(struct parser *p,const char *const *stops,enum token_kind closing)
{
    if(closing!=T_END && p->current.kind==closing)return 1;
    if(closing==T_ENDARM && (p->current.kind==T_FALLTHROUGH || p->current.kind==T_RETEST))return 1;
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
        if(p->current.kind!=T_ENDARM && p->current.kind!=T_FALLTHROUGH && p->current.kind!=T_RETEST)break;
        arm->ending=p->current.kind;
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

static int expand_alias(struct parser *);
static void free_alias_inputs(struct parser *p)
{
    while(p->alias_inputs) {
        struct alias_input *input=p->alias_inputs;
        p->alias_inputs=input->next;
        free(input->text);free(input->name);free(input);
    }
}
/* The suffix of an alias input points back to the text it replaced.
 * Translate endpoints before measuring a function body across inputs. */
static struct alias_input *input_for(struct parser *p,const char *pos)
{
    uintptr_t point=(uintptr_t)pos;
    for(struct alias_input *a=p->alias_inputs;a;a=a->next) {
        uintptr_t start=(uintptr_t)a->text;
        if(point>=start && point<=start+strlen(a->text))return a;
    }
    return NULL;
}
static const char *body_end(struct parser *p,const char *start,const char *end)
{
    struct alias_input *owner=input_for(p,start),*a=input_for(p,end);
    while(a!=owner && a) {
        size_t offset=(size_t)(end-a->text);
        if(offset<a->prefix)return NULL;
        end=a->origin+(offset-a->prefix);
        a=input_for(p,end);
    }
    return a==owner && (uintptr_t)end>=(uintptr_t)start?end:NULL;
}
static int expand_next_alias(struct parser *p)
{
    struct alias_input *a=input_for(p,p->current.word.start);
    if(!a || !a->pending)return 0;
    size_t offset=(size_t)(p->current.word.start-a->text);
    if(offset<a->prefix)return 0;
    a->pending=0;
    return expand_alias(p);
}
static struct command *parse_command(struct parser *p)
{
    while(p->current.kind==T_WORD && (p->sh->options&SH_EXPAND_ALIASES)) {
        int rc=expand_alias(p);
        if(rc<0){p->error=SH_INVALID;return NULL;}
        if(!rc)break;
    }
    if(p->nesting>=MAX_NESTING){p->error=SH_INVALID;return NULL;}
    struct command *cmd=allocate(&p->pool,sizeof *cmd);
    if(!cmd)return NULL;
    struct redirect **redirs=&cmd->redirects;
    p->nesting++;
    if(keyword(p,"[[")) {
        cmd->kind=CONDITIONAL;
        const char *start=p->cursor;
        advance(p);
        while(p->current.kind!=T_END && p->current.kind!=T_MORE && !keyword(p,"]]"))advance(p);
        if(!keyword(p,"]]")){syntax(p);return NULL;}
        const char *end=body_end(p,start,p->current.word.start);
        if(!end){p->error=SH_INVALID;return NULL;}
        cmd->source=(struct word){start,(size_t)(end-start)};
        advance(p);
    } else if(p->current.kind==T_LPAREN && *p->cursor=='(') {
        const char *start=p->cursor+1,*end=start;
        unsigned depth=0;
        for(;*end;end++) {
            if(*end=='(')depth++;
            else if(*end==')') {
                if(depth)depth--;
                else if(end[1]==')')break;
                else {p->error=SH_INVALID;return NULL;}
            }
        }
        if(!*end){p->error=SH_INCOMPLETE;return NULL;}
        cmd->kind=ARITH;
        cmd->source=(struct word){start,(size_t)(end-start)};
        p->cursor=end+2;advance(p);
    } else if(keyword(p,"case")) {
        cmd->kind=CASE;
        advance(p);
        if(!case_clause(p,cmd))return NULL;
    } else if(keyword(p,"function")) {
        cmd->kind=FUNCTION;
        advance(p);
        if(p->current.kind!=T_WORD || !p->current.word.length) {syntax(p);return NULL;}
        cmd->name=p->current.word;
        for(size_t i=0;i<cmd->name.length;i++)
            if(!name_char(cmd->name.start[i]) || (!i && !name_start(cmd->name.start[i]))) {
                p->error=SH_INVALID;return NULL;
            }
        advance(p);
        if(p->current.kind==T_LPAREN) {
            advance(p);
            if(p->current.kind!=T_RPAREN){syntax(p);return NULL;}
            advance(p);
        }
        newlines(p);
        const char *start=p->current.word.start;
        struct command *body=parse_command(p);
        if(!body || body->kind==SIMPLE || body->kind==FUNCTION){syntax(p);return NULL;}
        const char *end=body_end(p,start,p->current.word.start);
        if(!end){p->error=SH_INVALID;return NULL;}
        cmd->source=(struct word){start,(size_t)(end-start)};
    } else if(function_name(p) && !keyword(p,"if") && !keyword(p,"while") &&
              !keyword(p,"until") && !keyword(p,"for")) {
        cmd->kind=FUNCTION;
        cmd->name=p->current.word;
        advance(p);advance(p);
        if(p->current.kind!=T_RPAREN){syntax(p);return NULL;}
        advance(p);newlines(p);
        const char *start=p->current.word.start;
        struct command *body=parse_command(p);
        if(!body || body->kind==SIMPLE || body->kind==FUNCTION) {syntax(p);return NULL;}
        const char *end=body_end(p,start,p->current.word.start);
        if(!end){p->error=SH_INVALID;return NULL;}
        cmd->source=(struct word){start,(size_t)(end-start)};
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
        if(p->current.kind==T_LPAREN && *p->cursor=='(') {
            const char *start=p->cursor+1,*end=start;
            unsigned depth=0;
            for(;*end;end++) {
                if(*end=='(')depth++;
                else if(*end==')') {
                    if(depth)depth--;
                    else if(end[1]==')')break;
                    else {p->error=SH_INVALID;return NULL;}
                }
            }
            if(!*end){p->error=SH_INCOMPLETE;return NULL;}
            cmd->kind=ARITH_FOR;cmd->source=(struct word){start,(size_t)(end-start)};
            p->cursor=end+2;advance(p);
            if(p->current.kind==T_SEMI || p->current.kind==T_NL)advance(p);
            newlines(p);
            if(!require_word(p,"do"))return NULL;
            static const char *const done[]={"done",NULL};
            cmd->body=parse_list(p,done,T_END);
            if(!cmd->body || !require_word(p,"done")){syntax(p);return NULL;}
        } else if(!for_clause(p,cmd))return NULL;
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
                int expanded=0;
                if(p->sh->options&SH_EXPAND_ALIASES)expanded=expand_next_alias(p);
                if(expanded<0){p->error=SH_INVALID;return NULL;}
                if(expanded)continue;
                struct word w=p->current.word;
                size_t k=0;
                while(k<w.length && name_char(w.start[k]))k++;
                if(k && k<w.length && ((k+1==w.length && w.start[k]=='=') ||
                    (k+2==w.length && w.start[k]=='+' && w.start[k+1]=='=')) && *p->cursor=='(') {
                    const char *start=w.start;
                    advance(p); /* opening parenthesis */
                    advance(p);
                    while(p->current.kind==T_WORD || p->current.kind==T_NL)advance(p);
                    if(p->current.kind!=T_RPAREN){syntax(p);return NULL;}
                    const char *end=body_end(p,start,p->current.word.start+1);
                    if(!end){p->error=SH_INVALID;return NULL;}
                    struct words *entry=allocate(&p->pool,sizeof *entry);
                    if(!entry)return NULL;
                    entry->word=(struct word){start,(size_t)(end-start)};
                    *tail=entry;tail=&entry->next;
                    advance(p);
                } else if(!add_word(p,&tail))return NULL;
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
            if(p->current.kind!=T_PIPE && p->current.kind!=T_PIPEERR)break;
            if(p->current.kind==T_PIPEERR) {
                struct redirect **last=&cmd->redirects;
                while(*last)last=&(*last)->next;
                struct redirect *dup=allocate(&p->pool,sizeof *dup);
                if(!dup)return NULL;
                *dup=(struct redirect){.kind=T_DUPOUT,.word={"1",1},.fd=2};
                *last=dup;
            }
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
        if(p->current.kind==T_END || end_kind(p,stops,closing))break;
        if(!separator(p->current.kind)){syntax(p);return NULL;}
        line->background=p->current.kind==T_AMP;
        advance(p);
        newlines(p);
    }
    return head;
}

struct sh_var {
    struct sh_var *next;
    char *name,*value;
    char **items;
    size_t capacity;
    int exported,readonly,array;
};
struct sh_alias {struct sh_alias *next;char *name,*value;};
struct sh_local {
    struct sh_local *next;
    char *name,*environment;
    struct sh_var *previous;
};
struct sh_scope {struct sh_scope *parent;struct sh_local *locals;};

static struct sh_alias *alias_find(struct shell *sh,const char *name)
{
    for(struct sh_alias *a=sh->aliases;a;a=a->next)
        if(!strcmp(a->name,name))return a;
    return NULL;
}
/* Each replacement retains the source position it replaced. Follow those
 * positions to suppress only aliases already active in this expansion. */
static int alias_active(struct parser *p,const char *pos,const char *name,unsigned depth)
{
    if(depth>128)return 1;
    for(struct alias_input *a=p->alias_inputs;a;a=a->next) {
        uintptr_t start=(uintptr_t)a->text,point=(uintptr_t)pos;
        size_t len=strlen(a->text);
        if(point<start || point>start+len)continue;
        size_t offset=(size_t)(point-start);
        if(offset<a->prefix) {
            if(!strcmp(a->name,name))return 1;
            return alias_active(p,a->parent_word,name,depth+1);
        }
        return alias_active(p,a->origin+(offset-a->prefix),name,depth+1);
    }
    return 0;
}
static int expand_alias(struct parser *p)
{
    struct word w=p->current.word;
    if(!w.length || !name_start(*w.start))return 0;
    for(size_t i=1;i<w.length;i++)
        if(!name_char(w.start[i]) && !strchr("-.!,:+%",w.start[i]))return 0;
    char *name=strndup(w.start,w.length);
    if(!name)return -1;
    struct sh_alias *alias=alias_find(p->sh,name);
    if(!alias || alias_active(p,w.start,name,0)){free(name);return 0;}
    size_t prefix=strlen(alias->value),rest=strlen(p->cursor);
    if(++p->alias_count>256 || prefix>SOURCE_LIMIT || rest>SOURCE_LIMIT-prefix) {
        free(name);return -1;
    }
    struct alias_input *input=calloc(1,sizeof *input);
    if(!input){free(name);return -1;}
    input->text=malloc(prefix+rest+1);
    if(!input->text){free(name);free(input);return -1;}
    memcpy(input->text,alias->value,prefix);
    memcpy(input->text+prefix,p->cursor,rest+1);
    input->name=name;input->prefix=prefix;input->origin=p->cursor;
    input->pending=prefix && blank(alias->value[prefix-1]);
    input->parent_word=w.start;input->next=p->alias_inputs;p->alias_inputs=input;
    p->cursor=input->text;advance(p);
    return 1;
}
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

static int assign(struct shell *,const char *,const char *,int);
const char *sh_value(struct shell *sh,const char *name)
{
    struct sh_var *var=variable(sh,name);
    return var?(var->array?(var->capacity?var->items[0]:NULL):var->value):getenv(name);
}
#define ARRAY_LIMIT 65536U
static void array_free(char **items,size_t capacity)
{
    if(items)for(size_t i=0;i<capacity;i++)free(items[i]);
    free(items);
}
static void variable_free(struct sh_var *var)
{
    free(var->name);free(var->value);
    array_free(var->items,var->capacity);
    free(var);
}
static int array_put(char ***items,size_t *capacity,size_t index,const char *value)
{
    if(index>=ARRAY_LIMIT){errno=E2BIG;return -1;}
    char *copy=strdup(value);
    if(!copy)return -1;
    if(index>=*capacity) {
        size_t cap=*capacity?*capacity:8;
        while(cap<=index)cap*=2;
        char **next=realloc(*items,cap*sizeof *next);
        if(!next){free(copy);return -1;}
        memset(next+*capacity,0,(cap-*capacity)*sizeof *next);
        *items=next;*capacity=cap;
    }
    free((*items)[index]);(*items)[index]=copy;
    return 0;
}
static int array_index(struct shell *sh,const char *source,size_t *index)
{
    long value;
    if(sh_arithmetic(sh,source,&value)<0)return -1;
    if(value<0 || (unsigned long)value>=ARRAY_LIMIT){errno=EINVAL;return -1;}
    *index=(size_t)value;return 0;
}
static int array_assign(struct shell *sh,const char *name,size_t index,const char *value)
{
    struct sh_var *var=variable(sh,name);
    if(var && var->readonly){errno=EPERM;return -1;}
    if(!var) {
        if(assign(sh,name,"",0)<0)return -1;
        var=variable(sh,name);
    }
    if(!var->array) {
        char **items=NULL;size_t cap=0;
        if(var->value && array_put(&items,&cap,0,var->value)<0)return -1;
        if(array_put(&items,&cap,index,value)<0){array_free(items,cap);return -1;}
        free(var->value);var->value=NULL;var->items=items;var->capacity=cap;var->array=1;
        if(var->exported){(void)unsetenv(name);var->exported=0;}
        return 0;
    }
    return array_put(&var->items,&var->capacity,index,value);
}

const char *sh_index_value(struct shell *sh,const char *name,size_t index)
{
    struct sh_var *var=variable(sh,name);
    if(var && var->array)return index<var->capacity?var->items[index]:NULL;
    return index?NULL:sh_value(sh,name);
}
int sh_set_index(struct shell *sh,const char *name,size_t index,const char *value)
{
    return name_valid(name)?array_assign(sh,name,index,value):-1;
}
static int reset_array(struct shell *sh,const char *name)
{
    struct sh_var *var=variable(sh,name);
    if(var && var->readonly){errno=EPERM;return -1;}
    if(!var) {
        if(assign(sh,name,"",0)<0)return -1;
        var=variable(sh,name);
    }
    free(var->value);var->value=NULL;
    array_free(var->items,var->capacity);
    var->items=NULL;var->capacity=0;var->array=1;
    if(var->exported){(void)unsetenv(name);var->exported=0;}
    return 0;
}
static int assign(struct shell *sh,const char *name,const char *value,int exported)
{
    if(sh->options&SH_ALLEXPORT)exported=1;
    struct sh_var *var=variable(sh,name);
    if(var && var->readonly){errno=EPERM;return -1;}
    if(var && var->array) {
        if(exported){errno=EINVAL;return -1;}
        return array_put(&var->items,&var->capacity,0,value);
    }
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
    if(!strcmp(name,"PATH"))sh_command_cleanup(sh);
    var->exported|=exported;
    return 0;
}

int sh_set_value(struct shell *sh,const char *name,const char *value)
{
    if(!name_valid(name)){errno=EINVAL;return -1;}
    return assign(sh,name,value,0);
}

static int unassign(struct shell *sh,const char *name)
{
    struct sh_var *existing=variable(sh,name);
    if(existing && existing->readonly){errno=EPERM;return -1;}
    if(unsetenv(name)<0)return -1;
    struct sh_var **link=&sh->variables;
    while(*link && strcmp(name,(*link)->name))link=&(*link)->next;
    if(*link) {
        struct sh_var *var=*link;
        *link=var->next;
        variable_free(var);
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
        sh->interactive=0;
        int result=sh_eval_lines(sh,source);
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

enum expansion { NORMAL, SCALAR, PATTERN, REGEX, HEREDOC };
struct field {
    struct text text,pattern;
    int present,magic,pending,noglob,nullglob,failglob;
    enum expansion mode;
    struct arguments *args;
};

/* A bare '[' is a literal, including when nullglob or failglob is set.
 * Escaped metacharacters in the pattern buffer remain literal. */
static int has_glob_pattern(const char *p)
{
    for(;p && *p;p++) {
        if(*p=='\\' && p[1]){p++;continue;}
        if(*p=='*' || *p=='?')return 1;
        if(*p=='[') {
            const char *q=p+1;
            if(*q=='!' || *q=='^')q++;
            if(*q==']')q++;
            for(;*q && *q!='/';q++) {
                if(*q=='\\' && q[1]){q++;continue;}
                if(*q==']')return 1;
            }
        }
    }
    return 0;
}

static int finish_field(struct field *f)
{
    if(!f->present && f->mode==NORMAL)return 0;
    const char *s=f->text.bytes?f->text.bytes:"";
    int rc=0;
    if(f->mode==PATTERN)s=f->pattern.bytes?f->pattern.bytes:"";
    if(f->mode==NORMAL && f->magic && !f->noglob && has_glob_pattern(f->pattern.bytes)) {
        glob_t result={0};
        int match=glob(f->pattern.bytes,0,NULL,&result);
        if(match==GLOB_NOMATCH) {
            if(f->failglob){errno=ENOENT;rc=-1;}
            else if(!f->nullglob)rc=push(f->args,s);
        }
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
    if(f->mode==REGEX) {
        if(quoted && strchr("\\.^$[]()|*+?{}",c) && append(&f->text,"\\",1)<0)return -1;
        return append(&f->text,&c,1);
    }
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
    {"errexit",'e',SH_ERREXIT},{"nounset",'u',SH_NOUNSET},
    {"noglob",'f',SH_NOGLOB},{"pipefail",0,SH_PIPEFAIL},{"xtrace",'x',SH_XTRACE},{NULL,0,0}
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

/* Expand a glob replacement without mutating the source variable. Prefer
 * the longest match at each position and always advance on empty matches. */
static int replace_parameter(struct shell *sh,struct field *f,const char *value,
                             struct word rest,int all,int quoted,unsigned depth)
{
    const char *slash=rest.start;
    const char *end=slash+rest.length;
    int quote=0;
    while(slash<end) {
        if(*slash=='\\' && slash+1<end){slash+=2;continue;}
        if(quote) {if(*slash==quote)quote=0;}
        else if(*slash=='\'' || *slash=='"')quote=*slash;
        else if(*slash=='/')break;
        slash++;
    }
    char *pat=scalar(sh,(struct word){rest.start,(size_t)(slash-rest.start)},PATTERN,depth+1);
    char *replacement=slash<end?scalar(sh,(struct word){slash+1,(size_t)(end-slash-1)},SCALAR,depth+1):strdup("");
    struct text out={0};
    if(!pat || !replacement){free(pat);free(replacement);return -1;}
    size_t len=strlen(value),pos=0;
    int changed=0,rc=-1;
    while(pos<len && *pat) {
        size_t match=0;
        char *candidate=strdup(value+pos);
        if(!candidate)goto done;
        size_t available=len-pos;
        for(size_t n=available;n>0;n--) {
            char saved=candidate[n];candidate[n]=0;
            int ok=!fnmatch(pat,candidate,0);
            candidate[n]=saved;
            if(ok){match=n;break;}
        }
        free(candidate);
        if(match) {
            if(append(&out,replacement,strlen(replacement))<0)goto done;
            pos+=match;changed=1;
            if(!all)break;
        } else {
            if(append(&out,value+pos,1)<0)goto done;
            pos++;
        }
    }
    (void)changed;
    if(append(&out,value+pos,len-pos)<0)goto done;
    rc=field_string(sh,f,out.bytes?out.bytes:"",quoted);
done:
    free(pat);free(replacement);free(out.bytes);
    return rc;
}
static int case_parameter(struct shell *sh,struct field *f,const char *value,int upper,
                          int all,struct word pattern,int quoted,unsigned depth)
{
    char *pat=pattern.length?scalar(sh,pattern,PATTERN,depth+1):strdup("?");
    char *copy=strdup(value);
    if(!pat || !copy){free(pat);free(copy);return -1;}
    for(size_t i=0;copy[i];i++) {
        char one[]={copy[i],0};
        if(!fnmatch(pat,one,0)) {
            copy[i]=(char)(upper?toupper((unsigned char)copy[i]):tolower((unsigned char)copy[i]));
            if(!all)break;
        } else if(!all)break;
    }
    int rc=field_string(sh,f,copy,quoted);
    free(pat);free(copy);
    return rc;
}
static int substring_parameter(struct shell *sh,struct field *f,const char *value,
                               struct word expr,int quoted,unsigned depth)
{
    char *formula=scalar(sh,expr,SCALAR,depth+1);
    if(!formula)return -1;
    /* A length separator is outside parentheses. A conditional expression
     * belongs inside parentheses when used as an offset. */
    char *separator=NULL;
    int nesting=0;
    for(char *p=formula;*p;p++) {
        if(*p=='(')nesting++;
        else if(*p==')')nesting--;
        else if(*p==':' && !nesting){separator=p;break;}
    }
    if(separator)*separator++=0;
    long offset=0,length=LONG_MAX;
    if(sh_arithmetic(sh,formula,&offset)<0 ||
       (separator && sh_arithmetic(sh,separator,&length)<0)) {
        free(formula);return -1;
    }
    size_t size=strlen(value);
    long long start=offset<0?(long long)size+offset:offset;
    if(start<0 || (unsigned long long)start>size)start=(long long)size;
    long long stop=length<0?(long long)size+length:
        length>(long)(size-(size_t)start)?(long long)size:start+length;
    if(stop<start) {
        free(formula);errno=EINVAL;return -1;
    }
    if((unsigned long long)stop>size)stop=(long long)size;
    char *part=strndup(value+(size_t)start,(size_t)(stop-start));
    int rc=part?field_string(sh,f,part,quoted):-1;
    free(part);free(formula);
    return rc;
}

static int array_parameter(struct shell *sh,struct field *f,const char *name,
                           const char *sub,size_t sublen,int length,int indices,int quoted)
{
    struct sh_var *var=variable(sh,name);
    const char *scalar_value=sh_value(sh,name);
    int multi=sublen==1 && (*sub=='@' || *sub=='*');
    size_t index=0;
    if(!multi) {
        char *expr=strndup(sub,sublen);
        if(!expr)return -1;
        int rc=array_index(sh,expr,&index);
        free(expr);
        if(rc<0)return -1;
    }
    if(!multi) {
        const char *value=var && var->array?(index<var->capacity?var->items[index]:NULL):
                          index?NULL:scalar_value;
        if(!value && (sh->options&SH_NOUNSET)) {
            dprintf(2,"pksh: %s: unbound array element\n",name);
            sh->abort=1;errno=EINVAL;return -1;
        }
        if(length) {
            char buf[32];snprintf(buf,sizeof buf,"%zu",value?strlen(value):0);
            return field_string(sh,f,buf,quoted);
        }
        return field_string(sh,f,value?value:"",quoted);
    }
    size_t cap=var && var->array?var->capacity:scalar_value?1:0,count=0;
    for(size_t i=0;i<cap;i++)if(var && var->array?var->items[i]!=NULL:scalar_value!=NULL) {
        const char *item=var && var->array?var->items[i]:scalar_value;
        char number[32];
        if(indices){snprintf(number,sizeof number,"%zu",i);item=number;}
        if(!length) {
            if(count) {
                if(*sub=='@' && f->mode==NORMAL) {if(finish_field(f)<0)return -1;}
                else {char sep=*ifs(sh);if(sep && field_char(f,sep,quoted)<0)return -1;}
            }
            if(field_string(sh,f,item,quoted)<0)return -1;
        }
        count++;
    }
    if(length) {
        char buf[32];snprintf(buf,sizeof buf,"%zu",count);
        return field_string(sh,f,buf,quoted);
    }
    if(!count && quoted && *sub=='*')f->present=1;
    return 0;
}

static int parameter(struct shell *sh,struct field *f,const char *p,const char *end,
                     int quoted,unsigned depth)
{
    int length=p+1<end && *p=='#';
    if(length)p++;
    int indirect=p+1<end && *p=='!';
    if(indirect)p++;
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
    if(p<end && *p=='[') {
        const char *close=memchr(p+1,']',(size_t)(end-p-1));
        if(!close || close+1!=end || close==p+1){free(name);errno=EINVAL;return -1;}
        int rc=array_parameter(sh,f,name,p+1,(size_t)(close-p-1),length,indirect,quoted);
        free(name);return rc;
    }
    if(indirect) {
        if(p!=end || length){free(name);errno=EINVAL;return -1;}
        if(!s || !name_valid(s)) {
            dprintf(2,"pksh: %s: invalid indirect reference\n",name);
            free(name);errno=EINVAL;return -1;
        }
        char *target=strdup(s);
        if(!target){free(name);return -1;}
        const char *value=sh_value(sh,target);
        if(!value && (sh->options&SH_NOUNSET))sh->abort=1;
        int rc=field_string(sh,f,value?value:"",quoted);
        free(target);free(name);return rc;
    }
    int rc=0;
    if(!s && (sh->options&SH_NOUNSET) &&
       (p==end || length || (*p!='-' && *p!='=' && *p!='+' && *p!='?' &&
        !(*p==':' && p+1<end && strchr("-=+?",p[1]))))) {
        dprintf(2,"pksh: %s: unbound variable\n",name);
        sh->abort=1;errno=EINVAL;free(name);return -1;
    }
    if(length) {
        if(p!=end){errno=EINVAL;rc=-1;}
        else {
            size_t n=(*start=='@' || *start=='*')?sh->argc:s?strlen(s):0;
            snprintf(buf,sizeof buf,"%zu",n);
            rc=field_string(sh,f,buf,quoted);
        }
    } else if(p==end)rc=field_string(sh,f,s?s:"",quoted);
    else if(*p=='/') {
        p++;
        int all=p<end && *p=='/';
        p+=all;
        rc=replace_parameter(sh,f,s?s:"",(struct word){p,(size_t)(end-p)},all,quoted,depth);
    } else if(*p=='^' || *p==',') {
        char op=*p++;
        int all=p<end && *p==op;
        p+=all;
        rc=case_parameter(sh,f,s?s:"",op=='^',all,(struct word){p,(size_t)(end-p)},quoted,depth);
    } else if(*p==':' && p+1<end && !strchr("-=+?",p[1])) {
        p++;
        rc=substring_parameter(sh,f,s?s:"",(struct word){p,(size_t)(end-p)},quoted,depth);
    } else if(*p=='%' || *p=='#') {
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
                    dprintf(2,"pksh: %s: %s\n",name,*replacement?replacement:"unset parameter");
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

static int hex_digit(int c)
{
    if(c>='0' && c<='9')return c-'0';
    if(c>='a' && c<='f')return c-'a'+10;
    if(c>='A' && c<='F')return c-'A'+10;
    return -1;
}
static int ansi_byte(struct field *f,unsigned long value)
{
    char c=(char)value;
    return c?field_char(f,c,1):0;
}
static int ansi_unicode(struct field *f,unsigned long n)
{
    if(n>0x10ffff || (n>=0xd800 && n<=0xdfff)){errno=EINVAL;return -1;}
    if(n<0x80)return ansi_byte(f,n);
    if(n<0x800)
        return ansi_byte(f,0xc0|(n>>6)) || ansi_byte(f,0x80|(n&63))?-1:0;
    if(n<0x10000)
        return ansi_byte(f,0xe0|(n>>12)) || ansi_byte(f,0x80|((n>>6)&63)) ||
               ansi_byte(f,0x80|(n&63))?-1:0;
    return ansi_byte(f,0xf0|(n>>18)) || ansi_byte(f,0x80|((n>>12)&63)) ||
           ansi_byte(f,0x80|((n>>6)&63)) || ansi_byte(f,0x80|(n&63))?-1:0;
}
/* ANSI-C quotes are decoded directly into the quoted field. */
static int ansi_quote(struct field *f,const char **cursor,const char *end)
{
    const char *p=*cursor;
    f->present=1;
    while(p<end && *p!=39) {
        int c=(unsigned char)*p++;
        if(c!=92){if(field_char(f,(char)c,1)<0)return -1;continue;}
        if(p==end){errno=EINVAL;return -1;}
        c=(unsigned char)*p++;
        static const char codes[]={'a','b','e','f','n','r','t','v',92,39,34,'?',0};
        static const char decoded[]={7,8,27,12,10,13,9,11,92,39,34,'?'};
        const char *match=strchr(codes,c);
        if(match) {
            if(field_char(f,decoded[match-codes],1)<0)return -1;
        } else if(c=='c' && p<end) {
            if(ansi_byte(f,(unsigned char)*p++ & 31)<0)return -1;
        } else if((c>='0' && c<='7') || c=='x' || c=='u' || c=='U') {
            int base=c>='0' && c<='7'?8:16;
            int max=base==8?3:c=='x'?2:c=='u'?4:8;
            unsigned long n=0;int count=0;
            if(base==8){n=(unsigned)(c-'0');count++;}
            while(p<end && count<max) {
                int d=hex_digit((unsigned char)*p);
                if(d<0 || d>=base)break;
                n=n*(unsigned)base+(unsigned)d;p++;count++;
            }
            if(!count) {
                if(field_char(f,92,1)<0 || field_char(f,(char)c,1)<0)return -1;
            } else if(c=='u' || c=='U') {
                if(ansi_unicode(f,n)<0)return -1;
            } else if(ansi_byte(f,n&255)<0)return -1;
        } else {
            if(field_char(f,92,1)<0 || field_char(f,(char)c,1)<0)return -1;
        }
    }
    if(p==end){errno=EINVAL;return -1;}
    *cursor=p+1;
    return 0;
}

static int brace_expand(struct shell *sh,struct word word,enum expansion mode,
                        struct arguments *args,unsigned depth);
static int expand(struct shell *sh,struct word word,enum expansion mode,
                  struct arguments *args,unsigned depth)
{
    if(mode==NORMAL) {
        int result=brace_expand(sh,word,mode,args,depth);
        if(result)return result<0?-1:0;
    }
    if(depth>=MAX_NESTING){errno=ELOOP;return -1;}
    const char *p=word.start,*end=p+word.length;
    struct field f={.args=args,.mode=mode,.noglob=sh->options&SH_NOGLOB,
                   .nullglob=sh->options&SH_NULLGLOB,.failglob=sh->options&SH_FAILGLOB};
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
        if(*p=='\'' && mode!=HEREDOC && !quote) {
            p++;
            if(ansi_quote(&f,&p,end)<0)goto done;
        } else if(*p=='(' || *p=='{') {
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

/* Expand comma lists and numeric or alphabetic sequences before other
 * expansions. Quoted and substitution delimiters are skipped intact. */
static int brace_sequence(const char *start,size_t len,long *first,long *last,
                          long *step,int *width,int *letter)
{
    char *text=strndup(start,len);
    if(!text)return -1;
    char *dots=strstr(text,"..");
    if(!dots){free(text);return 0;}
    *dots=0;char *right=dots+2,*stride=strstr(right,"..");
    if(stride){*stride=0;stride+=2;}
    *letter=strlen(text)==1 && strlen(right)==1 &&
        isalpha((unsigned char)*text) && isalpha((unsigned char)*right);
    *width=0;
    if(*letter){*first=(unsigned char)*text;*last=(unsigned char)*right;}
    else {
        char *a,*b;errno=0;
        *first=strtol(text,&a,10);*last=strtol(right,&b,10);
        if(errno || a==text || *a || b==right || *b){free(text);return 0;}
        size_t alen=strlen(text),blen=strlen(right);
        const char *a0=*text=='-'?text+1:text,*b0=*right=='-'?right+1:right;
        if((a0[0]=='0' && a0[1]) || (b0[0]=='0' && b0[1]))
            *width=(int)(alen>blen?alen:blen);
        if(*width>32){free(text);return 0;}
    }
    *step=1;
    if(stride) {
        char *end;errno=0;long v=strtol(stride,&end,10);
        if(errno || end==stride || *end || !v || v==LONG_MIN){free(text);return 0;}
        *step=v<0?-v:v;
    }
    free(text);return 1;
}
static int brace_emit(struct shell *sh,struct word word,const char *left,const char *right,
                      const char *alternative,size_t length,enum expansion mode,
                      struct arguments *args,unsigned depth)
{
    struct text result={0};
    int rc=-1;
    if(append(&result,word.start,(size_t)(left-word.start))<0 ||
       append(&result,alternative,length)<0 ||
       append(&result,right+1,word.length-(size_t)(right+1-word.start))<0)goto done;
    rc=expand(sh,(struct word){result.bytes,result.used},mode,args,depth+1);
done:
    free(result.bytes);return rc;
}
static int brace_expand(struct shell *sh,struct word word,enum expansion mode,
                        struct arguments *args,unsigned depth)
{
    if(depth>=MAX_NESTING){errno=ELOOP;return -1;}
    const char *end=word.start+word.length;
    int quote=0;
    for(const char *left=word.start;left<end;left++) {
        char ch=*left;
        if(ch=='\\' && quote!='\'' && left+1<end){left++;continue;}
        if(quote){if(ch==quote)quote=0;continue;}
        if(ch=='\'' || ch=='"'){quote=ch;continue;}
        if(ch=='$' && left+1<end && (left[1]=='{' || left[1]=='(')) {
            const char *close=substitution_end(left+2,left[1]=='('?')':'}',0);
            if(close && close<end){left=close;continue;}
        }
        if(ch!='{')continue;
        const char *right=left+1;
        unsigned nested=0,commas=0;
        int inner_quote=0;
        for(;right<end;right++) {
            char c=*right;
            if(c=='\\' && inner_quote!='\'' && right+1<end){right++;continue;}
            if(inner_quote){if(c==inner_quote)inner_quote=0;continue;}
            if(c=='\'' || c=='"'){inner_quote=c;continue;}
            if(c=='$' && right+1<end && (right[1]=='{' || right[1]=='(')) {
                const char *close=substitution_end(right+2,right[1]=='('?')':'}',0);
                if(close && close<end){right=close;continue;}
            }
            if(c=='{')nested++;
            else if(c=='}'){if(!nested)break;nested--;}
            else if(c==',' && !nested)commas++;
        }
        if(right==end)continue;
        long first=0,last=0,step=1;int width=0,letter=0;
        int seq=commas?0:brace_sequence(left+1,(size_t)(right-left-1),&first,&last,&step,&width,&letter);
        if(seq<0)return -1;
        if(!commas && !seq)continue;
        if(commas) {
            const char *part=left+1;
            nested=0;inner_quote=0;
            for(const char *p=part;p<=right;p++) {
                char c=*p;
                if(p<right && c=='\\' && inner_quote!='\'' && p+1<right){p++;continue;}
                if(p<right && inner_quote){if(c==inner_quote)inner_quote=0;continue;}
                if(p<right && (c=='\'' || c=='"')){inner_quote=c;continue;}
                if(p<right && c=='{')nested++;
                else if(p<right && c=='}' && nested)nested--;
                if(p==right || (c==',' && !nested)) {
                    if(args->count>=4096){errno=E2BIG;return -1;}
                    if(brace_emit(sh,word,left,right,part,(size_t)(p-part),mode,args,depth)<0)return -1;
                    part=p+1;
                }
            }
        } else {
            long n=first;
            for(unsigned count=0;;count++) {
                if(count>=4096 || args->count>=4096){errno=E2BIG;return -1;}
                char buf[64];
                if(letter) {buf[0]=(char)n;buf[1]=0;}
                else if(width)snprintf(buf,sizeof buf,"%0*ld",width,n);
                else snprintf(buf,sizeof buf,"%ld",n);
                if(brace_emit(sh,word,left,right,buf,strlen(buf),mode,args,depth)<0)return -1;
                if(n==last)break;
                if(first<last) {
                    if(n>LONG_MAX-step || n+step>last)break;
                    n+=step;
                } else {
                    if(n<LONG_MIN+step || n-step<last)break;
                    n-=step;
                }
            }
        }
        return 1;
    }
    return 0;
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

static void restore_scope(struct shell *,struct sh_scope *);
static int call_function(struct shell *sh,struct sh_function *fn,unsigned n,char **v)
{
    char *source=strdup(fn->body);
    if(!source)return 1;
    char **old=sh->args,**owned=sh->owned_args;
    unsigned count=sh->argc;
    sh->args=v;sh->argc=n;sh->owned_args=NULL;
    struct sh_scope scope={.parent=sh->scope};
    sh->scope=&scope;
    sh->call_depth++;
    int result=sh_eval(sh,source,1);
    sh->call_depth--;
    restore_scope(sh,&scope);
    sh->scope=scope.parent;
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

pid_t sh_job_group(struct shell *sh,const char *spec)
{
    collect_jobs(sh,0);
    struct sh_job *job=job_spec(sh,spec);
    return job?job->pgid:-1;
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

/* PWD is usable only if it still identifies the current directory. */
static int valid_logical_cwd(const char *path)
{
    struct stat logical,current;
    return path && *path=='/' && stat(path,&logical)==0 && stat(".",&current)==0 &&
           logical.st_dev==current.st_dev && logical.st_ino==current.st_ino;
}
static int logical_path(char out[PATH_MAX],const char *base,const char *path)
{
    char joined[PATH_MAX];
    int len=*path=='/'?snprintf(joined,sizeof joined,"%s",path):
        snprintf(joined,sizeof joined,"%s/%s",base,path);
    if(len<0 || (size_t)len>=sizeof joined){errno=ENAMETOOLONG;return -1;}
    size_t used=1;out[0]='/';out[1]=0;
    for(const char *p=joined;*p;) {
        while(*p=='/')p++;
        const char *start=p;
        while(*p && *p!='/')p++;
        size_t n=(size_t)(p-start);
        if(!n || (n==1 && *start=='.'))continue;
        if(n==2 && start[0]=='.' && start[1]=='.') {
            struct stat st;
            if(stat(out,&st)<0)return -1;
            if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
            while(used>1 && out[used-1]!='/')used--;
            if(used>1)used--;
            out[used]=0;continue;
        }
        if(used+(used>1)+n>=PATH_MAX){errno=ENAMETOOLONG;return -1;}
        if(used>1)out[used++]='/';
        memcpy(out+used,start,n);used+=n;out[used]=0;
    }
    return 0;
}
static int shell_pwd(struct shell *sh,int n,char **args)
{
    int physical=0;
    for(int i=1;i<n;i++) {
        if(!strcmp(args[i],"--") && i==n-1)break;
        if(!strcmp(args[i],"-L"))physical=0;
        else if(!strcmp(args[i],"-P"))physical=1;
        else return 2;
    }
    char cwd[PATH_MAX];
    const char *path=sh_value(sh,"PWD");
    if(physical || !valid_logical_cwd(path))path=getcwd(cwd,sizeof cwd);
    if(!path){error("pwd",".");return 1;}
    return dprintf(1,"%s\n",path)<0;
}
static int change_directory(struct shell *sh,int n,char **args)
{
    int pos=1,physical=0;
    while(pos<n && args[pos][0]=='-' && args[pos][1]) {
        if(!strcmp(args[pos],"--")){pos++;break;}
        if(!strcmp(args[pos],"-L"))physical=0;
        else if(!strcmp(args[pos],"-P"))physical=1;
        else break;
        pos++;
    }
    const char *path=pos==n?sh_value(sh,"HOME"):args[pos];
    int print=path && !strcmp(path,"-");
    if(print)path=sh_value(sh,"OLDPWD");
    if(n>pos+1 || !path || !*path){dprintf(2,"cd: expected directory\n");return 2;}
    char old[PATH_MAX],now[PATH_MAX],candidate[PATH_MAX],normalized[PATH_MAX];
    const char *pwd=sh_value(sh,"PWD");
    if(valid_logical_cwd(pwd))snprintf(old,sizeof old,"%s",pwd);
    else if(!getcwd(old,sizeof old))old[0]=0;
    const char *target=path,*cdpath=sh_value(sh,"CDPATH");
    if(!print && cdpath && *path!='/' && strcmp(path,".") && strcmp(path,"..") &&
       strncmp(path,"./",2) && strncmp(path,"../",3)) {
        for(;;) {
            size_t len=strcspn(cdpath,":");
            int used=snprintf(candidate,sizeof candidate,"%.*s%s%s",(int)len,cdpath,len?"/":"",path);
            struct stat st;
            if(used>=0 && (size_t)used<sizeof candidate && stat(candidate,&st)==0 && S_ISDIR(st.st_mode)) {
                target=candidate;if(len)print=1;break;
            }
            if(!cdpath[len])break;
            cdpath+=len+1;
        }
    }
    if(!physical && *old) {
        if(logical_path(normalized,old,target)<0)return 1;
        target=normalized;
    }
    if(chdir(target)<0){error("cd",path);return 1;}
    const char *newpwd;
    if(!physical && *old)newpwd=normalized;
    else if(!(newpwd=getcwd(now,sizeof now)))return 1;
    if(*old && assign(sh,"OLDPWD",old,1)<0)return 1;
    if(assign(sh,"PWD",newpwd,1)<0)return 1;
    if(print && dprintf(1,"%s\n",newpwd)<0)return 1;
    return 0;
}

struct sh_dirs {struct sh_dirs *next;char *path;};
static int dir_count(struct shell *sh)
{
    int n=1;
    for(struct sh_dirs *d=sh->dirs;d;d=d->next)if(n<INT_MAX)n++;
    return n;
}
static const char *dir_at(struct shell *sh,int index,char cwd[PATH_MAX])
{
    if(!index)return getcwd(cwd,PATH_MAX);
    struct sh_dirs *d=sh->dirs;
    while(d && --index)d=d->next;
    return d?d->path:NULL;
}
static void clear_dirs(struct shell *sh)
{
    while(sh->dirs) {
        struct sh_dirs *d=sh->dirs;sh->dirs=d->next;
        free(d->path);free(d);
    }
}
static int dir_index(const char *s,int count,int *out)
{
    if((*s!='+' && *s!='-') || !s[1])return -1;
    int n;
    if(parse_number(s+1,&n,10)<0 || n>=count)return -1;
    *out=*s=='+'?n:count-1-n;
    return 0;
}
static int print_dirs(struct shell *sh,int n,char **v)
{
    int clear=0,mode=0,index=-1;
    for(int i=1;i<n;i++) {
        if(!strcmp(v[i],"-c"))clear=1;
        else if(!strcmp(v[i],"-p"))mode=1;
        else if(!strcmp(v[i],"-v"))mode=2;
        else if(dir_index(v[i],dir_count(sh),&index)<0)return 2;
    }
    if(clear){clear_dirs(sh);return 0;}
    int count=dir_count(sh),start=index<0?0:index,stop=index<0?count:index+1;
    char cwd[PATH_MAX];
    for(int i=start;i<stop;i++) {
        const char *path=dir_at(sh,i,cwd);
        if(!path)return 1;
        if(mode==2 && dprintf(1,"%d  ",i)<0)return 1;
        if(dprintf(1,"%s%s",path,mode || i+1==stop?"\n":" ")<0)return 1;
    }
    return 0;
}
static int push_directory(struct shell *sh,int n,char **v)
{
    if(n>2)return 2;
    char cwd[PATH_MAX];
    if(!getcwd(cwd,sizeof cwd))return 1;
    if(n==1) {
        if(!sh->dirs)return 1;
        struct sh_dirs *first=sh->dirs;
        if(change_directory(sh,2,(char *[]){"cd",first->path})!=0)return 1;
        char *copy=strdup(cwd);
        if(!copy)return 1;
        free(first->path);first->path=copy;
    } else if(*v[1]=='+' || *v[1]=='-') {
        int index,count=dir_count(sh);
        if(dir_index(v[1],count,&index)<0)return 2;
        char **paths=calloc((size_t)count,sizeof *paths);
        if(!paths)return 1;
        int ok=1;
        for(int i=0;i<count;i++) {
            const char *s=dir_at(sh,i,cwd);
            if(!s || !(paths[i]=strdup(s))){ok=0;break;}
        }
        if(!ok){for(int i=0;i<count;i++)free(paths[i]);free(paths);return 1;}
        struct sh_dirs *head=NULL,**tail=&head;
        for(int i=1;i<count;i++) {
            struct sh_dirs *d=calloc(1,sizeof *d);
            if(!d) {
                while(head){d=head;head=d->next;free(d->path);free(d);}
                for(int j=0;j<count;j++)free(paths[j]);
                free(paths);return 1;
            }
            int k=(index+i)%count;
            d->path=paths[k];paths[k]=NULL;*tail=d;tail=&d->next;
        }
        int rc=change_directory(sh,2,(char *[]){"cd",paths[index]});
        if(!rc){clear_dirs(sh);sh->dirs=head;head=NULL;}
        while(head){struct sh_dirs *d=head;head=d->next;free(d->path);free(d);}
        for(int i=0;i<count;i++)free(paths[i]);
        free(paths);
        if(rc)return rc;
    } else {
        struct sh_dirs *d=calloc(1,sizeof *d);
        if(!d || !(d->path=strdup(cwd))){free(d);return 1;}
        if(change_directory(sh,2,(char *[]){"cd",v[1]})!=0){free(d->path);free(d);return 1;}
        d->next=sh->dirs;sh->dirs=d;
    }
    return print_dirs(sh,1,v);
}
static int pop_directory(struct shell *sh,int n,char **v)
{
    if(n>2)return 2;
    int index=0;
    if(n==2 && dir_index(v[1],dir_count(sh),&index)<0)return 2;
    if(!sh->dirs)return 1;
    if(!index) {
        struct sh_dirs *d=sh->dirs;
        if(change_directory(sh,2,(char *[]){"cd",d->path})!=0)return 1;
        sh->dirs=d->next;free(d->path);free(d);
    } else {
        struct sh_dirs **link=&sh->dirs;
        while(--index)link=&(*link)->next;
        struct sh_dirs *d=*link;*link=d->next;free(d->path);free(d);
    }
    return print_dirs(sh,1,v);
}

/* read accepts options before names. A single deadline covers the entire
 * read, including a stream that supplies one byte at a time. */
static int milliseconds(const char *s,int *out)
{
    unsigned long whole=0,fraction=0,scale=1;
    int digits=0;
    while(digit(*s)) {
        if(whole>(INT_MAX-(unsigned)(*s-'0'))/10u)return -1;
        whole=whole*10u+(unsigned)(*s++-'0');digits++;
    }
    if(*s=='.') {
        s++;
        while(digit(*s)) {
            if(scale<1000){fraction=fraction*10u+(unsigned)(*s-'0');scale*=10;}
            else if(*s!='0' && fraction<1000)fraction++;
            s++;digits++;
        }
    }
    if(!digits || *s || whole>(unsigned long)INT_MAX/1000)return -1;
    while(scale<1000){fraction*=10;scale*=10;}
    if(fraction>=1000){whole++;fraction=0;}
    if(whole*1000+fraction>(unsigned long)INT_MAX)return -1;
    *out=(int)(whole*1000+fraction);
    return 0;
}
static long long monotonic_ms(void)
{
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)<0)return -1;
    return (long long)t.tv_sec*1000+t.tv_nsec/1000000;
}
static int read_fields(struct shell *sh,int count,char **v)
{
    int first=1,raw=0,quiet=0,fd=0,limit=-1,exact=0,timeout=-1;
    const char *array_name=NULL;
    unsigned char delimiter='\n';
    const char *prompt=NULL;
    while(first<count && v[first][0]=='-' && v[first][1]) {
        const char *p=v[first++]+1;
        if(!strcmp(p,"-"))break;
        while(*p) {
            int option=*p++;
            if(option=='r'){raw=1;continue;}
            if(option=='s'){quiet=1;continue;}
            if(!strchr("nNdtupa",option)) {
                dprintf(2,"read: invalid option -%c\n",option);return 2;
            }
            const char *value=*p?p:(first<count?v[first++]:NULL);
            if(!value)return 2;
            if(option=='p')prompt=value;
            else if(option=='a')array_name=value;
            else if(option=='d')delimiter=(unsigned char)*value;
            else if(option=='t') {
                if(milliseconds(value,&timeout)<0)return 2;
            } else {
                int number;
                if(parse_number(value,&number,10)<0)return 2;
                if(option=='u')fd=number;
                else {limit=number;exact=option=='N';}
            }
            break;
        }
    }
    for(int i=first;i<count;i++)if(!name_valid(v[i]))return 2;
    if(array_name && !name_valid(array_name))return 2;
    if(prompt && isatty(fd) && sh_send(2,prompt,strlen(prompt))<0)return 1;
    long long deadline=-1;
    if(timeout>=0) {
        long long now=monotonic_ms();
        if(now<0)return 1;
        deadline=now+timeout;
    }
    struct termios original;
    int changed=0;
    if(isatty(fd) && (quiet || limit>=0 || delimiter!='\n')) {
        if(tcgetattr(fd,&original)<0)return 1;
        struct termios edit=original;
        if(quiet)edit.c_lflag&=~ECHO;
        if(limit>=0 || delimiter!='\n') {
            edit.c_lflag&=~ICANON;
            edit.c_cc[VMIN]=1;edit.c_cc[VTIME]=0;
        }
        if(tcsetattr(fd,TCSANOW,&edit)<0)return 1;
        changed=1;
    }
    struct text line={0},classes={0};
    const char *delim=ifs(sh);
    int rc=0,escape=0;
    if(timeout==0) {
        struct pollfd ready={.fd=fd,.events=POLLIN};
        int r=poll(&ready,1,0);
        rc=r>0 && (ready.revents&(POLLIN|POLLHUP))?0:1;
        goto done;
    }
    for(;;) {
        if(limit>=0 && line.used>=(size_t)limit)break;
        if(deadline>=0) {
            long long now=monotonic_ms();
            if(now<0){rc=1;break;}
            long long remaining=deadline-now;
            if(remaining<=0){rc=128+SIGALRM;break;}
            struct pollfd ready={.fd=fd,.events=POLLIN};
            int r=poll(&ready,1,remaining>INT_MAX?INT_MAX:(int)remaining);
            if(r==0){rc=128+SIGALRM;break;}
            if(r<0 && errno!=EINTR){rc=1;break;}
            if(r<0 && !sh_trap_pending())continue;
        }
        char c;
        ssize_t size=read(fd,&c,1);
        if(size<0 && errno==EINTR) {
            int sig=sh_trap_pending();
            if(!sig || sh->in_trap)continue;
            rc=128+sig;break;
        }
        if(size<=0){rc=1;break;}
        if(!raw && !escape && c=='\\'){escape=1;continue;}
        if(!exact && !escape && (unsigned char)c==delimiter)break;
        if(escape && c=='\n' && delimiter=='\n'){escape=0;continue;}
        char kind=(escape || !strchr(delim,c) || !c)?'x':(blank(c)?'w':'s');
        if(append(&line,&c,1)<0 || append(&classes,&kind,1)<0){rc=1;break;}
        escape=0;
    }
    if(array_name) {
        if(reset_array(sh,array_name)<0){rc=1;goto done;}
        size_t pos=0,index=0;
        while(pos<line.used) {
            while(pos<line.used && classes.bytes[pos]=='w')pos++;
            if(pos==line.used)break;
            size_t start=pos;
            while(pos<line.used && classes.bytes[pos]=='x')pos++;
            size_t end=pos;
            while(pos<line.used && classes.bytes[pos]=='w')pos++;
            if(pos<line.used && classes.bytes[pos]=='s')pos++;
            while(pos<line.used && classes.bytes[pos]=='w')pos++;
            char saved=line.bytes[end];line.bytes[end]=0;
            int result=array_assign(sh,array_name,index++,line.bytes+start);
            line.bytes[end]=saved;
            if(result<0){rc=1;break;}
        }
    } else if(first==count) {
        if(assign(sh,"REPLY",line.bytes?line.bytes:"",0)<0)rc=1;
    } else if(exact) {
        if(assign(sh,v[first],line.bytes?line.bytes:"",0)<0)rc=1;
        for(int i=first+1;i<count;i++)if(assign(sh,v[i],"",0)<0)rc=1;
    } else {
        /* Split using the quote information recorded while reading. */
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
    }
done:
    if(changed && tcsetattr(fd,TCSANOW,&original)<0)rc=1;
    free(classes.bytes);free(line.bytes);
    return rc;
}

/* Read complete records into an indexed array. -O preserves existing
 * elements and starts writing at the requested index. */
static int mapfile_builtin(struct shell *sh,int n,char **v)
{
    int trim=0,fd=0,limit=0,skip=0,offset=0,keep=0,pos=1;
    unsigned char delimiter='\n';
    while(pos<n && v[pos][0]=='-' && v[pos][1]) {
        const char *p=v[pos++]+1;
        if(!strcmp(p,"-"))break;
        while(*p) {
            int op=*p++;
            if(op=='t'){trim=1;continue;}
            if(!strchr("dn sOu",op) || op==' '){return 2;}
            const char *arg=*p?p:(pos<n?v[pos++]:NULL);
            if(!arg)return 2;
            if(op=='d')delimiter=(unsigned char)*arg;
            else {
                int value;
                if(parse_number(arg,&value,10)<0)return 2;
                if(op=='n')limit=value;
                else if(op=='s')skip=value;
                else if(op=='u')fd=value;
                else {offset=value;keep=1;}
            }
            break;
        }
    }
    if(n-pos>1)return 2;
    const char *name=pos<n?v[pos]:"MAPFILE";
    if(!name_valid(name) || (unsigned)offset>=ARRAY_LIMIT)return 2;
    if(!keep && reset_array(sh,name)<0)return 1;
    int records=0;
    while(!limit || records<limit) {
        struct text line={0};
        int eof=0;
        for(;;) {
            char c;
            ssize_t got=read(fd,&c,1);
            if(got<0 && errno==EINTR) {
                if(sh_trap_pending() && !sh->in_trap){free(line.bytes);return 1;}
                continue;
            }
            if(got<0){free(line.bytes);return 1;}
            if(!got){eof=1;break;}
            if((unsigned char)c==delimiter) {
                if(!trim && c && append(&line,&c,1)<0){free(line.bytes);return 1;}
                break;
            }
            if(c && append(&line,&c,1)<0){free(line.bytes);return 1;}
        }
        if(eof && !line.used){free(line.bytes);break;}
        if(skip>0)skip--;
        else {
            if((unsigned)offset>=ARRAY_LIMIT || array_assign(sh,name,(size_t)offset,line.bytes?line.bytes:"")<0) {
                free(line.bytes);return 1;
            }
            offset++;records++;
        }
        free(line.bytes);
        if(eof)break;
    }
    return 0;
}
/* Single-quoted output can be read back by the shell, including quotes. */
static int print_quoted(int fd,const char *s)
{
    if(sh_send(fd,"'",1)<0)return -1;
    for(;*s;s++) {
        if(*s=='\'') {
            if(sh_send(fd,"'\\''",4)<0)return -1;
        } else if(sh_send(fd,s,1)<0)return -1;
    }
    return sh_send(fd,"'",1);
}
static int valid_alias(const char *s)
{
    if(!*s)return 0;
    for(;*s;s++)if(!name_char(*s) && !strchr("-.!,:+%",*s))return 0;
    return 1;
}
static int show_alias(struct sh_alias *a)
{
    return dprintf(1,"alias %s=",a->name)<0 || print_quoted(1,a->value)<0 ||
           sh_send(1,"\n",1)<0;
}
static int alias_builtin(struct shell *sh,int n,char **v)
{
    if(n==1 || (n==2 && !strcmp(v[1],"-p"))) {
        for(struct sh_alias *a=sh->aliases;a;a=a->next)if(show_alias(a))return 1;
        return 0;
    }
    int rc=0;
    for(int i=1;i<n;i++) {
        char *eq=strchr(v[i],'=');
        if(eq)*eq=0;
        if(!valid_alias(v[i])){dprintf(2,"alias: invalid name: %s\n",v[i]);rc=1;continue;}
        struct sh_alias *a=alias_find(sh,v[i]);
        if(!eq) {
            if(!a){dprintf(2,"alias: %s: not found\n",v[i]);rc=1;}
            else if(show_alias(a))rc=1;
            continue;
        }
        char *value=strdup(eq+1);
        if(!value)return 1;
        if(!a) {
            a=calloc(1,sizeof *a);
            if(!a || !(a->name=strdup(v[i]))){free(a);free(value);return 1;}
            a->next=sh->aliases;sh->aliases=a;
        }
        free(a->value);a->value=value;
    }
    return rc;
}
static int unalias_builtin(struct shell *sh,int n,char **v)
{
    if(n==2 && !strcmp(v[1],"-a")) {
        while(sh->aliases) {
            struct sh_alias *a=sh->aliases;sh->aliases=a->next;
            free(a->name);free(a->value);free(a);
        }
        return 0;
    }
    if(n<2)return 2;
    int rc=0;
    for(int i=1;i<n;i++) {
        struct sh_alias **link=&sh->aliases;
        while(*link && strcmp((*link)->name,v[i]))link=&(*link)->next;
        if(!*link){dprintf(2,"unalias: %s: not found\n",v[i]);rc=1;continue;}
        struct sh_alias *a=*link;*link=a->next;
        free(a->name);free(a->value);free(a);
    }
    return rc;
}

/* Local variables use a detached binding. A nested call therefore sees
 * the nearest binding, and the caller's attributes survive every return. */
static int local_binding(struct shell *sh,const char *name)
{
    struct sh_scope *scope=sh->scope;
    if(!scope){errno=EINVAL;return -1;}
    for(struct sh_local *l=scope->locals;l;l=l->next)
        if(!strcmp(l->name,name))return 0;
    struct sh_var *old=variable(sh,name);
    if(old && old->readonly){errno=EPERM;return -1;}
    struct sh_local *local=calloc(1,sizeof *local);
    struct sh_var *fresh=calloc(1,sizeof *fresh);
    const char *env=getenv(name);
    if(!local || !fresh || !(local->name=strdup(name)) || !(fresh->name=strdup(name)) ||
       (env && !(local->environment=strdup(env)))) {
        if(local){free(local->name);free(local->environment);free(local);}
        if(fresh){free(fresh->name);free(fresh);}
        return -1;
    }
    fresh->exported=env!=NULL;
    if(unsetenv(name)<0) {
        free(local->name);free(local->environment);free(local);
        free(fresh->name);free(fresh);return -1;
    }
    if(old) {
        struct sh_var **link=&sh->variables;
        while(*link!=old)link=&(*link)->next;
        *link=old->next;
        local->previous=old;
    }
    fresh->next=sh->variables;sh->variables=fresh;
    local->next=scope->locals;scope->locals=local;
    return 0;
}
static void restore_scope(struct shell *sh,struct sh_scope *scope)
{
    while(scope->locals) {
        struct sh_local *l=scope->locals;scope->locals=l->next;
        struct sh_var **link=&sh->variables;
        while(*link && strcmp((*link)->name,l->name))link=&(*link)->next;
        if(*link) {
            struct sh_var *v=*link;*link=v->next;
            variable_free(v);
        }
        if(l->previous){l->previous->next=sh->variables;sh->variables=l->previous;}
        if(l->environment)(void)setenv(l->name,l->environment,1);
        else (void)unsetenv(l->name);
        free(l->name);free(l->environment);free(l);
    }
}
static int array_literal(struct shell *,const char *,struct word,int);
/* Print a reusable declaration, including sparse array indices. */
static int show_declaration(struct sh_var *var,int ro)
{
    if(dprintf(1,"%s ",ro?"readonly":"declare")<0)return 1;
    if(!ro && dprintf(1,"-%s%s%s ",var->array?"a":(!var->readonly && !var->exported?"-":""),
                      var->readonly?"r":"",var->exported?"x":"")<0)return 1;
    if(dprintf(1,"%s=",var->name)<0)return 1;
    if(var->array) {
        int first=1;
        if(sh_send(1,"(",1)<0)return 1;
        for(size_t i=0;i<var->capacity;i++)if(var->items[i]) {
            if(!first && sh_send(1," ",1)<0)return 1;
            if(dprintf(1,"[%zu]=",i)<0 || print_quoted(1,var->items[i]))return 1;
            first=0;
        }
        if(sh_send(1,")",1)<0)return 1;
    } else if(print_quoted(1,var->value?var->value:""))return 1;
    return sh_send(1,"\n",1)<0;
}
static int declare_builtin(struct shell *sh,int n,char **v)
{
    int local=!strcmp(v[0],"local"),ro=!strcmp(v[0],"readonly");
    int print=0,exported=0,global=0,readonly=ro,indexed=0,pos=1;
    for(;pos<n && v[pos][0]=='-' && v[pos][1];pos++) {
        if(!strcmp(v[pos],"--")){pos++;break;}
        for(const char *f=v[pos]+1;*f;f++) {
            if(*f=='p')print=1;
            else if(*f=='r')readonly=1;
            else if(*f=='x')exported=1;
            else if(*f=='a')indexed=1;
            else if(*f=='g' && !local && !ro)global=1;
            else {dprintf(2,"%s: unsupported option -%c\n",v[0],*f);return 2;}
        }
    }
    if(local && !sh->scope){dprintf(2,"local: not in a function\n");return 1;}
    if(global && sh->scope){dprintf(2,"declare: -g within a function is not supported\n");return 2;}
    if(pos==n) {
        if(local)return 0;
        for(struct sh_var *var=sh->variables;var;var=var->next) {
            if(ro && !var->readonly)continue;
            if(indexed && !var->array)continue;
            if(readonly && !var->readonly)continue;
            if(exported && !var->exported)continue;
            if(show_declaration(var,ro))return 1;
        }
        return 0;
    }
    int rc=0;
    for(int i=pos;i<n;i++) {
        char *eq=strchr(v[i],'=');
        if(eq)*eq=0;
        if(!name_valid(v[i])){dprintf(2,"%s: invalid name: %s\n",v[0],v[i]);rc=1;continue;}
        if(print) {
            struct sh_var *var=variable(sh,v[i]);
            const char *value=sh_value(sh,v[i]);
            if(!var && !value){rc=1;continue;}
            if(var) {if(show_declaration(var,ro))return 1;}
            else if(dprintf(1,"%s %s=",ro?"readonly":"declare --",v[i])<0 ||
                    print_quoted(1,value?value:"") || sh_send(1,"\n",1)<0)return 1;
            continue;
        }
        if((local || (!ro && !global && sh->scope)) && local_binding(sh,v[i])<0) {
            error(v[0],v[i]);rc=1;continue;
        }
        struct sh_var *var=variable(sh,v[i]);
        const char *value=eq?eq+1:sh_value(sh,v[i]);
        if(var && var->readonly && !eq && readonly)continue;
        if(eq && eq[1]=='(' && strlen(eq+1)>=2 && eq[1+strlen(eq+1)-1]==')') {
            if(array_literal(sh,v[i],(struct word){eq+1,strlen(eq+1)},0)<0) {
                error(v[0],v[i]);rc=1;continue;
            }
            var=variable(sh,v[i]);
            if(readonly && var)var->readonly=1;
            continue;
        }
        if(indexed) {
            if(var && var->readonly){error(v[0],v[i]);rc=1;continue;}
            if(!var || !var->array) {
                const char *old=value;
                char *copy=old?strdup(old):NULL;
                if(old && !copy){rc=1;continue;}
                if(reset_array(sh,v[i])<0 || ((eq || copy) && array_assign(sh,v[i],0,eq?eq+1:copy)<0)) {
                    free(copy);rc=1;continue;
                }
                free(copy);
            } else if(eq && array_assign(sh,v[i],0,eq+1)<0){rc=1;continue;}
            var=variable(sh,v[i]);
            if(readonly && var)var->readonly=1;
            continue;
        }
        if(!var || eq || exported) {
            if(assign(sh,v[i],value?value:"",exported)<0){error(v[0],v[i]);rc=1;continue;}
            var=variable(sh,v[i]);
        }
        if(readonly && var)var->readonly=1;
    }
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
        struct sh_var *var=variable(sh,v[i]);
        if(var && var->readonly && !eq) {
            if(var->array || setenv(v[i],data?data:"",1)<0)return 1;
            var->exported=1;continue;
        }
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

static const char *const builtins[]={
        ":",".","[","alias","declare","local","readonly","shopt","source","unalias","let","help",
        "break","cd","command","continue","echo","eval","exec",
        "bg","exit","export","false","fg","getopts","jobs","printf","pwd","read","reap","return",
        "set","shift","shutdown","test","trap","true","type","umask","unset","wait",
        "dirs","pushd","popd","history","typeset","mapfile","readarray",
        "builtin","enable","hash","times","compgen","complete","compopt","kill","ulimit","fc",NULL
    };
static const char *const keywords[]={
    "!","{","}","[[","]]","case","do","done","elif","else","esac","fi","for","function","if",
    "in","then","until","while",NULL};
const char *sh_builtin_at(unsigned i)
{
    for(unsigned j=0;builtins[j];j++)if(!i--)return builtins[j];
    return NULL;
}
int sh_builtin_index(const char *name)
{
    for(int i=0;builtins[i];i++)if(!strcmp(name,builtins[i]))return i;
    return -1;
}
int sh_builtin_enabled(struct shell *sh,const char *name)
{
    int i=sh_builtin_index(name);
    return i>=0 && i<64 && !(sh->disabled_builtins&(UINT64_C(1)<<i));
}
const char *sh_name_at(struct shell *sh,enum sh_name_kind kind,unsigned index)
{
    if(kind==SH_NAMES_BUILTIN || kind==SH_NAMES_KEYWORD) {
        const char *const *names=kind==SH_NAMES_BUILTIN?builtins:keywords;
        for(unsigned i=0;names[i];i++)if(kind!=SH_NAMES_BUILTIN || sh_builtin_enabled(sh,names[i])) {
            if(!index--)return names[i];
        }
    } else if(kind==SH_NAMES_ALIAS) {
        for(struct sh_alias *a=sh->aliases;a;a=a->next)if(!index--)return a->name;
    } else if(kind==SH_NAMES_FUNCTION) {
        for(struct sh_function *f=sh->functions;f;f=f->next)if(!index--)return f->name;
    } else if(kind==SH_NAMES_VARIABLE || kind==SH_NAMES_EXPORT) {
        for(struct sh_var *v=sh->variables;v;v=v->next)
            if(kind==SH_NAMES_VARIABLE || v->exported)if(!index--)return v->name;
        extern char **environ;
        for(char **e=environ;e && *e;e++) {
            const char *eq=strchr(*e,'=');
            if(!eq || (size_t)(eq-*e)>=256)continue;
            char name[256];memcpy(name,*e,(size_t)(eq-*e));name[eq-*e]=0;
            if(!variable(sh,name) && !index--) {
                static char result[256];strcpy(result,name);return result;
            }
        }
    }
    return NULL;
}
const char *sh_completion_name(struct shell *sh,unsigned index)
{
    for(int k=SH_NAMES_BUILTIN;k<=SH_NAMES_FUNCTION;k++) {
        const char *name;
        for(unsigned i=0;(name=sh_name_at(sh,(enum sh_name_kind)k,i));i++)
            if(!index--)return name;
    }
    return NULL;
}

enum describe_mode { DESCRIBE_NAME, DESCRIBE_VERBOSE, DESCRIBE_KIND, DESCRIBE_PATH, DESCRIBE_FORCE_PATH };
static int describe(struct shell *sh,const char *name,int mode,int standard_path,int no_functions)
{
    const char *kind=NULL,*label=NULL,*found=name;
    if(mode!=DESCRIBE_FORCE_PATH && in_names(name,keywords)){kind="a shell keyword";label="keyword";}
    struct sh_alias *alias=alias_find(sh,name);
    if(mode!=DESCRIBE_FORCE_PATH && !kind && alias && (sh->options&SH_EXPAND_ALIASES)) {
        kind="an alias";label="alias";
        if(mode==DESCRIBE_VERBOSE)return dprintf(1,"%s is aliased to %s\n",name,alias->value)<0;
    }
    if(!no_functions && mode!=DESCRIBE_FORCE_PATH)
        for(struct sh_function *fn=sh->functions;!kind && fn;fn=fn->next)
            if(!strcmp(fn->name,name)){kind="a shell function";label="function";}
    if(mode!=DESCRIBE_FORCE_PATH && !kind && sh_builtin_enabled(sh,name)){kind="a shell builtin";label="builtin";}
    if(kind && mode==DESCRIBE_PATH)return 1;
    char candidate[PATH_MAX];
    if(!kind) {
        if(standard_path) {
            struct shell standard=*sh;
            (void)standard;
            if(snprintf(candidate,sizeof candidate,"/bin/%s",name)>0 &&
               access(candidate,X_OK)==0) {found=kind=candidate;label="file";}
        } else {
            const char *resolved=sh_resolve_command(sh,name,candidate,sizeof candidate,0);
            if(resolved){found=kind=resolved;label="file";}
        }
    }
    if(!kind) {
        if(mode==DESCRIBE_VERBOSE)dprintf(2,"%s: not found\n",name);
        return 127;
    }
    if(mode==DESCRIBE_KIND)return dprintf(1,"%s\n",label)<0;
    if(mode==DESCRIBE_VERBOSE)return dprintf(1,"%s is %s\n",name,kind)<0;
    return dprintf(1,"%s\n",found)<0;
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

int sh_set_options(struct shell *sh,int n,char **v)
{
    return set_options(sh,n,v);
}

int sh_invoke_builtin(struct shell *sh,int n,char **v)
{
    const char *name=v[0];
    if(!sh_builtin_enabled(sh,name))return -1;
    int special=sh_command_builtin(sh,n,v);
    if(special>=0)return special;
    special=sh_completion_builtin(sh,n,v);
    if(special>=0)return special;
    if(!strcmp(name,"fc"))return sh_fc_builtin(sh,n,v);
    if(!strcmp(name,":") || !strcmp(name,"true"))return 0;
    if(!strcmp(name,"false"))return 1;
    if(!strcmp(name,"test") || !strcmp(name,"["))return sh_test(n,v);
    if(!strcmp(name,"printf")) {
        if(n>1 && !strcmp(v[1],"-v")) {
            if(n<4 || !name_valid(v[2]))return 2;
            char path[]="/tmp/pksh-printf-XXXXXX";
            int fd=mkstemp(path);
            if(fd<0)return 1;
            if(unlink(path)<0){close(fd);return 1;}
            char **args=calloc((size_t)n-1,sizeof *args);
            if(!args){close(fd);return 1;}
            args[0]=v[0];
            for(int i=3;i<n;i++)args[i-2]=v[i];
            int rc=sh_printf_fd(fd,n-2,args);
            free(args);
            struct text output={0};
            if(lseek(fd,0,SEEK_SET)<0)rc=1;
            char buf[512];
            while(!rc) {
                ssize_t got=read(fd,buf,sizeof buf);
                if(got<0 && errno==EINTR)continue;
                if(got<0){rc=1;break;}
                if(!got)break;
                if(memchr(buf,0,(size_t)got) || append(&output,buf,(size_t)got)<0){rc=1;break;}
            }
            close(fd);
            if(!rc && assign(sh,v[2],output.bytes?output.bytes:"",0)<0)rc=1;
            free(output.bytes);return rc;
        }
        if(n>1 && !strcmp(v[1],"--")){v++;n--;v[0]=(char *)"printf";}
        return sh_printf(n,v);
    }
    if(!strcmp(name,"echo"))return sh_echo(n,v);
    if(!strcmp(name,"pwd"))return shell_pwd(sh,n,v);
    if(!strcmp(name,"history"))return sh_history_builtin(sh,n,v);
    if(!strcmp(name,"dirs"))return print_dirs(sh,n,v);
    if(!strcmp(name,"pushd"))return push_directory(sh,n,v);
    if(!strcmp(name,"popd"))return pop_directory(sh,n,v);
    if(!strcmp(name,"alias"))return alias_builtin(sh,n,v);
    if(!strcmp(name,"unalias"))return unalias_builtin(sh,n,v);
    if(!strcmp(name,"local") || !strcmp(name,"readonly") || !strcmp(name,"declare") ||
       !strcmp(name,"typeset"))return declare_builtin(sh,n,v);
    if(!strcmp(name,"shopt")) {
        if(n<3 || (strcmp(v[1],"-s") && strcmp(v[1],"-u") && strcmp(v[1],"-q")))return 2;
        int rc=0;
        for(int i=2;i<n;i++) {
            unsigned flag=!strcmp(v[i],"expand_aliases")?SH_EXPAND_ALIASES:
                          !strcmp(v[i],"nullglob")?SH_NULLGLOB:
                          !strcmp(v[i],"failglob")?SH_FAILGLOB:0;
            if(!flag){dprintf(2,"shopt: %s: unknown option\n",v[i]);rc=1;continue;}
            if(!strcmp(v[1],"-s"))sh->options|=flag;
            else if(!strcmp(v[1],"-u"))sh->options&=~flag;
            else if(!(sh->options&flag))rc=1;
        }
        return rc;
    }
    if(!strcmp(name,"let")) {
        if(n<2)return 1;
        long value=0;
        for(int i=1;i<n;i++)if(sh_arithmetic(sh,v[i],&value)<0) {
            dprintf(2,"let: invalid expression: %s\n",v[i]);return 1;
        }
        return !value;
    }
    if(!strcmp(name,"help")) {
        static const char *const lines[]={
            "Navigation  cd pwd", "Variables   export readonly local declare unset",
            "Commands    alias unalias type command builtin enable hash eval source . exec",
            "Completion  compgen complete compopt",
            "Control     set shopt shift return break continue exit let",
            "Input       read mapfile readarray getopts", "Jobs        jobs fg bg wait reap",
            "Signals     trap kill", "System      times ulimit", "History     history fc", "Output      printf echo",NULL};
        if(n==1){for(unsigned i=0;lines[i];i++)if(dprintf(1,"%s\n",lines[i])<0)return 1;return 0;}
        int rc=0;
        for(int i=1;i<n;i++) {
            int found=0;
            for(unsigned j=0;lines[j];j++) {
                const char *p=lines[j];
                while(*p && *p!=' ')p++;
                while(*p==' ')p++;
                while(*p) {
                    size_t len=strcspn(p," ");
                    if(strlen(v[i])==len && !memcmp(p,v[i],len)){found=1;break;}
                    p+=len;while(*p==' ')p++;
                }
                if(found){if(dprintf(1,"%s\n",lines[j])<0)return 1;break;}
            }
            if(!found){dprintf(2,"help: no help for %s\n",v[i]);rc=1;}
        }
        return rc;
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
        int rc=0,mode=DESCRIBE_VERBOSE,no_functions=0,i=1;
        for(;i<n && v[i][0]=='-' && v[i][1];i++) {
            if(!strcmp(v[i],"--")){i++;break;}
            for(const char *p=v[i]+1;*p;p++) {
                if(*p=='t')mode=DESCRIBE_KIND;
                else if(*p=='p')mode=DESCRIBE_PATH;
                else if(*p=='P')mode=DESCRIBE_FORCE_PATH;
                else if(*p=='f')no_functions=1;
                else return 2;
            }
        }
        if(i==n)return 2;
        for(;i<n;i++)if(describe(sh,v[i],mode,0,no_functions))rc=1;
        return rc;
    }
    if(!strcmp(name,"trap"))return sh_trap(sh,n,v);
    if(!strcmp(name,"read"))return read_fields(sh,n,v);
    if(!strcmp(name,"mapfile") || !strcmp(name,"readarray"))return mapfile_builtin(sh,n,v);
    if(!strcmp(name,"umask")) {
        int mode=0;
        if(n==1){mode=(int)umask(0);umask((mode_t)mode);return dprintf(1,"%04o\n",(unsigned)mode)<0;}
        if(n!=2 || parse_number(v[1],&mode,8)<0 || mode>0777)return 2;
        umask((mode_t)mode);
        return 0;
    }
    if(!strcmp(name,"set")) {
        if(n==1) {
            for(struct sh_var *var=sh->variables;var;var=var->next) {
                if(dprintf(1,"%s=",var->name)<0 || print_quoted(1,var->value?var->value:"")<0 ||
                   sh_send(1,"\n",1)<0)return 1;
            }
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
        int result=combined.used?sh_eval_lines(sh,combined.bytes):0;
        free(combined.bytes);
        return result;
    }
    if(!strcmp(name,".") || !strcmp(name,"source")) {
        if(n<2)return 2;
        char path[PATH_MAX];
        const char *file=v[1],*search=sh_value(sh,"PATH");
        if(!strchr(file,'/') && search) {
            while(1) {
                size_t len=strcspn(search,":");
                int used=snprintf(path,sizeof path,"%.*s%s%s",(int)len,search,len?"/":"",file);
                if(used>=0 && (size_t)used<sizeof path && access(path,R_OK)==0){file=path;break;}
                if(!search[len])break;
                search+=len+1;
            }
        }
        char **old=sh->args,**owned=sh->owned_args;
        unsigned count=sh->argc;
        if(n>2){sh->args=v+2;sh->argc=(unsigned)n-2;sh->owned_args=NULL;}
        sh->call_depth++;
        int result=sh_script(sh,file);
        if(n>2){free_vector(sh->owned_args);sh->args=old;sh->argc=count;sh->owned_args=owned;}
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
    if(r->kind==T_HERE_STRING) {
        char *value=scalar(sh,r->word,SCALAR,0);
        if(!value)return -1;
        struct text line={0};
        int ok=append(&line,value,strlen(value))==0 && append(&line,"\n",1)==0;
        free(value);
        if(!ok){free(line.bytes);return -1;}
        struct redirect doc={.kind=T_HERE,.body={line.bytes,line.used},.literal=1};
        int fd=here_input(sh,&doc);
        free(line.bytes);
        return fd;
    }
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
        if(r->kind==T_HERE || r->kind==T_HERE_TABS || r->kind==T_HERE_STRING) {
            int fd=here_input(sh,r);
            if(fd<0){error("pksh","here-document");return -1;}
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
    if(i<w.length && w.start[i]=='[') {
        while(i<w.length && w.start[i]!=']')i++;
        if(i==w.length)return 0;
        i++;
    }
    if(i<w.length && w.start[i]=='+')i++;
    return i<w.length && w.start[i]=='='?(int)i:0;
}
static size_t assignment_name_length(struct word w)
{
    size_t n=0;
    while(n<w.length && name_char(w.start[n]))n++;
    return n;
}
static int append_value(struct shell *sh,const char *name,size_t index,int indexed,const char *data)
{
    const char *old=NULL;
    struct sh_var *var=variable(sh,name);
    if(indexed && var && var->array)old=index<var->capacity?var->items[index]:NULL;
    else if(!indexed || !index)old=sh_value(sh,name);
    struct text joined={0};
    if((old && append(&joined,old,strlen(old))<0) || append(&joined,data,strlen(data))<0) {
        free(joined.bytes);return -1;
    }
    int rc=indexed?array_assign(sh,name,index,joined.bytes):assign(sh,name,joined.bytes,0);
    free(joined.bytes);return rc;
}
static int array_literal(struct shell *sh,const char *name,struct word data,int append_mode)
{
    /* Construct the replacement separately so a failed expansion leaves the
     * previous array intact. */
    char *source=strndup(data.start+1,data.length-2);
    if(!source)return -1;
    char **items=NULL;size_t cap=0,next=0;
    struct sh_var *var=variable(sh,name);
    int rc=-1;
    if(var && var->readonly){errno=EPERM;goto done;}
    if(append_mode && var) {
        if(var->array) {
            for(size_t i=0;i<var->capacity;i++)if(var->items[i]) {
                if(array_put(&items,&cap,i,var->items[i])<0)goto done;
                next=i+1;
            }
        } else if(var->value) {
            if(array_put(&items,&cap,0,var->value)<0)goto done;
            next=1;
        }
    }
    const char *cursor=source;
    for(;;) {
        struct token token=lexer(&cursor);
        if(token.kind==T_END)break;
        if(token.kind==T_NL)continue;
        if(token.kind!=T_WORD){errno=EINVAL;goto done;}
        struct word w=token.word;
        if(w.length>3 && w.start[0]=='[') {
            const char *end=memchr(w.start,']',w.length);
            if(end && end+1<w.start+w.length && end[1]=='=') {
                char *sub=strndup(w.start+1,(size_t)(end-w.start-1));
                if(!sub)goto done;
                int bad=array_index(sh,sub,&next);free(sub);
                if(bad<0)goto done;
                w.length-=(size_t)(end+2-w.start);w.start=end+2;
                char *value=scalar(sh,w,SCALAR,0);
                if(!value)goto done;
                bad=array_put(&items,&cap,next,value);
                free(value);
                if(bad<0)goto done;
                next++;continue;
            }
        }
        struct arguments args={0};
        if(expand(sh,w,NORMAL,&args,0)<0){release(&args);goto done;}
        for(unsigned i=0;i<args.count;i++) {
            if(array_put(&items,&cap,next++,args.v[i])<0){release(&args);goto done;}
        }
        release(&args);
    }
    if(!var) {
        if(assign(sh,name,"",0)<0)goto done;
        var=variable(sh,name);
    }
    free(var->value);var->value=NULL;
    array_free(var->items,var->capacity);
    var->items=items;var->capacity=cap;var->array=1;items=NULL;cap=0;
    if(var->exported){(void)unsetenv(name);var->exported=0;}
    rc=0;
done:
    free(source);array_free(items,cap);return rc;
}
static int assignment(struct shell *sh,struct word w,int equal,int exported)
{
    size_t len=assignment_name_length(w);
    char *name=strndup(w.start,len);
    if(!name)return -1;
    int add=equal>0 && w.start[equal-1]=='+';
    int indexed=len<(size_t)equal && w.start[len]=='[';
    size_t index=0;
    if(indexed) {
        size_t size=(size_t)equal-len-2-(size_t)add;
        char *sub=strndup(w.start+len+1,size);
        if(!sub){free(name);return -1;}
        int rc=array_index(sh,sub,&index);free(sub);
        if(rc<0){free(name);return -1;}
    }
    w.start+=equal+1;w.length-=(size_t)equal+1;
    int rc;
    if(!indexed && w.length>=2 && w.start[0]=='(' && w.start[w.length-1]==')')
        rc=array_literal(sh,name,w,add);
    else {
        char *data=scalar(sh,w,SCALAR,0);
        if(!data)rc=-1;
        else if(add)rc=append_value(sh,name,index,indexed,data);
        else if(indexed)rc=array_assign(sh,name,index,data);
        else rc=assign(sh,name,data,exported);
        free(data);
    }
    free(name);return rc;
}

struct binding {
    struct binding *next;
    char *name,*environment;
    struct sh_var *previous;
};
static int save_binding(struct shell *sh,struct binding **stack,struct word w,int length)
{
    struct binding *binding=calloc(1,sizeof *binding);
    if(!binding)return -1;
    (void)length;
    binding->name=strndup(w.start,assignment_name_length(w));
    if(!binding->name){free(binding);return -1;}
    struct sh_var *copy=NULL;
    const char *env=getenv(binding->name);
    if(env && !(binding->environment=strdup(env)))goto failed;
    struct sh_var *old=variable(sh,binding->name);
    if(old) {
        copy=calloc(1,sizeof *copy);
        if(!copy || !(copy->name=strdup(old->name)))goto failed;
        copy->exported=old->exported;copy->readonly=old->readonly;copy->array=old->array;
        if(old->value && !(copy->value=strdup(old->value)))goto failed;
        for(size_t i=0;i<old->capacity;i++)if(old->items[i] &&
            array_put(&copy->items,&copy->capacity,i,old->items[i])<0)goto failed;
        struct sh_var **link=&sh->variables;
        while(*link!=old)link=&(*link)->next;
        *link=old->next;
        binding->previous=old;
        copy->next=sh->variables;sh->variables=copy;
    }
    binding->next=*stack;
    *stack=binding;
    return 0;
failed:
    if(copy)variable_free(copy);
    free(binding->name);free(binding->environment);free(binding);
    return -1;
}
static void restore_bindings(struct shell *sh,struct binding *stack)
{
    while(stack) {
        struct binding *b=stack;
        struct sh_var **link=&sh->variables;
        while(*link && strcmp((*link)->name,b->name))link=&(*link)->next;
        if(*link) {
            struct sh_var *v=*link;*link=v->next;variable_free(v);
        }
        if(b->previous){b->previous->next=sh->variables;sh->variables=b->previous;}
        if(b->environment)(void)setenv(b->name,b->environment,1);
        else (void)unsetenv(b->name);
        stack=b->next;
        free(b->name);free(b->environment);free(b);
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
        int declaration=argv.count && (!strcmp(argv.v[0],"export") || !strcmp(argv.v[0],"local") ||
            !strcmp(argv.v[0],"readonly") || !strcmp(argv.v[0],"declare") || !strcmp(argv.v[0],"typeset")) &&
            assignment_word(w->word);
        if(declaration && w->word.length && w->word.start[w->word.length-1]==')') {
            char *raw=strndup(w->word.start,w->word.length);
            int failed=!raw || push(&argv,raw)<0;
            free(raw);
            if(failed)goto done;
        } else if(expand(sh,w->word,declaration?SCALAR:NORMAL,&argv,0)<0) {
            if(sh->abort){rc=127;goto done;}
            error("pksh","expansion");goto done;
        }
    }
    char **v=argv.v;
    unsigned n=argv.count;
    if((sh->options&SH_XTRACE) && !sh->tracing) {
        sh->tracing=1;
        const char *prefix=sh_value(sh,"PS4");
        if(!prefix)prefix="+ ";
        char *expanded_prefix=scalar(sh,(struct word){prefix,strlen(prefix)},SCALAR,0);
        if(expanded_prefix){(void)sh_send(2,expanded_prefix,strlen(expanded_prefix));free(expanded_prefix);}
        else (void)sh_send(2,"+ ",2);
        int space=0;
        for(struct words *w=cmd->words;w!=first;w=w->next) {
            if(space++)(void)sh_send(2," ",1);
            (void)sh_send(2,w->word.start,w->word.length);
        }
        for(unsigned i=0;i<n;i++) {
            if(space++)(void)sh_send(2," ",1);
            char *format[]={"printf","%q",v[i],NULL};
            (void)sh_printf_fd(2,3,format);
        }
        (void)sh_send(2,"\n",1);
        sh->tracing=0;
    }
    int keep=!n || !strcmp(v[0],"export") || !strcmp(v[0],":") || !strcmp(v[0],"unset") ||
             !strcmp(v[0],"eval") || !strcmp(v[0],"trap") || !strcmp(v[0],".") || !strcmp(v[0],"set") ||
             !strcmp(v[0],"exec");
    for(struct words *w=cmd->words;w!=first;w=w->next) {
        int length=assignment_word(w->word);
        if((!keep && save_binding(sh,&saved,w->word,length)<0) ||
           assignment(sh,w->word,length,n!=0)<0){error("pksh","assignment");goto done;}
    }
    if(!n){rc=sh->substituted?sh->last_substitution:0;goto done;}
    int replace=!strcmp(v[0],"exec") && sh_builtin_enabled(sh,"exec");
    int command=!strcmp(v[0],"command") && sh_builtin_enabled(sh,"command");
    if(!replace && !command) {
        for(struct sh_function *fn=sh->functions;fn;fn=fn->next) {
            if(!strcmp(fn->name,v[0])){rc=call_function(sh,fn,n-1,v+1);goto done;}
        }
    }
    /* These two builtins need the execution path below even when invoked
     * through builtin. Do not resolve a function with the same name. */
    if(!strcmp(v[0],"builtin") && sh_builtin_enabled(sh,"builtin") && n>1) {
        unsigned skip=!strcmp(v[1],"--")?2:1;
        if(skip<n && (!strcmp(v[skip],"command") || !strcmp(v[skip],"exec")) &&
           sh_builtin_enabled(sh,v[skip])) {
            v+=skip;n-=skip;
            replace=!strcmp(v[0],"exec");
            command=!strcmp(v[0],"command");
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
            for(unsigned i=0;i<n;i++)rc=describe(sh,v[i],query=='V'?DESCRIBE_VERBOSE:DESCRIBE_NAME,standard_path,0);
            goto done;
        }
    }
    if(!replace) {
        rc=sh_invoke_builtin(sh,(int)n,v);
        if(rc>=0)goto done;
    }
    char resolved_path[PATH_MAX];
    const char *resolved=NULL;
    if(!standard_path)resolved=sh_resolve_command(sh,v[0],resolved_path,sizeof resolved_path,1);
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
        } else {
            if(resolved && strchr(resolved,'/'))execvp(resolved,v);
            else execvp(v[0],v);
        }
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

static int arithmetic_command(struct shell *sh,const char *source,long *value)
{
    char *expanded=scalar(sh,(struct word){source,strlen(source)},SCALAR,0);
    if(!expanded)return -1;
    int rc=*expanded?sh_arithmetic(sh,expanded,value):0;
    free(expanded);
    return rc;
}
static int arithmetic_loop(struct shell *sh,struct command *cmd)
{
    char *source=strndup(cmd->source.start,cmd->source.length);
    if(!source)return 1;
    char *parts[3]={source,NULL,NULL};
    unsigned part=0,depth=0;
    for(char *p=source;*p;p++) {
        if(*p=='(')depth++;
        else if(*p==')' && depth)depth--;
        else if(*p==';' && !depth && part<2){*p=0;parts[++part]=p+1;}
    }
    long value=0;int rc=0;
    if(part!=2 || arithmetic_command(sh,parts[0],&value)<0){free(source);return 2;}
    sh->loop_depth++;
    while(!sh->abort) {
        const char *p=parts[1];
        while(isspace((unsigned char)*p))p++;
        value=1;
        if(*p && arithmetic_command(sh,p,&value)<0){rc=2;break;}
        if(!value)break;
        rc=execute_list(sh,cmd->body);
        if(loop_done(sh))break;
        if(arithmetic_command(sh,parts[2],&value)<0){rc=2;break;}
    }
    sh->loop_depth--;
    free(source);return rc;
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
    for(unsigned i=0;!sh->abort;i++) {
        if(cmd->kind==FOR) {
            if(i>=args.count)break;
            if(assign(sh,name,args.v[i],0)<0){result=1;break;}
        } else {
            sh->ignore_errexit++;
            int test=execute_list(sh,cmd->test);
            sh->ignore_errexit--;
            if(sh->abort){result=sh->status;break;}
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
    int fall=0,result=0;
    for(struct arm *a=cmd->arms;a;a=a->next) {
        int matched=fall;
        if(!matched)for(struct words *w=a->patterns;w;w=w->next) {
            char *pattern=scalar(sh,w->word,PATTERN,0);
            if(!pattern){free(subject);return 1;}
            matched=!fnmatch(pattern,subject,0);
            free(pattern);
            if(matched)break;
        }
        if(!matched)continue;
        result=execute_list(sh,a->body);
        if(sh->flow || sh->abort || a->ending==T_ENDARM || !a->ending)break;
        fall=a->ending==T_FALLTHROUGH;
    }
    free(subject);
    return result;
}

/* Conditional expressions keep their own token stream. In particular,
 * metacharacters inside an unquoted regular expression are ordinary text. */
struct cond_parser {
    struct shell *sh;
    const char *cursor,*end;
    struct word token;
    int bad;
};
static void cond_next(struct cond_parser *c)
{
    const char *p=c->cursor;
    while(p<c->end && isspace((unsigned char)*p))p++;
    const char *start=p;
    if(p<c->end && (*p=='(' || *p==')'))p++;
    else if(p+1<c->end && ((!memcmp(p,"&&",2)) || (!memcmp(p,"||",2))))p+=2;
    else {
        int quote=0;
        while(p<c->end && (quote || !isspace((unsigned char)*p))) {
            if(*p=='\\' && quote!='\'' && p+1<c->end){p+=2;continue;}
            if(!quote && (*p=='\'' || *p=='"'))quote=*p++;
            else if(quote && *p==quote){quote=0;p++;}
            else if(quote!='\'' && *p=='$' && p+1<c->end && (p[1]=='(' || p[1]=='{')) {
                const char *close=substitution_end(p+2,p[1]=='('?')':'}',0);
                if(!close || close>=c->end){c->bad=1;break;}
                p=close+1;
            } else p++;
        }
        if(quote)c->bad=1;
    }
    c->token=(struct word){start,(size_t)(p-start)};
    c->cursor=p;
}
static int cond_is(struct cond_parser *c,const char *s)
{
    return word_is(c->token,s);
}
static char *cond_value(struct cond_parser *c,enum expansion mode,int live)
{
    if(!c->token.length){c->bad=1;return NULL;}
    char *value=live?scalar(c->sh,c->token,mode,0):strdup("");
    if(!value)c->bad=1;
    cond_next(c);
    return value;
}
static int cond_number(struct cond_parser *c,const char *s,long *out,int live)
{
    if(!live){*out=0;return 0;}
    if(sh_arithmetic(c->sh,s,out)<0){c->bad=1;return -1;}
    return 0;
}
static int cond_or(struct cond_parser *,int,unsigned);
static int cond_atom(struct cond_parser *c,int live,unsigned depth)
{
    if(depth>48){c->bad=1;return 0;}
    if(cond_is(c,"!")){cond_next(c);return !cond_atom(c,live,depth+1);}
    if(cond_is(c,"(")) {
        cond_next(c);
        int result=cond_or(c,live,depth+1);
        if(!cond_is(c,")"))c->bad=1;
        else cond_next(c);
        return result;
    }
    static const char *const unary[]={
        "-a","-b","-c","-d","-e","-f","-g","-h","-k","-L","-n","-p","-r",
        "-s","-S","-t","-u","-v","-w","-x","-z",NULL};
    int op=0;
    for(unsigned i=0;unary[i];i++)if(cond_is(c,unary[i])){op=1;break;}
    if(op) {
        char *operator=cond_value(c,SCALAR,1);
        char *value=cond_value(c,SCALAR,live);
        int result=0;
        if(operator && value && live) {
            if(!strcmp(operator,"-v"))result=sh_value(c->sh,value)!=NULL;
            else {
                char *args[]={"test",operator,value,NULL};
                int status=sh_test(3,args);
                if(status==2)c->bad=1;
                result=status==0;
            }
        }
        free(operator);free(value);return result;
    }
    char *left=cond_value(c,SCALAR,live);
    if(!left)return 0;
    if(!c->token.length || cond_is(c,"&&") || cond_is(c,"||") || cond_is(c,")")) {
        int result=live && *left;free(left);return result;
    }
    static const char *const binary[]={
        "=","==","!=","=~","<",">","-eq","-ne","-lt","-le","-gt","-ge","-nt","-ot","-ef",NULL};
    const char *opname=NULL;
    for(unsigned i=0;binary[i];i++)if(cond_is(c,binary[i])){opname=binary[i];break;}
    if(!opname){free(left);c->bad=1;return 0;}
    cond_next(c);
    int pattern=!strcmp(opname,"=") || !strcmp(opname,"==") || !strcmp(opname,"!=");
    char *right=cond_value(c,pattern?PATTERN:!strcmp(opname,"=~")?REGEX:SCALAR,live);
    int result=0;
    if(right && live) {
        if(pattern) {
            result=fnmatch(right,left,0)==0;
            if(!strcmp(opname,"!="))result=!result;
        } else if(!strcmp(opname,"=~")) {
            regex_t regex;
            int status=regcomp(&regex,right,REG_EXTENDED);
            if(status)c->bad=1;
            else {
                regmatch_t matches[32];
                size_t count=regex.re_nsub+1;
                if(count>sizeof matches/sizeof matches[0])count=sizeof matches/sizeof matches[0];
                result=regexec(&regex,left,count,matches,0)==0;
                if(reset_array(c->sh,"BASH_REMATCH")<0)c->bad=1;
                if(result)for(size_t i=0;i<count;i++) {
                    char *part=matches[i].rm_so<0?strdup(""):
                        strndup(left+matches[i].rm_so,(size_t)(matches[i].rm_eo-matches[i].rm_so));
                    if(!part || array_assign(c->sh,"BASH_REMATCH",i,part)<0)c->bad=1;
                    free(part);
                }
                regfree(&regex);
            }
        } else if(!strcmp(opname,"<"))result=strcmp(left,right)<0;
        else if(!strcmp(opname,">"))result=strcmp(left,right)>0;
        else if(opname[0]=='-' && strchr("enlg",opname[1])) {
            long a,b;
            if(cond_number(c,left,&a,1)==0 && cond_number(c,right,&b,1)==0) {
                if(!strcmp(opname,"-eq"))result=a==b;
                else if(!strcmp(opname,"-ne"))result=a!=b;
                else if(!strcmp(opname,"-lt"))result=a<b;
                else if(!strcmp(opname,"-le"))result=a<=b;
                else if(!strcmp(opname,"-gt"))result=a>b;
                else if(!strcmp(opname,"-ge"))result=a>=b;
            }
        } else {
            struct stat a,b;
            int first=stat(left,&a)==0,second=stat(right,&b)==0;
            if(!strcmp(opname,"-ef"))result=first && second && a.st_dev==b.st_dev && a.st_ino==b.st_ino;
            else if(!strcmp(opname,"-nt"))result=first && (!second || a.st_mtime>b.st_mtime);
            else if(!strcmp(opname,"-ot"))result=second && (!first || a.st_mtime<b.st_mtime);
        }
    }
    free(left);free(right);
    return result;
}
static int cond_and(struct cond_parser *c,int live,unsigned depth)
{
    int value=cond_atom(c,live,depth+1);
    while(!c->bad && cond_is(c,"&&")) {
        cond_next(c);
        int rhs=cond_atom(c,live && value,depth+1);
        value=value && rhs;
    }
    return value;
}
static int cond_or(struct cond_parser *c,int live,unsigned depth)
{
    int value=cond_and(c,live,depth+1);
    while(!c->bad && cond_is(c,"||")) {
        cond_next(c);
        int rhs=cond_and(c,live && !value,depth+1);
        value=value || rhs;
    }
    return value;
}
static int conditional(struct shell *sh,struct word source)
{
    struct cond_parser c={.sh=sh,.cursor=source.start,.end=source.start+source.length};
    cond_next(&c);
    if(!c.token.length)return 1;
    int result=cond_or(&c,1,0);
    if(c.bad || c.token.length){dprintf(2,"pksh: invalid conditional expression\n");return 2;}
    return !result;
}

static int run_command(struct shell *sh,struct command *cmd,int child)
{
    if(cmd->kind==SUBSHELL && !child) {
        struct sh_job *job=sh->interactive?calloc(1,sizeof *job):NULL;
        int gate[2]={-1,-1};
        if(sh->interactive && (!job || pipe(gate)<0)){free(job);return 1;}
        pid_t pid=fork();
        if(pid<0){if(gate[0]>=0)close(gate[0]);if(gate[1]>=0)close(gate[1]);free(job);error("pksh","subshell");return 1;}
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
    case CONDITIONAL:result=conditional(sh,cmd->source);break;
    case ARITH_FOR:result=arithmetic_loop(sh,cmd);break;
    case ARITH: {
        char *formula=scalar(sh,cmd->source,SCALAR,0);
        long value=0;
        if(!formula || sh_arithmetic(sh,formula,&value)<0) {
            dprintf(2,"pksh: invalid arithmetic expression\n");result=2;
        } else result=!value;
        free(formula);
        break;
    }
    case FUNCTION:result=define_function(sh,cmd);break;
    case GROUP:case SUBSHELL:result=execute_list(sh,cmd->body);break;
    case CASE:result=choose(sh,cmd);break;
    case IF:
        sh->ignore_errexit++;
        result=execute_list(sh,cmd->test);
        sh->ignore_errexit--;
        if(!sh->flow && !sh->abort)result=execute_list(sh,result?cmd->otherwise:cmd->body);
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
        if(cmd->next && pipe(fds)<0){error("pksh","pipe");failed=1;break;}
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
            error("pksh","fork");failed=1;break;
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
    for(struct pipeline *p=pipes;p && !sh->flow && !sh->abort;p=p->next) {
        if((p->test==T_AND && sh->status) || (p->test==T_OR && !sh->status))continue;
        int ignored=p->next!=NULL || p->invert;
        sh->ignore_errexit+=ignored;
        int result=pipeline(sh,p);
        sh->ignore_errexit-=ignored;
        sh->status=p->invert?!result:result;
        sh_trap_dispatch(sh);
        if(sh->status && !sh->ignore_errexit && !ignored && (sh->options&SH_ERREXIT))sh->abort=1;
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
    for(;list && !sh->flow && !sh->abort;list=list->next) {
        collect_jobs(sh,0);
        sh->status=list->background?background(sh,list->pipes):and_or(sh,list->pipes);
    }
    return sh->status;
}

int sh_eval(struct shell *sh,const char *source,int final)
{
    if(sh->eval_depth>=16 || strlen(source)>SOURCE_LIMIT) {
        dprintf(2,"pksh: input or nesting limit exceeded\n");
        return sh->status=2;
    }
    sh->syntax_error=0;
    struct parser p={.cursor=source,.sh=sh};
    advance(&p);
    struct list *list=parse_list(&p,NULL,T_END);
    int result=sh->status;
    if(p.pool.failed){error("pksh","parser");result=sh->status=1;}
    else if(p.error==SH_INCOMPLETE && !final)result=SH_INCOMPLETE;
    else if(p.error || p.current.kind!=T_END) {
        sh->syntax_error=1;
        dprintf(2,"pksh: invalid or incomplete syntax\n");
        result=sh->status=2;
    } else if(list) {
        sh->eval_depth++;
        result=execute_list(sh,list);
        sh->eval_depth--;
    }
    discard(&p.pool);
    free_alias_inputs(&p);
    return result;
}

/* Read complete commands one at a time, including multi-line compounds
 * and here-documents. This also gives -c and eval normal alias timing. */
int sh_eval_lines(struct shell *sh,const char *source)
{
    if(strlen(source)>SOURCE_LIMIT){dprintf(2,"pksh: input too long\n");return 2;}
    struct text input={0};
    int result=sh->status;
    for(const char *p=source;*p;p++) {
        if(append(&input,p,1)<0){result=2;break;}
        if(*p=='\n') {
            size_t slash=0;
            while(slash+1<input.used && input.bytes[input.used-slash-2]=='\\')slash++;
            if(slash%2)continue;
            result=sh_eval(sh,input.bytes,0);
            if(result==SH_INCOMPLETE)continue;
            input.used=0;
            if(sh->flow || sh->syntax_error || sh->abort)break;
        }
    }
    if(input.used && !sh->flow && !sh->syntax_error && !sh->abort)result=sh_eval(sh,input.bytes,1);
    free(input.bytes);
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
                if(sh->flow || sh->syntax_error || sh->abort)break;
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
        variable_free(var);
    }
    while(sh->jobs) {
        struct sh_job *next=sh->jobs->next;
        free(sh->jobs);sh->jobs=next;
    }
    clear_dirs(sh);
    sh_command_cleanup(sh);
    sh_completion_cleanup(sh);
    while(sh->aliases) {
        struct sh_alias *a=sh->aliases;sh->aliases=a->next;
        free(a->name);free(a->value);free(a);
    }
    while(sh->functions) {
        struct sh_function *fn=sh->functions;sh->functions=fn->next;
        free(fn->name);free(fn->body);free(fn);
    }
}

/* Expand a completion word list using the same quoting and expansion rules as
 * command arguments. Operators are rejected rather than executed as commands. */
int sh_expand_wordlist(struct shell *sh,const char *source,
                       int (*emit)(void *,const char *),void *context)
{
    const char *cursor=source;
    for(;;) {
        struct token t=lexer(&cursor);
        if(t.kind==T_END || t.kind==T_NL)return 0;
        if(t.kind!=T_WORD)return 1;
        struct arguments a={0};
        int rc=expand(sh,t.word,NORMAL,&a,0)<0?1:0;
        for(unsigned i=0;!rc && i<a.count;i++)rc=emit(context,a.v[i]);
        release(&a);
        if(rc)return rc;
    }
}
char *sh_capture_command(struct shell *sh,const char *source)
{
    return capture(sh,source,strlen(source));
}
/* Completion functions run in the current shell with isolated completion
 * variables. Restore all bindings even when the function returns early. */
int sh_complete_function(struct shell *sh,const char *function,const char *command,
                         const char *word,const char *line,unsigned point,
                         const char **words,size_t count,
                         int (*emit)(void *,const char *),void *context)
{
    struct sh_function *fn=sh->functions;
    while(fn && strcmp(fn->name,function))fn=fn->next;
    if(!fn)return 1;
    struct sh_scope scope={.parent=sh->scope};
    sh->scope=&scope;
    const char *names[]={"COMP_LINE","COMP_POINT","COMP_WORDS","COMP_CWORD","COMPREPLY",NULL};
    int rc=0;
    for(unsigned i=0;names[i];i++)if(local_binding(sh,names[i])<0){rc=1;break;}
    char number[32];
    if(!rc && (assign(sh,"COMP_LINE",line,0)<0 ||
       (snprintf(number,sizeof number,"%u",point),assign(sh,"COMP_POINT",number,0)<0) ||
       (snprintf(number,sizeof number,"%ld",count?(long)count-1:-1L),assign(sh,"COMP_CWORD",number,0)<0) ||
       reset_array(sh,"COMP_WORDS")<0 || reset_array(sh,"COMPREPLY")<0))rc=1;
    for(size_t i=0;!rc && i<count;i++)if(array_assign(sh,"COMP_WORDS",i,words[i])<0)rc=1;
    if(!rc) {
        char *args[]={(char *)command,(char *)word,
                      (char *)(count>1?words[count-2]:""),NULL};
        (void)call_function(sh,fn,3,args);
        struct sh_var *reply=variable(sh,"COMPREPLY");
        for(size_t i=0;reply && i<reply->capacity;i++)
            if(reply->items[i] && emit(context,reply->items[i])){rc=1;break;}
    }
    restore_scope(sh,&scope);sh->scope=scope.parent;
    return rc;
}
