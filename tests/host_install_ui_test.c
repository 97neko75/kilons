/* Exercise the actual installer UI on a host terminal without opening disks. */
#define main installer_program_main
#include "../system/bin/kilons-install.c"
#undef main
#include <assert.h>
int main(int argc,char **argv) {
    if(argc>1 && !strcmp(argv[1],"confirm")) {
        printf("confirmed=%d\n",confirm_install());
        return 0;
    }
    if(argc>1 && !strcmp(argv[1],"warning")) {
        struct block_identity id={.table=BLOCK_TABLE_GPT};
        warn_existing("/dev/disk0",&id,0);
        return 0;
    }
    if(argc>1) {
        char line[32];
        if(!menu_line(line,sizeof line,3))return 1;
        printf("selection=%s\n",line);
        return 0;
    }
    assert(parse_number("1",3)==1 && parse_number("3",3)==3);
    assert(parse_number("0",3)<0 && parse_number("4",3)<0);
    assert(parse_number("1x",3)<0 && parse_number("999999999999999",3)<0);
    assert(!strcmp(table_name(BLOCK_TABLE_GPT),"GPT"));
    assert(!strcmp(reason(KI_VERIFY),"read-back verification failed"));
    FILE *disk=tmpfile();
    assert(disk);
    int fd=fileno(disk);
    assert(ftruncate(fd,4096*512)==0);
    assert(blank_edges(fd,4096)==1);
    unsigned char byte=1;
    assert(pwrite(fd,&byte,1,4095*512)==1);
    assert(blank_edges(fd,4096)==0);
    byte=0;assert(pwrite(fd,&byte,1,4095*512)==1);
    byte=1;assert(pwrite(fd,&byte,1,512)==1);
    assert(blank_edges(fd,4096)==0);
    assert(blank_edges(fd,100)<0);
    fclose(disk);
    return 0;
}
