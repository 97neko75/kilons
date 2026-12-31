#include "common.h"
static int putchar_fd(unsigned char c){return send_bytes(1,&c,1);}
static int escaped(const char **p)
{
    unsigned char c=(unsigned char)*(*p)++;
    switch(c){
    case 0:(*p)--;return '\\';
    case 'a':return 7;case 'b':return 8;case 'c':return -1;case 'e':case 'E':return 27;
    case 'f':return 12;case 'n':return 10;case 'r':return 13;case 't':return 9;case 'v':return 11;
    case '\\':return '\\';
    case '0':{
        int v=0;for(int i=0;i<3 && **p>='0' && **p<='7';i++)v=v*8+(*(*p)++-'0');
        return v&255;
    }
    case 'x':{
        int v=0,n=0;
        while(n<2 && isxdigit((unsigned char)**p)){
            int x=(unsigned char)*(*p)++;v=v*16+(isdigit(x)?x-'0':tolower(x)-'a'+10);n++;
        }
        if(n)return v;
    }
    }
    --*p;return '\\';
}
int main(int argc,char **argv)
{
    int i=1,nl=1,esc=0;
    for(;i<argc && argv[i][0]=='-' && argv[i][1];i++){
        const char *p=argv[i]+1;while(*p && strchr("neE",*p))p++;
        if(*p)break;
        for(p=argv[i]+1;*p;p++)if(*p=='n')nl=0;else esc=*p=='e';
    }
    for(int j=i;j<argc;j++){
        if(j>i && putchar_fd(' ')<0)return 1;
        const char *p=argv[j];
        while(*p){
            int c=(unsigned char)*p++;
            if(c=='\\' && esc)c=escaped(&p);
            if(c<0)return 0;
            if(putchar_fd((unsigned char)c)<0)return 1;
        }
    }
    return nl && putchar_fd('\n')<0;
}
