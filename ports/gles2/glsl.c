/* Bounded GLSL ES expression compiler for the virgl TGSI backend.
 * Unsupported constructs are rejected with a shader log. */
#include "glsl.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum { TEXT=96, TEMPS=64, IMMS=32, LOCALS=32 };
struct token { char s[TEXT]; int kind; };
struct value { char reg[32], swz[5]; int type, matrix, sampler; };
struct local { char name[KGSL_NAME]; struct value value; };
struct parser {
    const char *p;
    struct token t;
    int vertex, failed, temp, immed, samplers, position, color, depth;
    struct kgsl_info *info;
    const struct kgsl_info *layout;
    char body[KGSL_SOURCE], declarations[KGSL_SOURCE], log[160];
    size_t bn, dn;
    char imm[IMMS][TEXT];
    struct local locals[LOCALS];
    unsigned nlocals;
};
static void message(char *out,size_t n,const char *s) {
    if(n)snprintf(out,n,"%s",s);
}
static void fail(struct parser *p,const char *s) {
    if(!p->failed)message(p->log,sizeof p->log,s);
    p->failed=1;
}
static void append(struct parser *p,char *dst,size_t *used,const char *fmt,...) {
    if(p->failed)return;
    va_list ap;va_start(ap,fmt);
    int n=vsnprintf(dst+*used,KGSL_SOURCE-*used,fmt,ap);
    va_end(ap);
    if(n<0 || (size_t)n>=KGSL_SOURCE-*used){fail(p,"Shader exceeds compiler output limit.");return;}
    *used+=(size_t)n;
}
static void next(struct parser *p) {
    const char *s=p->p;
    for(;;) {
        while(*s && isspace((unsigned char)*s))s++;
        if(s[0]=='/' && s[1]=='/') {while(*s && *s!='\n')s++;continue;}
        if(s[0]=='/' && s[1]=='*') {
            s+=2;while(*s && !(s[0]=='*' && s[1]=='/'))s++;
            if(!*s){fail(p,"Unterminated comment.");break;}s+=2;continue;
        }
        if(*s=='#') {
            ++s;while(*s==' ' || *s=='\t')s++;
            if(strncmp(s,"version",7) || (isalnum((unsigned char)s[7]) || s[7]=='_')) {
                fail(p,"Only the #version directive is supported.");break;
            }
            while(*s && *s!='\n')s++;
            continue;
        }
        break;
    }
    p->t=(struct token){{0},0};
    if(!*s || p->failed){p->p=s;return;}
    const char *start=s;
    if(isalpha((unsigned char)*s) || *s=='_') {
        p->t.kind=1;s++;while(isalnum((unsigned char)*s) || *s=='_')s++;
    } else if(isdigit((unsigned char)*s) || (*s=='.' && isdigit((unsigned char)s[1]))) {
        p->t.kind=2;
        while(isdigit((unsigned char)*s))s++;
        if(*s=='.'){s++;while(isdigit((unsigned char)*s))s++;}
        if(*s=='e' || *s=='E') {
            s++;if(*s=='+' || *s=='-')s++;
            if(!isdigit((unsigned char)*s)){fail(p,"Invalid exponent.");return;}
            while(isdigit((unsigned char)*s))s++;
        }
        if(*s=='f' || *s=='F')s++;
    } else {p->t.kind=3;s++;}
    size_t n=(size_t)(s-start);
    if(n>=sizeof p->t.s){fail(p,"Token is too long.");return;}
    memcpy(p->t.s,start,n);p->t.s[n]=0;p->p=s;
}
static int is(struct parser *p,const char *s) {return !strcmp(p->t.s,s);}
static int take(struct parser *p,const char *s) {
    if(!is(p,s))return 0;
    next(p);return 1;
}
static void need(struct parser *p,const char *s) {
    if(!take(p,s))fail(p,"Unexpected token.");
}
static int type_of(const char *s) {
    if(!strcmp(s,"float"))return KGSL_FLOAT;
    if(!strcmp(s,"vec2"))return KGSL_VEC2;
    if(!strcmp(s,"vec3"))return KGSL_VEC3;
    if(!strcmp(s,"vec4"))return KGSL_VEC4;
    if(!strcmp(s,"mat4"))return KGSL_MAT4;
    if(!strcmp(s,"sampler2D"))return KGSL_SAMPLER2D;
    return 0;
}
static void precision(struct parser *p) {
    if(is(p,"lowp") || is(p,"mediump") || is(p,"highp"))next(p);
}
const struct kgsl_var *kgsl_find(const struct kgsl_info *i,int kind,const char *name) {
    if(i && name)for(unsigned n=0;n<i->count;n++)
        if(i->vars[n].kind==kind && !strcmp(i->vars[n].name,name))return &i->vars[n];
    return NULL;
}
static const struct kgsl_var *find_any(const struct kgsl_info *i,const char *name) {
    for(unsigned n=0;n<i->count;n++)if(!strcmp(i->vars[n].name,name))return &i->vars[n];
    return NULL;
}
static int slots(int type) {return type==KGSL_MAT4?4:1;}
static int limit(int kind) {
    return kind==KGSL_ATTR || kind==KGSL_VARYING?8:kind==KGSL_UNIFORM?16:kind==KGSL_SAMPLER?4:1;
}
static int free_slot(const struct kgsl_info *i,int kind,int type,int slot) {
    if(slot<0 || slot+slots(type)>limit(kind))return 0;
    for(unsigned n=0;n<i->count;n++) {
        const struct kgsl_var *v=&i->vars[n];
        if(v->kind==kind && slot<v->slot+slots(v->type) && v->slot<slot+slots(type))return 0;
    }
    return 1;
}
static void add_var(struct parser *p,int kind,int type,const char *name) {
    struct kgsl_info *i=p->info;
    if(strlen(name)>=KGSL_NAME || i->count>=KGSL_VARS || find_any(i,name)) {
        fail(p,"Duplicate or excessive shader variables.");return;
    }
    int slot=0;
    if(p->layout) {
        const struct kgsl_var *v=kgsl_find(p->layout,kind,name);
        if(!v || v->type!=type){fail(p,"Shader interface does not match.");return;}
        slot=v->slot;
    } else while(slot<limit(kind) && !free_slot(i,kind,type,slot))slot++;
    if(!free_slot(i,kind,type,slot)){fail(p,"Shader location limit exceeded.");return;}
    struct kgsl_var *v=&i->vars[i->count++];
    strcpy(v->name,name);v->kind=kind;v->type=type;v->slot=slot;
}
static struct value invalid(void) {struct value v={{0},{0},0,-1,-1};return v;}
static struct value regval(const char *reg,int type) {
    struct value v=invalid();snprintf(v.reg,sizeof v.reg,"%s",reg);
    strcpy(v.swz,type==KGSL_FLOAT?"xxxx":"xyzw");v.type=type;return v;
}
static struct value varval(struct parser *p,const struct kgsl_var *v) {
    char r[32];int slot=v->slot;
    if(v->kind==KGSL_ATTR)snprintf(r,sizeof r,"IN[%d]",slot);
    else if(v->kind==KGSL_VARYING)snprintf(r,sizeof r,p->vertex?"OUT[%d]":"IN[%d]",p->vertex?slot+1:slot);
    else if(v->kind==KGSL_UNIFORM)snprintf(r,sizeof r,"CONST[%d]",slot);
    else if(v->kind==KGSL_COLOR)strcpy(r,"OUT[0]");
    else {struct value x=invalid();x.type=KGSL_SAMPLER2D;x.sampler=slot;return x;}
    struct value x=regval(r,v->type);
    if(v->type==KGSL_MAT4)x.matrix=slot;
    return x;
}
static struct value temp(struct parser *p,int type) {
    if(p->temp>=TEMPS){fail(p,"Too many temporary registers.");return invalid();}
    char r[32];snprintf(r,sizeof r,"TEMP[%d]",p->temp++);
    return regval(r,type);
}
static void operand(char *out,size_t n,struct value v) {
    snprintf(out,n,"%s.%s",v.reg,v.swz);
}
static void move_mask(struct parser *p,struct value dst,const char *mask,struct value src) {
    /* TGSI write masks select destination lanes without packing the source. */
    char lanes[5]="xxxx";
    const char *xy="xyzw";
    for(size_t i=0;mask[i];i++) {
        const char *lane=strchr(xy,mask[i]);
        if(lane)lanes[lane-xy]=src.swz[i];
    }
    memcpy(src.swz,lanes,sizeof lanes);
    char a[48];operand(a,sizeof a,src);
    append(p,p->body,&p->bn,"MOV %s.%s, %s\n",dst.reg,mask,a);
}
static struct value number(struct parser *p) {
    if(p->immed>=IMMS){fail(p,"Too many constants.");return invalid();}
    int i=p->immed++;char s[TEXT];strcpy(s,p->t.s);
    size_t n=strlen(s);if(n && (s[n-1]=='f' || s[n-1]=='F'))s[--n]=0;
    int rc;
    if(strchr(s,'.') || strchr(s,'e') || strchr(s,'E'))rc=snprintf(p->imm[i],TEXT,"%s",s);
    else rc=snprintf(p->imm[i],TEXT,"%s.0",s);
    if(rc<0 || rc>=TEXT){fail(p,"Number too long.");return invalid();}
    next(p);char r[32];snprintf(r,sizeof r,"IMM[%d]",i);return regval(r,KGSL_FLOAT);
}
static void swizzle(struct parser *p,struct value *v) {
    if(!take(p,"."))return;
    const char *s=p->t.s,*xy="xyzw",*rgba="rgba";size_t n=strlen(s);
    if(p->t.kind!=1 || n<1 || n>4 || v->type<1 || v->type>4) {
        fail(p,"Invalid vector swizzle.");return;
    }
    char w[5];
    for(size_t j=0;j<n;j++) {
        const char *q=strchr(xy,s[j]);int k;
        if(q)k=(int)(q-xy);
        else {q=strchr(rgba,s[j]);k=q?(int)(q-rgba):-1;}
        if(k<0 || k>=v->type){fail(p,"Swizzle component out of range.");return;}
        w[j]=v->swz[k];
    }
    for(size_t j=n;j<4;j++)w[j]=w[n-1];
    w[4]=0;strcpy(v->swz,w);v->type=(int)n;next(p);
}
static struct value expression(struct parser *,int);
/* GLSL built-ins are lowered to TGSI. Scalar-only TGSI operations are
 * emitted component by component so vector overloads preserve every lane. */
