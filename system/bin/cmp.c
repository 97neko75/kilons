#include "common.h"
int main(int argc,char **argv)
{
    int mode=0,c;
    const char *spec="cmp [-l | -s] file1 file2";
    while((c=getopt(argc,argv,"ls"))!=-1) {
        if(c=='?' || (mode && mode!=c))return usage(spec);
        mode=c;
    }
    if(argc-optind!=2)return usage(spec);
    char *first=argv[optind],*second=argv[optind+1];
    FILE *a=input_file(first);
    if(!a){if(mode!='s')perror(first);return 2;}
    FILE *b=input_file(second);
    if(!b){if(mode!='s')perror(second);return 2;}
    int different=0;
    unsigned long position=1,line=1;
    if(a!=b)for(;;position++) {
        int x=fgetc(a),y=fgetc(b);
        if(ferror(a) || ferror(b)){if(mode!='s')perror("cmp");different=2;break;}
        if(x!=y) {
            different=1;
            if(mode=='s')break;
            if(x==EOF || y==EOF) {
                dprintf(2,"cmp: EOF on %s\n",x==EOF?first:second);
                break;
            }
            if(mode=='l')printf("%lu %03o %03o\n",position,(unsigned)x,(unsigned)y);
            else {printf("%s %s differ: char %lu, line %lu\n",first,second,position,line);break;}
        }
        if(x==EOF)break;
        if(x=='\n')line++;
    }
    if(a!=stdin && fclose(a))different=2;
    if(b!=stdin && fclose(b))different=2;
    return finish_output()?2:different;
}
