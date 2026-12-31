#ifndef KILONS_ENCODING_H
#define KILONS_ENCODING_H
#include "common.h"
/* RFC 4648 base32/base64, with bounded streaming state. */
static int encoded_main(int argc,char **argv,const char *alphabet,unsigned bits,const char *name)
{
    int decode=0,c,failed=0;unsigned long width=76;
    while((c=getopt(argc,argv,"dw:"))!=-1) {
        if(c=='d')decode=1;
        else if(c=='w' && !number(optarg,10,&width)){}
        else {dprintf(2,"usage: %s [-d] [-w columns] [file]\n",name);return 2;}
    }
    if(argc-optind>1)return usage("base64/base32 [-d] [-w columns] [file]");
    const char *path=argv[optind];FILE *f=input_file(path);
    if(!f)return complain(path);
    unsigned acc=0,have=0,group=bits==6?4:8,used=0;
    unsigned long col=0;
    unsigned pad=0;int sawpad=0;
    if(!decode) {
        while((c=fgetc(f))!=EOF) {
            acc=(acc<<8)|(unsigned char)c;have+=8;
            while(have>=bits) {
                have-=bits;
                if(width && col==width){putchar('\n');col=0;}
                putchar(alphabet[(acc>>have)&((1u<<bits)-1)]);col++;used=(used+1)%group;
            }
        }
        if(have) {
            if(width && col==width){putchar('\n');col=0;}
            putchar(alphabet[(acc<<(bits-have))&((1u<<bits)-1)]);col++;used=(used+1)%group;
        }
        while(used%group) {
            if(width && col==width){putchar('\n');col=0;}
            putchar('=');col++;used=(used+1)%group;
        }
        if(col && width)putchar('\n');
    } else {
        while((c=fgetc(f))!=EOF) {
            if(isspace((unsigned char)c))continue;
            if(c=='='){
                if(++pad>group){failed=1;break;}
                sawpad=1;used=(used+1)%group;continue;
            }
            const char *p=strchr(alphabet,c);
            if(sawpad || !c || !p){failed=1;break;}
            acc=(acc<<bits)|(unsigned)(p-alphabet);have+=bits;used=(used+1)%group;
            if(have>=8) {have-=8;if(putchar((acc>>have)&255)==EOF){failed=1;break;}}
        }
        if(used%group || (have && (acc&((1u<<have)-1))))failed=1;
        unsigned rem=(used+group-pad%group)%group;
        if(bits==6) {if(rem==1 || pad!=(rem?4-rem:0))failed=1;}
        else {if(!(rem==0 || rem==2 || rem==4 || rem==5 || rem==7) ||
                 pad!=(rem?8-rem:0))failed=1;}
        if(failed)dprintf(2,"%s: invalid input\n",name);
    }
    failed|=finish_input(f,path);
    return failed|finish_output();
}
#endif