static int numeric(struct value v) {return v.type>=KGSL_FLOAT && v.type<=KGSL_VEC4;}
static struct value binary(struct parser *p,const char *op,struct value a,struct value b,int type) {
    struct value v=temp(p,type);char x[48],y[48];
    operand(x,sizeof x,a);operand(y,sizeof y,b);
    append(p,p->body,&p->bn,"%s %s, %s, %s\n",op,v.reg,x,y);
    return v;
}
static struct value unary(struct parser *p,const char *op,struct value a,int scalar_op) {
    struct value v=temp(p,a.type);char x[48];operand(x,sizeof x,a);
    if(!scalar_op || a.type==KGSL_FLOAT)append(p,p->body,&p->bn,"%s %s, %s\n",op,v.reg,x);
    else for(int i=0;i<a.type;i++) {
        struct value lane=a;memset(lane.swz,a.swz[i],4);lane.swz[4]=0;
        operand(x,sizeof x,lane);
        append(p,p->body,&p->bn,"%s %s.%c, %s\n",op,v.reg,"xyzw"[i],x);
    }
    return v;
}
static struct value dot_value(struct parser *p,struct value a,struct value b) {
    char x[48],y[48];operand(x,sizeof x,a);operand(y,sizeof y,b);
    struct value v=temp(p,KGSL_FLOAT);
    append(p,p->body,&p->bn,"DP%d %s, %s, %s\n",a.type,v.reg,x,y);
    return v;
}
static struct value builtin(struct parser *p,const char *name) {
    struct value args[3];int n=0;
    if(!is(p,")"))do {
        if(n==3){fail(p,"Too many built-in arguments.");return invalid();}
        args[n++]=expression(p,0);
        if(!numeric(args[n-1])){fail(p,"Invalid built-in argument.");return invalid();}
    } while(take(p,","));
    need(p,")");
    if(p->failed)return invalid();
    struct value a=n?args[0]:invalid();
    static const struct {const char *name,*op;int scalar;} unary_ops[]={
        {"abs","ABS",0},{"floor","FLR",0},{"fract","FRC",0},
        {"sqrt","SQRT",1},{"inversesqrt","RSQ",1},{"sin","SIN",1},
        {"cos","COS",1},{"exp2","EX2",1},{"log2","LG2",1}
    };
    for(size_t i=0;i<sizeof unary_ops/sizeof unary_ops[0];i++)if(!strcmp(name,unary_ops[i].name)) {
        if(n!=1)break;
        return unary(p,unary_ops[i].op,a,unary_ops[i].scalar);
    }
    if((!strcmp(name,"length") || !strcmp(name,"normalize")) && n==1 && a.type>=2) {
        struct value d=dot_value(p,a,a);
        if(!strcmp(name,"length"))return unary(p,"SQRT",d,1);
        return binary(p,"MUL",a,unary(p,"RSQ",d,1),a.type);
    }
    if((!strcmp(name,"min") || !strcmp(name,"max")) && n==2 &&
       (args[1].type==a.type || args[1].type==KGSL_FLOAT))
        return binary(p,!strcmp(name,"min")?"MIN":"MAX",a,args[1],a.type);
    if(!strcmp(name,"clamp") && n==3 && args[1].type==args[2].type &&
       (args[1].type==a.type || args[1].type==KGSL_FLOAT)) {
        struct value v=binary(p,"MAX",a,args[1],a.type);
        return binary(p,"MIN",v,args[2],a.type);
    }
    if(!strcmp(name,"mix") && n==3 && args[1].type==a.type &&
       (args[2].type==a.type || args[2].type==KGSL_FLOAT)) {
        /* x + a * (y - x), including extrapolation. */
        struct value delta=binary(p,"SUB",args[1],a,a.type);
        struct value scaled=binary(p,"MUL",delta,args[2],a.type);
        return binary(p,"ADD",a,scaled,a.type);
    }
    if(!strcmp(name,"distance") && n==2 && a.type>=2 && args[1].type==a.type) {
        struct value d=binary(p,"SUB",a,args[1],a.type);
        return unary(p,"SQRT",dot_value(p,d,d),1);
    }
    fail(p,"Unsupported built-in or incompatible arguments.");return invalid();
}
static struct value primary(struct parser *p) {
    struct value v=invalid();
    if(take(p,"(")) {v=expression(p,0);need(p,")");}
    else if(p->t.kind==2)v=number(p);
    else if(p->t.kind==1) {
        char name[TEXT];strcpy(name,p->t.s);next(p);
        if(take(p,"(")) {
            int type=type_of(name);
            if(type>=KGSL_FLOAT && type<=KGSL_VEC4) {
                struct value args[4];int n=0,components=0;
                do {
                    if(n==4){fail(p,"Too many constructor arguments.");break;}
                    args[n++]=expression(p,0);
                    if(args[n-1].type<1 || args[n-1].type>4){fail(p,"Invalid constructor type.");break;}
                    components+=args[n-1].type;
                } while(take(p,","));
                need(p,")");
                if(!n || (n!=1 && components!=type) || (n==1 && components!=1 && components<type)) {
                    fail(p,"Invalid vector constructor.");return invalid();
                }
                if(n==1 && args[0].type==1) {v=args[0];v.type=type;}
                else {
                    v=temp(p,type);int k=0;const char *xy="xyzw";
                    for(int a=0;a<n && k<type;a++)for(int b=0;b<args[a].type && k<type;b++,k++) {
                        struct value q=args[a];char ch=q.swz[b];
                        memset(q.swz,ch,4);q.swz[4]=0;
                        char mask[2]={xy[k],0};move_mask(p,v,mask,q);
                    }
                }
            } else if(!strcmp(name,"texture2D") || !strcmp(name,"texture")) {
                struct value sampler=expression(p,0);need(p,",");
                struct value uv=expression(p,0);need(p,")");
                if(sampler.type!=KGSL_SAMPLER2D || uv.type!=KGSL_VEC2) {
                    fail(p,"texture requires sampler2D and vec2.");return invalid();
                }
                v=temp(p,KGSL_VEC4);char a[48];operand(a,sizeof a,uv);
                p->samplers|=1<<sampler.sampler;
                append(p,p->body,&p->bn,"TEX %s, %s, SAMP[%d], 2D\n",v.reg,a,sampler.sampler);
            } else if(!strcmp(name,"dot")) {
                struct value a=expression(p,0);need(p,",");struct value b=expression(p,0);need(p,")");
                if(a.type!=b.type || a.type<2 || a.type>4){fail(p,"dot requires equal vectors.");return invalid();}
                char x[48],y[48];operand(x,sizeof x,a);operand(y,sizeof y,b);
                v=temp(p,KGSL_FLOAT);append(p,p->body,&p->bn,"DP%d %s, %s, %s\n",a.type,v.reg,x,y);
            } else v=builtin(p,name);
        } else {
            const struct kgsl_var *var=find_any(p->info,name);
            if(var)v=varval(p,var);
            else if(!strcmp(name,"gl_Position") && p->vertex)v=regval("OUT[0]",4);
            else if(!strcmp(name,"gl_FragColor") && !p->vertex)v=regval("OUT[0]",4);
            else {
                for(unsigned i=0;i<p->nlocals;i++)if(!strcmp(name,p->locals[i].name))v=p->locals[i].value;
                if(!v.type){fail(p,"Unknown shader identifier.");return invalid();}
            }
        }
    } else {fail(p,"Expected shader expression.");return invalid();}
    while(is(p,".") && !p->failed)swizzle(p,&v);
    return v;
}
static int precedence(struct parser *p) {
    if(is(p,"+") || is(p,"-"))return 1;
    if(is(p,"*") || is(p,"/"))return 2;
    return -1;
}
static struct value expression(struct parser *p,int min) {
    struct value a;
    if(++p->depth>32){fail(p,"Expression nesting limit exceeded.");--p->depth;return invalid();}
    if(take(p,"-")) {
        a=expression(p,3);
        if(a.type<1 || a.type>4){fail(p,"Invalid unary minus.");--p->depth;return invalid();}
        struct value v=temp(p,a.type);char x[48];operand(x,sizeof x,a);
        append(p,p->body,&p->bn,"MOV %s, -%s\n",v.reg,x);a=v;
    } else if(take(p,"+"))a=expression(p,3);
    else a=primary(p);
    while(!p->failed) {
        int prec=precedence(p);if(prec<min)break;
        char op=p->t.s[0];next(p);struct value b=expression(p,prec+1);
        if(op=='*' && a.type==KGSL_MAT4 && b.type==KGSL_VEC4 && a.matrix>=0) {
            struct value sum=invalid();
            for(int j=0;j<4;j++) {
                struct value col=regval("CONST[0]",4),factor=b;
                snprintf(col.reg,sizeof col.reg,"CONST[%d]",a.matrix+j);
                char ch=b.swz[j];memset(factor.swz,ch,4);factor.swz[4]=0;factor.type=1;
                char x[48],y[48];operand(x,sizeof x,col);operand(y,sizeof y,factor);
                struct value term=temp(p,4);
                if(j==0)append(p,p->body,&p->bn,"MUL %s, %s, %s\n",term.reg,x,y);
                else {char z[48];operand(z,sizeof z,sum);append(p,p->body,&p->bn,"MAD %s, %s, %s, %s\n",term.reg,x,y,z);}
                sum=term;
            }
            a=sum;continue;
        }
        if(a.type<1 || a.type>4 || b.type<1 || b.type>4 ||
           (a.type!=b.type && a.type!=1 && b.type!=1)) {
            fail(p,"Incompatible arithmetic operands.");--p->depth;return invalid();
        }
        int type=a.type>b.type?a.type:b.type;
        struct value v=temp(p,type);
        char x[48],y[48];operand(x,sizeof x,a);operand(y,sizeof y,b);
        if(op=='/') {
            struct value r=temp(p,b.type);
            append(p,p->body,&p->bn,"RCP %s, %s\n",r.reg,y);
            operand(y,sizeof y,r);
            append(p,p->body,&p->bn,"MUL %s, %s, %s\n",v.reg,x,y);
        } else append(p,p->body,&p->bn,"%s %s, %s, %s\n",op=='+'?"ADD":op=='-'?"SUB":"MUL",v.reg,x,y);
        a=v;
    }
    --p->depth;
    return a;
}
static void declaration(struct parser *p) {
    int kind=-1;
    if(take(p,"uniform"))kind=KGSL_UNIFORM;
    else if(take(p,"attribute")){if(!p->vertex)fail(p,"Attribute in fragment shader.");kind=KGSL_ATTR;}
    else if(take(p,"varying"))kind=KGSL_VARYING;
    else if(take(p,"in"))kind=p->vertex?KGSL_ATTR:KGSL_VARYING;
    else if(take(p,"out"))kind=p->vertex?KGSL_VARYING:KGSL_COLOR;
    else if(take(p,"precision")) {
        precision(p);
        if(!take(p,"float") && !take(p,"int"))fail(p,"Invalid precision declaration.");
        need(p,";");return;
    } else {fail(p,"Unsupported global declaration.");return;}
    precision(p);
    int type=type_of(p->t.s);
    if(!type){fail(p,"Unsupported shader type.");return;}
    next(p);
    if(kind==KGSL_UNIFORM && type==KGSL_SAMPLER2D)kind=KGSL_SAMPLER;
    if((type==KGSL_SAMPLER2D && kind!=KGSL_SAMPLER) ||
       (type==KGSL_MAT4 && kind!=KGSL_UNIFORM) ||
       (kind==KGSL_COLOR && type!=KGSL_VEC4)) {
        fail(p,"Invalid type for shader interface.");return;
    }
    if(p->t.kind!=1){fail(p,"Expected a variable name.");return;}
    char name[TEXT];strcpy(name,p->t.s);next(p);
    add_var(p,kind,type,name);need(p,";");
}
static struct value writable(struct parser *p,const char *name) {
    const struct kgsl_var *v=find_any(p->info,name);
    if(v) {
        if((v->kind==KGSL_VARYING && p->vertex) || (v->kind==KGSL_COLOR && !p->vertex))
            return varval(p,v);
        fail(p,"Assignment to a read-only variable.");return invalid();
    }
    if(!strcmp(name,"gl_Position") && p->vertex) {
        p->position=1;return regval("OUT[0]",4);
    }
    if(!strcmp(name,"gl_FragColor") && !p->vertex) {
        p->color=1;return regval("OUT[0]",4);
    }
    for(unsigned i=0;i<p->nlocals;i++)if(!strcmp(p->locals[i].name,name))return p->locals[i].value;
    fail(p,"Unknown assignment target.");return invalid();
}
static void statement(struct parser *p) {
    int type=type_of(p->t.s);
    if(type>=KGSL_FLOAT && type<=KGSL_VEC4) {
        next(p);
        if(p->t.kind!=1 || strlen(p->t.s)>=KGSL_NAME || p->nlocals>=LOCALS ||
           find_any(p->info,p->t.s)) {fail(p,"Invalid local variable.");return;}
        char name[KGSL_NAME];strcpy(name,p->t.s);next(p);
        for(unsigned i=0;i<p->nlocals;i++)if(!strcmp(p->locals[i].name,name)) {
            fail(p,"Duplicate local variable.");return;
        }
        struct value dst=temp(p,type);
        struct local *l=&p->locals[p->nlocals++];strcpy(l->name,name);l->value=dst;
        if(take(p,"=")) {
            struct value src=expression(p,0);
            if(src.type!=type){fail(p,"Local initializer type mismatch.");return;}
            move_mask(p,dst,"xyzw",src);
        } else {fail(p,"Local variables require an initializer.");return;}
        need(p,";");return;
    }
    if(p->t.kind!=1){fail(p,"Expected an assignment.");return;}
    char name[TEXT];strcpy(name,p->t.s);next(p);
    struct value dst=writable(p,name);
    if(!dst.type)return;
    char mask[5]="xyzw";int dst_type=dst.type;
    if(take(p,".")) {
        const char *xy="xyzw",*rgba="rgba";size_t n=strlen(p->t.s);
        if(p->t.kind!=1 || n<1 || n>4 || dst_type>4){fail(p,"Invalid assignment swizzle.");return;}
        unsigned seen=0;
        for(size_t j=0;j<n;j++) {
            const char *q=strchr(xy,p->t.s[j]);int k;
            if(q)k=(int)(q-xy);
            else {q=strchr(rgba,p->t.s[j]);k=q?(int)(q-rgba):-1;}
            if(k<0 || k>=dst_type || (seen&(1U<<k))){fail(p,"Invalid assignment swizzle.");return;}
            seen|=1U<<k;mask[j]=xy[k];
        }
        /* TGSI destination masks are ordered. Arbitrary reorderings require
         * a temporary and are rejected rather than silently miscompiled. */
        for(size_t j=1;j<n;j++)if(mask[j]<mask[j-1]){fail(p,"Reordered assignment swizzles are unsupported.");return;}
        mask[n]=0;dst_type=(int)n;next(p);
    } else {
        if(dst_type<1 || dst_type>4){fail(p,"Invalid assignment type.");return;}
        mask[dst_type]=0;
    }
    need(p,"=");
    struct value src=expression(p,0);
    if(src.type!=dst_type){fail(p,"Assignment type mismatch.");return;}
    move_mask(p,dst,mask,src);need(p,";");
}
int kgsl_translate(const char *source,int vertex,const struct kgsl_info *layout,
                   struct kgsl_info *info,char *tgsi,size_t cap,char *log,size_t log_n) {
    if(!source || !info || !tgsi || !cap){message(log,log_n,"Invalid compiler arguments.");return 0;}
    struct parser p={0};memset(info,0,sizeof *info);
    p.p=source;p.vertex=!!vertex;p.info=info;p.layout=layout;next(&p);
    while(!p.failed && p.t.kind && !is(&p,"void"))declaration(&p);
    need(&p,"void");need(&p,"main");need(&p,"(");
    if(take(&p,"void")){}need(&p,")");need(&p,"{");
    while(!p.failed && p.t.kind && !is(&p,"}"))statement(&p);
    need(&p,"}");
    if(p.t.kind)fail(&p,"Only a main function is supported.");
    if(!p.failed && vertex && !p.position) {
        /* Position is tracked by assignments to the built-in. */
        if(!strstr(p.body,"OUT[0]."))fail(&p,"Vertex shader must write gl_Position.");
    }
    if(!p.failed && !vertex && !strstr(p.body,"OUT[0]."))fail(&p,"Fragment shader must write a color.");
    if(!p.failed) {
        append(&p,p.declarations,&p.dn,"%s\n",vertex?"VERT":"FRAG");
        if(vertex)append(&p,p.declarations,&p.dn,"DCL OUT[0], POSITION\n");
        else append(&p,p.declarations,&p.dn,"DCL OUT[0], COLOR\n");
        for(unsigned n=0;n<info->count;n++) {
            const struct kgsl_var *v=&info->vars[n];int s=v->slot;
            if(v->kind==KGSL_ATTR)append(&p,p.declarations,&p.dn,"DCL IN[%d]\n",s);
            if(v->kind==KGSL_VARYING) {
                if(vertex)append(&p,p.declarations,&p.dn,"DCL OUT[%d], GENERIC[%d]\n",s+1,s);
                else append(&p,p.declarations,&p.dn,"DCL IN[%d], GENERIC[%d], PERSPECTIVE\n",s,s);
            }
            if(v->kind==KGSL_UNIFORM)for(int j=0;j<slots(v->type);j++)
                append(&p,p.declarations,&p.dn,"DCL CONST[%d]\n",s+j);
            if(v->kind==KGSL_SAMPLER) {
                append(&p,p.declarations,&p.dn,"DCL SAMP[%d]\nDCL SVIEW[%d], 2D, FLOAT\n",s,s);
            }
        }
        if(p.temp)append(&p,p.declarations,&p.dn,"DCL TEMP[0..%d]\n",p.temp-1);
        for(int i=0;i<p.immed;i++)
            append(&p,p.declarations,&p.dn,"IMM[%d] FLT32 {%s, %s, %s, %s}\n",i,p.imm[i],p.imm[i],p.imm[i],p.imm[i]);
        if(!p.failed) {
            int n=snprintf(tgsi,cap,"%s%sEND\n",p.declarations,p.body);
            if(n<0 || (size_t)n>=cap)fail(&p,"Compiled shader exceeds output limit.");
        }
    }
    message(log,log_n,p.failed?p.log:"");return !p.failed;
}
/* Resolve the shared stage interface and explicit attribute bindings. */
static int add_link(struct kgsl_info *out,const struct kgsl_var *v,int slot) {
    if(out->count>=KGSL_VARS || !free_slot(out,v->kind,v->type,slot))return 0;
    out->vars[out->count]=*v;out->vars[out->count++].slot=slot;return 1;
}
int kgsl_link(const struct kgsl_info *vs,const struct kgsl_info *fs,
              const struct kgsl_binding *bindings,size_t count,struct kgsl_info *out,
              char *log,size_t log_n) {
    if(!vs || !fs || !out || (count && !bindings)) {message(log,log_n,"Invalid link arguments.");return 0;}
    memset(out,0,sizeof *out);
    for(size_t b=0;b<count;b++) {
        const struct kgsl_var *v=kgsl_find(vs,KGSL_ATTR,bindings[b].name);
        if(v && (bindings[b].slot>=8 || !add_link(out,v,(int)bindings[b].slot)))goto bad;
    }
    for(unsigned n=0;n<vs->count;n++) {
        const struct kgsl_var *v=&vs->vars[n];
        if(kgsl_find(out,v->kind,v->name))continue;
        int slot=0;while(slot<limit(v->kind) && !free_slot(out,v->kind,v->type,slot))slot++;
        if(!add_link(out,v,slot))goto bad;
    }
    for(unsigned n=0;n<fs->count;n++) {
        const struct kgsl_var *v=&fs->vars[n];
        const struct kgsl_var *old=kgsl_find(out,v->kind,v->name);
        if(old) {if(old->type!=v->type)goto bad;continue;}
        if(v->kind==KGSL_VARYING)goto bad;
        int slot=0;while(slot<limit(v->kind) && !free_slot(out,v->kind,v->type,slot))slot++;
        if(!add_link(out,v,slot))goto bad;
    }
    message(log,log_n,"");return 1;
bad:
    message(log,log_n,"Shader interface mismatch or location limit exceeded.");return 0;
}
