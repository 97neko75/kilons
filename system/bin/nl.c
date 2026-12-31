#include "common.h"
int main(int argc,char **argv)
{
    unsigned long start=1,inc=1,width=6;int all=0,c,failed=0;
    const char *sep="\t",*fmt="rn";
    while((c=getopt(argc,argv,"b:n:s:v:i:w:"))!=-1) {
        if(c=='b' && (!strcmp(optarg,"a") || !strcmp(optarg,"t")))all=*optarg=='a';
        else if(c=='v' && !number(optarg,10,&start)){}
        else if(c=='i' && !number(optarg,10,&inc) && inc){}
        else if(c=='w' && !number(optarg,10,&width) && width<=100){}
        else if(c=='s')sep=optarg;
        else if(c=='n' && (!strcmp(optarg,"ln") || !strcmp(optarg,"rn") || !strcmp(optarg,"rz")))fmt=optarg;
        else return usage("nl [-b a|t] [-v start] [-i increment] [-w width] [-s separator] [file ...]");
    }
    unsigned long value=start;int i=optind;
    do {
        const char *path=argv[i];FILE *f=input_file(path);
        if(!f){failed=complain(path);continue;}
        char *line=NULL;size_t cap=0;ssize_t n;
        while((n=getline(&line,&cap,f))>=0) {
            if(all || (n && line[0]!='\n')) {
                if(!strcmp(fmt,"ln"))printf("%-*lu%s",(int)width,value,sep);
                else printf(!strcmp(fmt,"rz")?"%0*lu%s":"%*lu%s",(int)width,value,sep);
                if(value>ULONG_MAX-inc){dprintf(2,"nl: number overflow\n");failed=1;break;}
                value+=inc;
            } else printf("%*s%s",(int)width,"",sep);
            if(fwrite(line,1,(size_t)n,stdout)!=(size_t)n){failed=1;break;}
        }
        free(line);failed|=finish_input(f,path);
    }while(++i<argc);
    return failed|finish_output();
}
