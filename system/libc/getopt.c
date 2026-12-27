#include <stdio.h>
#include <string.h>
#include <unistd.h>

char *optarg;
int opterr=1,optind=1,optopt;
static int previous;
static size_t position;

int getopt(int argc,char *const argv[],const char *options)
{
    if(optind<1){optind=1;position=0;}
    if(previous!=optind)position=0;
    optarg=NULL;
    if(optind>=argc || !argv[optind])return -1;
    const char *arg=argv[optind];
    if(!position) {
        if(arg[0]!='-' || !arg[1])return -1;
        if(!strcmp(arg,"--")){optind++;return -1;}
        position=1;
    }
    previous=optind;
    optopt=(unsigned char)arg[position++];
    const char *match=strchr(options,optopt);
    if(!arg[position]){optind++;position=0;}
    if(!match || optopt==':') {
        if(opterr && options[0]!=':')dprintf(2,"%s: unknown option -%c\n",argv[0],optopt);
        return '?';
    }
    if(match[1]==':') {
        if(position) {
            optarg=argv[optind++]+position;
            position=0;
        } else if(optind<argc)optarg=argv[optind++];
        else {
            if(*options==':')return ':';
            if(opterr)dprintf(2,"%s: -%c requires a value\n",argv[0],optopt);
            return '?';
        }
    }
    return optopt;
}
