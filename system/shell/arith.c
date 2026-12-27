#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "shell.h"

/* Precedence climbing. Parse both arms, but evaluate only live operands. */
struct expression {const char *s;struct shell *sh;int bad;};
enum op { OR,AND,BOR,XOR,BAND,EQ,NE,LE,GE,SHL,SHR,LT,GT,ADD,SUB,MUL,DIV,MOD,END };
static const struct {const char *text;int precedence;} operators[]={
    {"||",1},{"&&",2},{"|",3},{"^",4},{"&",5},{"==",6},{"!=",6},
    {"<=",7},{">=",7},{"<<",8},{">>",8},{"<",7},{">",7},
    {"+",9},{"-",9},{"*",10},{"/",10},{"%",10},{"",0}
};
static void space(struct expression *e)
{
    while(isspace((unsigned char)*e->s))e->s++;
}
static long expression(struct expression *,int,int,unsigned);

static long primary(struct expression *e,int live,unsigned depth)
{
    space(e);
    if(depth>48 || !*e->s){e->bad=1;return 0;}
    int c=(unsigned char)*e->s;
    if(c=='(') {
        e->s++;
        long value=expression(e,1,live,depth+1);
        space(e);
        if(*e->s!=')')e->bad=1;
        else e->s++;
        return value;
    }
    if(strchr("!~-+",c)) {
        e->s++;
        long n=primary(e,live,depth+1);
        if(c=='!')return !n;
        if(c=='~')return ~n;
        if(c=='-')return (long)(0UL-(unsigned long)n);
        return n;
    }
    if(isalpha(c) || c=='_') {
        const char *name=e->s++;
        while(isalnum((unsigned char)*e->s) || *e->s=='_')e->s++;
        if(!live)return 0;
        char *key=strndup(name,(size_t)(e->s-name));
        if(!key){e->bad=1;return 0;}
        const char *value=sh_value(e->sh,key);
        free(key);
        if(!value || !*value)return 0;
        char *end;
        errno=0;
        long n=strtol(value,&end,0);
        if(*end || errno)e->bad=1;
        return n;
    }
    char *end;
    errno=0;
    long n=strtol(e->s,&end,0);
    if(end==e->s || (live && errno))e->bad=1;
    e->s=end;
    return n;
}

static long combine(struct expression *e,enum op op,long a,long b)
{
    unsigned long x=(unsigned long)a,y=(unsigned long)b;
    switch(op) {
    case OR:return a || b;
    case AND:return a && b;
    case BOR:return a|b;
    case XOR:return a^b;
    case BAND:return a&b;
    case EQ:return a==b;
    case NE:return a!=b;
    case LE:return a<=b;
    case GE:return a>=b;
    case LT:return a<b;
    case GT:return a>b;
    case SHL:case SHR:
        if(y>=sizeof(long)*CHAR_BIT)break;
        return op==SHL?(long)(x<<y):a>>y;
    case ADD:return (long)(x+y);
    case SUB:return (long)(x-y);
    case MUL:return (long)(x*y);
    case DIV:case MOD:
        if(!b || (a==LONG_MIN && b==-1))break;
        return op==DIV?a/b:a%b;
    default:break;
    }
    e->bad=1;
    return 0;
}
static long expression(struct expression *e,int min,int live,unsigned depth)
{
    long a=primary(e,live,depth);
    while(!e->bad) {
        space(e);
        enum op op=OR;
        while(op!=END && strncmp(e->s,operators[op].text,strlen(operators[op].text)))op++;
        int prec=operators[op].precedence;
        if(prec<min)break;
        e->s+=strlen(operators[op].text);
        int use=live && !(op==OR && a) && !(op==AND && !a);
        long b=expression(e,prec+1,use,depth+1);
        if(live)a=combine(e,op,a,b);
    }
    if(min==1 && !e->bad && *e->s=='?') {
        e->s++;
        long yes=expression(e,1,live && a,depth+1);
        if(*e->s!=':'){e->bad=1;return 0;}
        e->s++;
        long no=expression(e,1,live && !a,depth+1);
        return a?yes:no;
    }
    return a;
}

int sh_arithmetic(struct shell *sh,const char *source,long *answer)
{
    struct expression e={source,sh,0};
    *answer=expression(&e,1,1,0);
    space(&e);
    if(e.bad || *e.s){errno=EINVAL;return -1;}
    return 0;
}
