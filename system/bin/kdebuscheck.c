/* Test the native session bus's automatic service activation in kilons. */
#include "../kde/service.h"
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static struct kw_buf out;
static unsigned char input[KW_MAX];
int main(void) {
    char root[96],dir[128],services[160],file[200],socket_path[108],address[128],missing[96];
    int fd=-1,child=-1,rc=1;
    snprintf(root,sizeof root,"/tmp/kdebuscheck-%d",getpid());
    snprintf(dir,sizeof dir,"%s/dbus-1",root);
    snprintf(services,sizeof services,"%s/services",dir);
    snprintf(file,sizeof file,"%s/org.kilons.Activated.service",services);
    snprintf(socket_path,sizeof socket_path,"%s/bus",root);
    snprintf(address,sizeof address,"unix:path=%s",socket_path);
    snprintf(missing,sizeof missing,"%s/none",root);
    if(mkdir(root,0700)<0)return 1;
    if(mkdir(dir,0700)<0 || mkdir(services,0700)<0)goto done;
    FILE *f=fopen(file,"w");if(!f)goto done;
    int written=fputs("[D-BUS Service]\nName=org.kilons.Activated\nExec=/bin/kdeactivated\n",f);
    if(fclose(f)<0 || written<0)goto done;
    if(setenv("XDG_DATA_HOME",root,1)<0 || setenv("XDG_DATA_DIRS",missing,1)<0 ||
       setenv("DBUS_SESSION_BUS_ADDRESS",address,1)<0)goto done;
    signal(SIGPIPE,SIG_IGN);
    child=fork();
    if(!child){char *args[]={"/bin/kbus",socket_path,NULL};execv(args[0],args);_exit(127);}
    if(child<0)goto done;
    for(int i=0;i<200;i++) {
        fd=kw_connect();if(fd>=0)break;
        struct timespec delay={0,10000000};nanosleep(&delay,NULL);
    }
    if(fd<0 || kw_bus_method(fd,"Hello","",NULL,NULL,NULL)<0)goto done;
    uint32_t seq=kw_serial();
    kw_start(&out,1,seq);kw_field(&out,1,'o',"/test");
    kw_field(&out,2,'s',"org.kilons.Example");kw_field(&out,3,'s',"Ping");
    kw_field(&out,6,'s',"org.kilons.Activated");
    size_t body=kw_header_end(&out);
    if(kw_finish(&out,body)<0 || kw_send(fd,&out)<0)goto done;
    for(int i=0;i<128;i++) {
        struct pollfd p={fd,POLLIN,0};
        if(poll(&p,1,12000)<=0 || !(p.revents&POLLIN))goto done;
        struct kw_message m;
        if(kw_receive(fd,input,sizeof input,&m)<0)goto done;
        if(m.reply!=seq)continue;
        char result[32];
        if(m.type==2 && kw_read_string(&m.body,result,sizeof result,0)==0 &&
           !strcmp(result,"activated"))rc=0;
        break;
    }
done:
    if(fd>=0)close(fd);
    if(child>0){kill(child,SIGTERM);while(waitpid(child,NULL,0)<0 && errno==EINTR){}}
    unlink(socket_path);unlink(file);rmdir(services);rmdir(dir);rmdir(root);
    puts(rc?"kdebuscheck: FAIL":"kdebuscheck: native service activation PASS");
    return rc;
}
