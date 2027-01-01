/* Guest regression for the exclusive input event device. */
#include <sys/input_event.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <unistd.h>
#include <errno.h>

int main(void) {
    int fd=open("/dev/input/event0",O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if(fd<0){perror("inputcheck: open");return 1;}
    puts("inputcheck: READY");
    fflush(stdout);
    unsigned seen=0;
    /* Bound the number of idle polls even when no device is connected. */
    for(unsigned idle=0;idle<200 && seen!=15;) {
        struct pollfd p={fd,POLLIN,0};
        int rc=poll(&p,1,100);
        if(rc<0 && errno==EINTR)continue;
        if(rc<0 || (p.revents&(POLLERR|POLLHUP|POLLNVAL)))break;
        if(!rc){idle++;continue;}
        struct kilons_input_event events[16];
        ssize_t n=read(fd,events,sizeof events);
        if(n<0 && (errno==EAGAIN || errno==EINTR))continue;
        if(n<=0 || (size_t)n%sizeof events[0])break;
        for(size_t i=0;i<(size_t)n/sizeof events[0];i++) {
            struct kilons_input_event *e=&events[i];
            if(e->type==EV_KEY && e->code==30 && e->value==1)seen|=1;
            if(e->type==EV_REL && e->code==REL_X && e->value)seen|=2;
            if(e->type==EV_REL && e->code==REL_Y && e->value)seen|=4;
            if(e->type==EV_KEY && e->code==BTN_LEFT && e->value==1)seen|=8;
        }
    }
    close(fd);
    if(seen!=15){fprintf(stderr,"inputcheck: FAIL events=%u\n",seen);return 1;}
    puts("inputcheck: PASS");return 0;
}
