#include "common.h"
#include <limits.h>
static int integer(const char *s,long *v)
{
    char *end;errno=0;*v=strtol(s,&end,10);
    return !errno && end!=s && !*end;
}
int main(int argc,char **argv)
{
    int equal=0,at=1;const char *separator="\n";
    while(at<argc && argv[at][0]=='-' && argv[at][1] &&
          !isdigit((unsigned char)argv[at][1])) {
        const char *option=argv[at++]+1;
        if(!strcmp(option,"-"))break;
        while(*option) {
            if(*option=='w'){equal=1;option++;}
            else if(*option=='s') {
                option++;
                if(*option)separator=option;
                else if(at<argc)separator=argv[at++];
                else return usage("seq [-w] [-s separator] [first [step]] last");
                break;
            } else return usage("seq [-w] [-s separator] [first [step]] last");
        }
    }
    int n=argc-at;long first=1,step=1,last;
    if(n<1 || n>3 || !integer(argv[argc-1],&last) ||
       (n>=2 && !integer(argv[at],&first)) ||
       (n==3 && !integer(argv[at+1],&step)) || !step)
        return usage("seq [-w] [-s separator] [first [step]] last");
    int width=0;
    if(equal) {
        char a[32],b[32];int x=snprintf(a,sizeof a,"%ld",first),y=snprintf(b,sizeof b,"%ld",last);
        width=x>y?x:y;
    }
    int emitted=0;
    for(long v=first;step>0?v<=last:v>=last;) {
        if(emitted && fputs(separator,stdout)<0)return 1;
        if(printf("%0*ld",width,v)<0)return 1;
        emitted=1;
        if((step>0 && v>LONG_MAX-step) || (step<0 && v<LONG_MIN-step))break;
        v+=step;
    }
    if(emitted && putchar('\n')==EOF)return 1;
    return finish_output();
}
