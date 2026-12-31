#include "admin.h"
int main(int argc,char **argv)
{
    int c;unsigned filter=0;
    while((c=getopt(argc,argv,"aexp:"))!=-1){
        if(c=='p'){unsigned long n;if(number(optarg,10,&n)<0 || !n || n>INT_MAX)return usage("ps [-aex] [-p pid]");
        filter=(unsigned)n;}
        else if(c!='a' && c!='e' && c!='x')return usage("ps [-aex] [-p pid]");
    }
    if(optind!=argc)return usage("ps [-aex] [-p pid]");
    puts("  PID  PPID   UID STATE       TIME COMMAND");
    unsigned cursor=0;
    for(;;){
        struct kilons_proc_info p;long next=admin_call(KILONS_SYS_PROC_SNAPSHOT,cursor,(long)&p,0);
        if(next<0)return complain("ps");
        if(!next)break;
        cursor=(unsigned)next;
        if(filter && p.pid!=filter)continue;
        static const char *states[]={"free","ready","running","blocked","zombie","stopped"};
        unsigned long ticks=(unsigned long)(p.user_ticks+p.system_ticks);
        printf("%5u %5u %5u %-7s %5lu:%02lu %s\n",p.pid,p.ppid,p.uid,
               p.state<6?states[p.state]:"?",ticks/6000,(ticks/100)%60,p.name);
    }
    return finish_output();
}
