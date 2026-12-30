#include "common.h"
#include <termios.h>
#include <sys/ioctl.h>

/* The boot console has a fixed physical size. PTYs can be resized. */
int main(int argc,char **argv) {
    struct winsize ws;
    struct termios t;
    if(argc==2 && !strcmp(argv[1],"size")) {
        if(tcgetwinsize(0,&ws)<0)return complain("stty");
        printf("%u %u\n",(unsigned)ws.ws_row,(unsigned)ws.ws_col);
        return finish_output();
    }
    if(tcgetattr(0,&t)<0)return complain("stty");
    if(argc==1 || (argc==2 && !strcmp(argv[1],"-a"))) {
        if(tcgetwinsize(0,&ws)<0)return complain("stty");
        printf("speed 38400 baud; rows %u; columns %u; pixels %ux%u;\n",
               ws.ws_row,ws.ws_col,ws.ws_xpixel,ws.ws_ypixel);
        printf("%s%s%s%s%s\n",t.c_lflag&ICANON?"":"-","icanon ",
               t.c_lflag&ECHO?"echo ":"-echo ",t.c_lflag&ISIG?"isig ":"-isig ",
               t.c_iflag&ICRNL?"icrnl":"-icrnl");
        return finish_output();
    }
    if(argc==2 && !strcmp(argv[1],"sane")) {
        t.c_iflag=ICRNL;t.c_oflag=0;t.c_cflag=CS8|CREAD;
        t.c_lflag=ISIG|ICANON|ECHO|ECHOE|ECHOK;
        t.c_cc[VINTR]=3;t.c_cc[VQUIT]=28;t.c_cc[VERASE]=8;
        t.c_cc[VKILL]=21;t.c_cc[VEOF]=4;t.c_cc[VMIN]=1;t.c_cc[VTIME]=0;
        if(tcsetattr(0,TCSANOW,&t)<0)return complain("stty");
        return 0;
    }
    if(argc==5 && !strcmp(argv[1],"rows") && !strcmp(argv[3],"cols")) {
        unsigned long rows,cols;
        if(number(argv[2],10,&rows)<0 || number(argv[4],10,&cols)<0 ||
           !rows || !cols || rows>65535 || cols>65535)return usage("stty rows N cols N");
        if(tcgetwinsize(0,&ws)<0)return complain("stty");
        ws.ws_row=(unsigned short)rows;ws.ws_col=(unsigned short)cols;
        if(tcsetwinsize(0,&ws)<0)return complain("stty");
        return 0;
    }
    return usage("stty [size|-a|sane|rows N cols N]");
}
