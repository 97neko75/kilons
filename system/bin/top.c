#include "admin.h"
#include <time.h>
#include <signal.h>
static volatile sig_atomic_t stop;
static void interrupt(int sig){(void)sig;stop=1;}
int main(int argc,char **argv)
{
    unsigned long delay=2,iterations=0;int c,batch=0;
    while((c=getopt(argc,argv,"bn:d:"))!=-1){
        if(c=='b')batch=1;
        else if(c=='n' && !number(optarg,10,&iterations) && iterations && iterations<=100000){}
        else if(c=='d' && !number(optarg,10,&delay) && delay && delay<=3600){}
        else return usage("top [-b] [-n count] [-d seconds]");
    }
    if(optind!=argc)return usage("top [-b] [-n count] [-d seconds]");
    signal(SIGINT,interrupt);signal(SIGTERM,interrupt);
    struct kilons_proc_info *previous=NULL;size_t oldn=0;
    for(unsigned long round=0;!stop && (!iterations || round<iterations);round++){
        struct kilons_proc_info *items=NULL;size_t n=0,cap=0;unsigned cursor=0;
        for(;;){
            struct kilons_proc_info p;long next=admin_call(KILONS_SYS_PROC_SNAPSHOT,cursor,(long)&p,0);
            if(next<0){free(items);free(previous);return complain("top");
        }
            if(!next)break;
        cursor=(unsigned)next;
            if(n==cap){
                size_t nextcap=cap?cap*2:32;
                if(nextcap<cap || nextcap>SIZE_MAX/sizeof *items){errno=ENOMEM;free(items);free(previous);return complain("top");
        }
                void *q=realloc(items,nextcap*sizeof *items);
                if(!q){free(items);free(previous);return complain("top");
        }items=q;cap=nextcap;
            }
            items[n++]=p;
        }
        if(!batch && isatty(1))fputs("\033[H\033[2J",stdout);
        printf("Tasks: %lu  refresh: %lu s\n",(unsigned long)n,delay);
        puts("  PID   UID STATE     CPU% COMMAND");
        for(size_t i=0;i<n;i++){
            unsigned long long delta=0;
            for(size_t j=0;j<oldn;j++)if(previous[j].pid==items[i].pid){
                unsigned long long now=items[i].user_ticks+items[i].system_ticks;
                unsigned long long old=previous[j].user_ticks+previous[j].system_ticks;
                if(now>=old)delta=now-old;
                break;
            }
            printf("%5u %5u %-7s %5llu %s\n",items[i].pid,items[i].uid,
                   items[i].state==2?"run":items[i].state==3?"blocked":items[i].state==4?"zombie":items[i].state==5?"stopped":"ready",
                   round?delta/delay:0,items[i].name);
        }
        if(finish_output()){free(items);free(previous);return 1;
        }
        free(previous);previous=items;oldn=n;
        if(iterations && round+1>=iterations)break;
        struct timespec ts={(time_t)delay,0};
        while(!stop && nanosleep(&ts,&ts)<0 && errno==EINTR){}
    }
    free(previous);return 0;
}
