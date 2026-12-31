#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "shell.h"

/* Arithmetic is parsed before evaluation of each operand. Skipped operands
 * still have their syntax checked, but cannot modify shell variables. */
struct expression {const char *s;struct shell *sh;int bad;};
struct value {long number;const char *name;size_t length,index;int loaded,indexed;};
enum op {
    COMMA,SET,ADDEQ,SUBEQ,MULEQ,DIVEQ,MODEQ,SHLEQ,SHREQ,ANDEQ,XOREQ,OREQ,
    OR,AND,BOR,XOR,BAND,EQ,NE,LE,GE,SHL,SHR,LT,GT,ADD,SUB,MUL,DIV,MOD,POW,END
};
static const struct {const char *text;int precedence;} operators[]={
    {",",1},{"=",2},{"+=",2},{"-=",2},{"*=",2},{"/=",2},{"%=",2},
    {"<<=",2},{">>=",2},{"&=",2},{"^=",2},{"|=",2},
    {"||",4},{"&&",5},{"|",6},{"^",7},{"&",8},{"==",9},{"!=",9},
    {"<=",10},{">=",10},{"<<",11},{">>",11},{"<",10},{">",10},
    {"+",12},{"-",12},{"*",13},{"/",13},{"%",13},{"**",14},{"",0}
};
static void space(struct expression *e)
{
    while(isspace((unsigned char)*e->s))e->s++;
}
static int starts(struct expression *e,const char *s)
{
    return !strncmp(e->s,s,strlen(s));
}
static struct value number(long n)
{
    return (struct value){.number=n,.loaded=1};
}
static struct value expression(struct expression *,int,int,unsigned);
static long load(struct expression *e,struct value *v,int live,unsigned depth)
{
    if(!live)return 0;
    if(v->loaded || !v->name)return v->number;
    if(depth>48){e->bad=1;return 0;}
    char *name=strndup(v->name,v->length);
    if(!name){e->bad=1;return 0;}
    const char *source=v->indexed?sh_index_value(e->sh,name,v->index):sh_value(e->sh,name);
    free(name);
    v->loaded=1;
    if(source && *source) {
        char *copy=strdup(source);
        if(!copy){e->bad=1;return 0;}
        const char *saved=e->s;
        e->s=copy;
        struct value inner=expression(e,1,1,depth+1);
        v->number=load(e,&inner,1,depth+1);
        space(e);
        if(*e->s)e->bad=1;
        e->s=saved;
        free(copy);
    }
    return v->number;
}
static void store_value(struct expression *e,struct value v,long n,int live)
{
    if(!v.name){e->bad=1;return;}
    if(!live)return;
    char *name=strndup(v.name,v.length);
    char buf[3*sizeof(long)+4];
    snprintf(buf,sizeof buf,"%ld",n);
    if(!name || (v.indexed?sh_set_index(e->sh,name,v.index,buf):sh_set_value(e->sh,name,buf))<0)e->bad=1;
    free(name);
}
static int digit_value(int c)
{
    if(c>='0' && c<='9')return c-'0';
    if(c>='a' && c<='z')return c-'a'+10;
    if(c>='A' && c<='Z')return c-'A'+36;
    if(c=='@')return 62;
    if(c=='_')return 63;
    return -1;
}
static struct value literal(struct expression *e)
{
    const char *start=e->s,*p=start;
    unsigned base=0;
    while(isdigit((unsigned char)*p)) {
        if(base<=64)base=base*10u+(unsigned)(*p-'0');
        p++;
    }
    if(p>start && *p=='#') {
        if(base<2 || base>64){e->bad=1;return number(0);}
        p++;
        unsigned long n=0;int count=0;
        while(digit_value((unsigned char)*p)>=0) {
            int d=digit_value((unsigned char)*p);
            if(base<=36 && *p>='A' && *p<='Z')d=*p-'A'+10;
            if((unsigned)d>=base){e->bad=1;break;}
            n=n*base+(unsigned)d;p++;count++;
        }
        if(!count)e->bad=1;
        e->s=p;return number((long)n);
    }
    char *end;
    errno=0;
    unsigned long n=strtoul(start,&end,0);
    if(end==start || errno==ERANGE)e->bad=1;
    e->s=end;return number((long)n);
}
static struct value primary(struct expression *e,int live,unsigned depth)
{
    space(e);
    if(depth>48 || !*e->s){e->bad=1;return number(0);}
    if(starts(e,"++") || starts(e,"--")) {
        int inc=*e->s=='+';
        e->s+=2;
        struct value v=primary(e,live,depth+1);
        long n=(long)((unsigned long)load(e,&v,live,depth+1)+(inc?1UL:~0UL));
        store_value(e,v,n,live);
        return number(n);
    }
    if(strchr("!~-+",*e->s)) {
        int c=*e->s++;
        struct value v=primary(e,live,depth+1);
        long n=load(e,&v,live,depth+1);
        if(c=='!')n=!n;
        else if(c=='~')n=~n;
        else if(c=='-')n=(long)(0UL-(unsigned long)n);
        return number(n);
    }
    struct value v;
    if(*e->s=='(') {
        e->s++;
        v=expression(e,1,live,depth+1);
        space(e);
        if(*e->s!=')')e->bad=1;else e->s++;
        v=number(load(e,&v,live,depth+1));
    } else if(isalpha((unsigned char)*e->s) || *e->s=='_') {
        const char *name=e->s++;
        while(isalnum((unsigned char)*e->s) || *e->s=='_')e->s++;
        v=(struct value){.name=name,.length=(size_t)(e->s-name)};
        space(e);
        if(*e->s=='[') {
            e->s++;
            struct value sub=expression(e,1,live,depth+1);
            long index=load(e,&sub,live,depth+1);
            space(e);
            if(*e->s!=']' || (live && (index<0 || index>=65536))){e->bad=1;return number(0);}
            e->s++;
            v.indexed=1;v.index=(size_t)index;
        }
    } else if(isdigit((unsigned char)*e->s))v=literal(e);
    else {e->bad=1;return number(0);}
    space(e);
    if(starts(e,"++") || starts(e,"--")) {
        int inc=*e->s=='+';
        e->s+=2;
        long n=load(e,&v,live,depth+1);
        store_value(e,v,(long)((unsigned long)n+(inc?1UL:~0UL)),live);
        return number(n);
    }
    return v;
}
static long combine(struct expression *e,enum op op,long a,long b)
{
    unsigned long x=(unsigned long)a,y=(unsigned long)b;
    switch(op) {
    case COMMA:return b;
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
    case POW: {
        if(b<0)break;
        unsigned long result=1;
        while(y) {
            if(y&1)result*=x;
            y>>=1;
            if(y)x*=x;
        }
        return (long)result;
    }
    case DIV:case MOD:
        if(!b)break;
        if(a==LONG_MIN && b==-1)return op==DIV?LONG_MIN:0;
        return op==DIV?a/b:a%b;
    default:break;
    }
    e->bad=1;return 0;
}
static enum op peek(struct expression *e)
{
    /* Longest match also prevents '+' from consuming '+=' or '++'. */
    enum op best=END;
    size_t length=0;
    for(enum op op=0;op<END;op++) {
        size_t n=strlen(operators[op].text);
        if(n>length && starts(e,operators[op].text)){best=op;length=n;}
    }
    return best;
}
static struct value expression(struct expression *e,int min,int live,unsigned depth)
{
    if(depth>48){e->bad=1;return number(0);}
    struct value a=primary(e,live,depth+1);
    while(!e->bad) {
        space(e);
        if(*e->s=='?' && min<=3) {
            long condition=load(e,&a,live,depth+1);
            e->s++;
            struct value yes=expression(e,1,live && condition,depth+1);
            space(e);
            if(*e->s!=':'){e->bad=1;break;}
            e->s++;
            struct value no=expression(e,2,live && !condition,depth+1);
            a=number(load(e,condition?&yes:&no,live,depth+1));
            continue;
        }
        enum op op=peek(e);
        if(operators[op].precedence<min)break;
        /* Increment and decrement are consumed by primary, never as two
         * separate binary operators. */
        e->s+=strlen(operators[op].text);
        int assignment=op>=SET && op<=OREQ;
        long left=op==SET?0:load(e,&a,live,depth+1);
        int right_live=live && !(op==OR && left) && !(op==AND && !left);
        struct value b=expression(e,operators[op].precedence+((assignment || op==POW)?0:1),right_live,depth+1);
        long right=load(e,&b,right_live,depth+1),result=0;
        if(assignment) {
            static const enum op compound[]={END,ADD,SUB,MUL,DIV,MOD,SHL,SHR,BAND,XOR,BOR};
            result=op==SET?right:live?combine(e,compound[op-SET],left,right):0;
            store_value(e,a,result,live);
        } else if(live)result=combine(e,op,left,right);
        a=number(result);
    }
    return a;
}
int sh_arithmetic(struct shell *sh,const char *source,long *answer)
{
    struct expression e={source,sh,0};
    struct value v=expression(&e,1,1,0);
    *answer=load(&e,&v,1,0);
    space(&e);
    if(e.bad || *e.s){errno=EINVAL;return -1;}
    return 0;
}
