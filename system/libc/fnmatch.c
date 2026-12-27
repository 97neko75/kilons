#include <ctype.h>
#include <fnmatch.h>
#include <string.h>

static int character_class(const char *s,size_t length,int c)
{
#define CLASS(name) if(length==sizeof(#name)-1 && !memcmp(s,#name,length))return is##name(c)
    CLASS(alnum); CLASS(alpha); CLASS(blank); CLASS(cntrl);
    CLASS(digit); CLASS(graph); CLASS(lower); CLASS(print);
    CLASS(punct); CLASS(space); CLASS(upper); CLASS(xdigit);
#undef CLASS
    return 0;
}

static int fold(int c,int flags){return flags&FNM_CASEFOLD?tolower(c):c;}

static int take(const char **p,int flags)
{
    if(!(flags&FNM_NOESCAPE) && **p=='\\' && (*p)[1])(*p)++;
    return fold((unsigned char)*(*p)++,flags);
}

static int bracket(const char **pattern,int c,int flags)
{
    const char *p=*pattern+1;
    int match=0,negate=*p=='!' || *p=='^';
    p+=negate;
    const char *first=p;
    while(*p && (*p!=']' || p==first)) {
        if(*p=='[' && p[1]==':') {
            const char *end=strstr(p+2,":]");
            if(end) {
                if(character_class(p+2,(size_t)(end-p-2),c))match=1;
                p=end+2;
                continue;
            }
        }
        int lo=take(&p,flags),hi=lo;
        if(*p=='-' && p[1] && p[1]!=']') {
            p++;
            hi=take(&p,flags);
        }
        if(lo<=fold(c,flags) && fold(c,flags)<=hi)match=1;
    }
    if(!*p){(*pattern)++;return c=='[';}
    *pattern=p+1;
    return match!=negate;
}

/* Backtrack only to the last star in the current pathname component. */
int fnmatch(const char *pattern,const char *string,int flags)
{
    const char *s=string,*star=NULL,*retry=NULL;
    while(*s) {
        int slash=(flags&FNM_PATHNAME) && *s=='/';
        int dot=(flags&FNM_PERIOD) && *s=='.' &&
            (s==string || ((flags&FNM_PATHNAME) && s[-1]=='/'));
        if(*pattern=='*' && !dot) {
            while(*pattern=='*')pattern++;
            star=pattern;retry=s;
            continue;
        }
        int ok=0;
        if(*pattern=='?'){ok=!slash && !dot;pattern++;}
        else if(*pattern=='[')ok=!slash && !dot && bracket(&pattern,(unsigned char)*s,flags);
        else if(*pattern && *pattern!='*')ok=take(&pattern,flags)==fold((unsigned char)*s,flags);
        if(ok) {
            if(slash)star=NULL;
            s++;
        } else if(star && *retry && !((flags&FNM_PATHNAME) && *retry=='/')) {
            s=++retry;
            pattern=star;
        } else return FNM_NOMATCH;
    }
    while(*pattern=='*')pattern++;
    return *pattern?FNM_NOMATCH:0;
}
