/* A small service for testing actual bus activation and queued calls. */
#include "../system/kde/service.h"
#include <signal.h>
#include <stdio.h>
#include <unistd.h>
static struct kw_buf output;
static unsigned char input[KW_MAX];
int main(void) {
    signal(SIGPIPE,SIG_IGN);
    int fd=kw_connect();
    if(fd<0 || kw_bus_method(fd,"Hello","",NULL,NULL,NULL)<0 ||
       kw_bus_request_name(fd,"org.kilons.Activated")<0)return 1;
    struct kw_message m;
    while(kw_receive(fd,input,sizeof input,&m)==0) {
        if(m.type!=1 || !*m.sender)continue;
        kw_start(&output,2,kw_serial());kw_field_u32(&output,5,m.serial);
        kw_field(&output,6,'s',m.sender);kw_field(&output,8,'g',"s");
        size_t body=kw_header_end(&output);kw_string(&output,"activated",0);
        if(kw_finish(&output,body)<0 || kw_send(fd,&output)<0)break;
    }
    close(fd);return 0;
}
