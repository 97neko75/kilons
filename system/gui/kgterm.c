/* Graphical command terminal. A persistent pksh reads commands through a
 * pipe; this is not a PTY and does not provide terminal job control. */
#include "app.h"
#include <sys/input_event.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define COLS 126
#define ROWS 45
#define LINE 512
#define PENDING 4096
static char cells[ROWS][COLS+1],edit[LINE],pending[PENDING];
static int row,col,used,cursor,queued;
static void newline(void) {
    if(row+1<ROWS)row++;
    else {memmove(cells,cells+1,(ROWS-1)*sizeof cells[0]);memset(cells[ROWS-1],0,sizeof cells[0]);}
    col=0;
}
static void output(unsigned char ch) {
    if(ch=='\n'){newline();return;}
    if(ch=='\r'){col=0;return;}
    if(ch=='\b'){if(col)cells[row][--col]=0;return;}
    if(ch=='\t'){do {output(' ');}while(col%4);return;}
    if(ch<32 || ch>126)return;
    if(col>=COLS)newline();
    cells[row][col++]=(char)ch;cells[row][col]=0;
}
static void submit(void) {
    if(queued+used+1>PENDING)return;
    output('$');output(' ');
    for(int i=0;i<used;i++)output((unsigned char)edit[i]);
    output('\n');
    memcpy(pending+queued,edit,(size_t)used);queued+=used;pending[queued++]='\n';
    used=cursor=0;edit[0]=0;
}
static void key(struct kg_keys *state,int code,int down) {
    int ch=kg_key_char(state,code,down);
    if(!down)return;
    if(code==KINPUT_KEY_LEFT && cursor)cursor--;
    else if(code==KINPUT_KEY_RIGHT && cursor<used)cursor++;
    else if(code==KINPUT_KEY_HOME)cursor=0;
    else if(code==KINPUT_KEY_END)cursor=used;
    else if(code==KINPUT_KEY_DELETE && cursor<used) {
        memmove(edit+cursor,edit+cursor+1,(size_t)(used-cursor));used--;
    } else if(ch=='\n')submit();
    else if(ch=='\b' && cursor) {
        memmove(edit+cursor-1,edit+cursor,(size_t)(used-cursor+1));cursor--;used--;
    } else if(ch>=32 && ch<=126 && used<LINE-1) {
        memmove(edit+cursor+1,edit+cursor,(size_t)(used-cursor+1));
        edit[cursor++]=(char)ch;used++;
    } else if(ch==21){used=cursor=0;edit[0]=0;}
    else if(ch==3){used=cursor=0;edit[0]=0;output('^');output('C');output('\n');}
}
static void draw(struct kg_surface s) {
    struct kg_rect all={0,0,s.width,s.height};
    kg_fill(s,all,0xff17212b);
    kg_fill(s,(struct kg_rect){0,0,s.width,30},0xff28668b);
    kg_text(s,12,7,"pksh terminal",0xffffffff,all);
    int lines=(s.height-66)/16,cols=(s.width-16)/8;
    if(lines>ROWS)lines=ROWS;
    if(cols>COLS)cols=COLS;
    if(lines<1 || cols<4)return;
    int first=row-lines+1;if(first<0)first=0;
    for(int i=first;i<=row && i-first<lines;i++)
        kg_text(s,8,34+(i-first)*16,cells[i],0xffdce9ed,all);
    int y=s.height-24;
    kg_fill(s,(struct kg_rect){0,y-4,s.width,24},0xff263847);
    kg_text(s,8,y,"$ ",0xff8ae3a6,all);
    int avail=cols-2,start=cursor>=avail?cursor-avail+1:0;
    kg_text(s,24,y,edit+start,0xffffffff,(struct kg_rect){24,y,avail*8,16});
    int x=24+(cursor-start)*8;
    kg_fill(s,(struct kg_rect){x,y+14,8,2},0xff8ae3a6);
}
int main(int argc,char **argv) {
    struct kg_surface s={0};struct kg_client client;int in[2],out[2],child=-1;
    struct kg_keys state={0};
    if(kg_app_size(&s,672,432)<0)return 1;
    if(kg_client_open(&client,"Terminal",s.width,s.height)<0){free(s.pixels);return 1;}
    if(pipe(in)<0)goto fail;
    if(pipe(out)<0){close(in[0]);close(in[1]);goto fail;}
    child=fork();
    if(child==0) {
        close(in[1]);close(out[0]);
        if(dup2(in[0],0)<0 || dup2(out[1],1)<0 || dup2(out[1],2)<0)_exit(127);
        close(in[0]);close(out[1]);
        if(argc>2 && !strcmp(argv[1],"--"))execvp(argv[2],argv+2);
        else {char *args[]={"sh","-s",NULL};execv("/bin/sh",args);}
        _exit(127);
    }
    close(in[0]);close(out[1]);
    if(child<0){close(in[1]);close(out[0]);goto fail;}
    if(fcntl(in[1],F_SETFL,O_NONBLOCK)<0 || fcntl(out[0],F_SETFL,O_NONBLOCK)<0)goto stop;
    /* An exited shell must not terminate the terminal on a pipe write. */
    (void)signal(SIGPIPE,SIG_IGN);
    output('K');output('i');output('l');output('o');output('n');output('s');output('\n');
    int dirty=1;
    for(;;) {
        if(dirty) {
            draw(s);
            if(kg_client_present(&client,s,(struct kg_rect){0,0,s.width,s.height})<0)break;
            dirty=0;
        }
        struct pollfd fds[]={{client.fd,POLLIN,0},{out[0],POLLIN,0},
                             {in[1],queued?POLLOUT:0,0}};
        int n=poll(fds,3,-1);
        if(n<0 && errno==EINTR)continue;
        if(n<0 || (fds[0].revents&(POLLERR|POLLHUP|POLLNVAL)))break;
        if(fds[0].revents&POLLIN) {
            struct kg_message m;int rc;
            while((rc=kg_client_event(&client,&m))>0) {
                if(m.type==KG_EVENT_CLOSE)goto stop;
                if(m.type==KG_EVENT_CONFIGURE && kg_app_size(&s,m.c,m.d)==0)dirty=1;
                if(m.type==KG_EVENT_FOCUS && !m.a)memset(state.down,0,sizeof state.down);
                if(m.type==KG_EVENT_KEY){key(&state,m.a,m.b);dirty=1;}
            }
            if(rc<0)break;
        }
        if(fds[1].revents&(POLLIN|POLLHUP)) {
            char buf[512];ssize_t r=read(out[0],buf,sizeof buf);
            if(r>0){for(ssize_t i=0;i<r;i++)output((unsigned char)buf[i]);dirty=1;}
            else if(r==0)break;
            else if(errno!=EAGAIN && errno!=EINTR)break;
        }
        if(fds[2].revents&(POLLERR|POLLHUP|POLLNVAL))break;
        if(queued && (fds[2].revents&POLLOUT)) {
            ssize_t r=write(in[1],pending,(size_t)queued);
            if(r>0){memmove(pending,pending+r,(size_t)(queued-r));queued-=(int)r;}
            else if(r<0 && errno!=EAGAIN && errno!=EINTR)break;
        }
    }
stop:
    close(in[1]);close(out[0]);
    if(child>0 && waitpid(child,NULL,WNOHANG)==0){(void)kill(child,SIGTERM);(void)waitpid(child,NULL,0);}
fail:
    kg_client_close(&client);free(s.pixels);return child<0?1:0;
}
