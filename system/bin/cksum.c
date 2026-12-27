#include "common.h"

static uint32_t update(uint32_t crc,unsigned char byte)
{
    crc^=(uint32_t)byte<<24;
    for(int bit=0;bit<8;bit++)crc=(crc<<1)^((crc>>31)?0x04c11db7U:0U);
    return crc;
}

int main(int argc,char **argv)
{
    int failed=0;
    if(getopt(argc,argv,"")!=-1)return usage("cksum [file ...]");
    int i=optind;
    do {
        const char *name=argv[i];
        FILE *f=input_file(name);
        if(!f){failed=complain(name);continue;}
        uint32_t crc=0;
        unsigned long length=0;
        unsigned char buf[4096];
        size_t n;
        while((n=fread(buf,1,sizeof buf,f))) {
            length+=n;
            for(size_t j=0;j<n;j++)crc=update(crc,buf[j]);
        }
        if(finish_input(f,name)){failed=1;continue;}
        for(unsigned long rest=length;rest;rest>>=8)crc=update(crc,rest&255);
        printf("%u %lu%s%s\n",~crc,length,name?" ":"",name?name:"");
    } while(++i<argc);
    return failed|finish_output();
}
