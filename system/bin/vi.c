#include "common.h"
#include <termios.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <signal.h>

/* A small, line-oriented modal editor. Text is stored as UTF-8 bytes. */
#define FILE_LIMIT (8u*1024u*1024u)
#define LINE_LIMIT 262144u
#define COMMAND_LIMIT 512
struct line {char *s;size_t n,cap;};
struct buffer {struct line *v;size_t n,cap,bytes;int newline;};
struct position {size_t row,col;};
static struct buffer buf,other;
static struct position cur,previous;
static size_t top,left;
static int modified,other_modified,have_other,numbers,mode,quit;
static char filename[PATH_MAX],message[256],cmd[COMMAND_LIMIT],pattern[COMMAND_LIMIT];
static size_t cmdlen;
static int search_direction=1;
static struct termios saved;
static volatile sig_atomic_t interrupted;
static void on_signal(int sig){interrupted=sig;}
static void msg(const char *s){snprintf(message,sizeof message,"%s",s);}
static void clear_buffer(struct buffer *b)
{
    for(size_t i=0;i<b->n;i++)free(b->v[i].s);
    free(b->v);memset(b,0,sizeof *b);
}
static int reserve_line(struct line *l,size_t n)
{
    if(n==SIZE_MAX){errno=ENOMEM;return -1;}
    if(n+1<=l->cap)return 0;
    size_t cap=l->cap?l->cap:32;
    while(cap<n+1){if(cap>FILE_LIMIT){cap=n+1;break;}cap*=2;}
    char *p=realloc(l->s,cap);if(!p)return -1;l->s=p;l->cap=cap;return 0;
}
static int add_line(struct buffer *b,size_t at,const char *s,size_t n)
{
    if(at>b->n || b->n>=LINE_LIMIT || n>FILE_LIMIT-b->bytes){errno=ENOMEM;return -1;}
    struct line l={0};
    if(reserve_line(&l,n)<0)return -1;
    if(n)memcpy(l.s,s,n);
    l.s[n]=0;l.n=n;
    if(b->n==b->cap) {
        size_t cap=b->cap?b->cap*2:16;
        if(cap>LINE_LIMIT)cap=LINE_LIMIT;
        struct line *v=realloc(b->v,cap*sizeof *v);
        if(!v){free(l.s);return -1;}b->v=v;b->cap=cap;
    }
    memmove(b->v+at+1,b->v+at,(b->n-at)*sizeof *b->v);
    b->v[at]=l;b->n++;b->bytes+=n;return 0;
}
static int copy_buffer(struct buffer *to,const struct buffer *from)
{
    struct buffer tmp={0};tmp.newline=from->newline;
    for(size_t i=0;i<from->n;i++)if(add_line(&tmp,tmp.n,from->v[i].s,from->v[i].n)<0) {
        clear_buffer(&tmp);return -1;
    }
    clear_buffer(to);*to=tmp;return 0;
}
static int snapshot(void)
{
    if(copy_buffer(&other,&buf)<0){msg("Out of memory");return -1;}
    previous=cur;other_modified=modified;have_other=1;return 0;
}
static void changed(void){modified=1;buf.newline=1;}
static size_t next_char(const char *s,size_t n,size_t col)
{
    if(col>=n)return n;
    col++;
    while(col<n && ((unsigned char)s[col]&0xc0)==0x80)col++;
    return col;
}
static size_t prev_char(const char *s,size_t col)
{
    if(!col)return 0;
    col--;
    while(col && ((unsigned char)s[col]&0xc0)==0x80)col--;
    return col;
}
static void clamp(void)
{
    if(cur.row>=buf.n)cur.row=buf.n?buf.n-1:0;
    if(!buf.n){cur.col=0;return;}
    struct line *l=&buf.v[cur.row];
    if(cur.col>l->n)cur.col=l->n;
    if(!mode && cur.col==l->n && l->n)cur.col=prev_char(l->s,cur.col);
}
static int load_file(const char *path)
{
    struct buffer fresh={0};char *line=NULL;size_t cap=0;ssize_t n;
    FILE *f=path && *path?fopen(path,"r"):NULL;
    if(!f && path && *path && errno!=ENOENT){snprintf(message,sizeof message,"Cannot open: %s",path);return -1;}
    if(f) {
        while((n=getline(&line,&cap,f))>=0) {
            if((size_t)n>FILE_LIMIT || memchr(line,0,(size_t)n)) {
                msg("Binary file or file too large");goto fail;
            }
            fresh.newline=n>0 && line[n-1]=='\n';
            if(fresh.newline)n--;
            if(add_line(&fresh,fresh.n,line,(size_t)n)<0){msg("File too large or out of memory");goto fail;}
        }
        if(ferror(f) || (!feof(f))){msg("Read error");goto fail;}
        fclose(f);f=NULL;
    }
    free(line);
    if(!fresh.n && add_line(&fresh,0,"",0)<0){clear_buffer(&fresh);msg("Out of memory");return -1;}
    clear_buffer(&buf);buf=fresh;clear_buffer(&other);have_other=0;
    cur=(struct position){0};top=left=0;modified=0;
    snprintf(filename,sizeof filename,"%s",path?path:"");
    snprintf(message,sizeof message,"%.240s",filename[0]?filename:"[No Name]");
    return 0;
fail:
    free(line);if(f)fclose(f);clear_buffer(&fresh);return -1;
}
static int save_file(const char *path)
{
    if(!path || !*path){msg("No file name");return -1;}
    if(strlen(path)>=sizeof filename){msg("File name too long");return -1;}
    /* Stage in the same directory. Resolve symlinks so the link itself is
       preserved when the replacement is renamed over its target. */
    char target[PATH_MAX],temporary[PATH_MAX];
    struct stat entry,original,staged;
    int exists=lstat(path,&entry)==0;
    if(!exists && errno!=ENOENT){msg("Cannot inspect file");return -1;}
    unsigned permissions;
    if(exists) {
        if(stat(path,&original)<0 || !S_ISREG(original.st_mode)) {
            msg("Target is not a regular file");return -1;
        }
        if(original.st_nlink>1){msg("Cannot safely replace a hard-linked file");return -1;}
        if(access(path,W_OK)<0){msg("File is not writable");return -1;}
        if(!realpath(path,target)){msg("Cannot resolve target");return -1;}
        permissions=(unsigned)original.st_mode&07777;
    } else {
        snprintf(target,sizeof target,"%s",path);
        unsigned mask=umask(0);umask(mask);permissions=0666u&~mask;
    }
    const char *slash=strrchr(target,'/');
    size_t dir=slash?(size_t)(slash-target)+1:0;
    if(dir+sizeof ".vi-XXXXXX">sizeof temporary){msg("File name too long");return -1;}
    memcpy(temporary,target,dir);
    memcpy(temporary+dir,".vi-XXXXXX",sizeof ".vi-XXXXXX");
    int fd=mkstemp(temporary);
    if(fd<0){msg("Cannot create temporary file");return -1;}
    int err=0;
    if(exists) {
        if(fstat(fd,&staged)<0)err=1;
        else if((staged.st_uid!=original.st_uid || staged.st_gid!=original.st_gid) &&
                fchown(fd,original.st_uid,original.st_gid)<0)err=1;
    }
    for(size_t i=0;i<buf.n && !err;i++) {
        struct line *l=&buf.v[i];
        if(send_bytes(fd,l->s,l->n)<0)err=1;
        if((i+1<buf.n || buf.newline) && send_bytes(fd,"\n",1)<0)err=1;
    }
    if(!err && fchmod(fd,permissions)<0)err=1;
    if(!err && fsync(fd)<0)err=1;
    if(close(fd)<0)err=1;
    if(!err && rename(temporary,target)<0)err=1;
    if(err){unlink(temporary);msg("Write failed; original file preserved");return -1;}
    if(path!=filename)memmove(filename,path,strlen(path)+1);
    modified=0;snprintf(message,sizeof message,"\"%.200s\" %lu lines written",filename,(unsigned long)buf.n);
    return 0;
}
static int insert_bytes(const char *s,size_t n)
{
    struct line *l=&buf.v[cur.row];
    if(n>FILE_LIMIT-buf.bytes || reserve_line(l,l->n+n)<0){msg("Buffer full");return -1;}
    memmove(l->s+cur.col+n,l->s+cur.col,l->n-cur.col+1);
    memcpy(l->s+cur.col,s,n);l->n+=n;buf.bytes+=n;cur.col+=n;changed();return 0;
}
static void erase_range(size_t start,size_t end)
{
    struct line *l=&buf.v[cur.row];
    if(end>l->n)end=l->n;
    if(start>=end)return;
    memmove(l->s+start,l->s+end,l->n-end+1);
    l->n-=end-start;buf.bytes-=end-start;cur.col=start;changed();
}
static int split_line(void)
{
    struct line *l=&buf.v[cur.row];
    size_t n=l->n-cur.col;
    /* Move bytes after the cursor into a new line without counting them twice. */
    char *tail=malloc(n+1);
    if(!tail){msg("Out of memory");return -1;}
    memcpy(tail,l->s+cur.col,n);tail[n]=0;
    l->n=cur.col;l->s[l->n]=0;buf.bytes-=n;
    if(add_line(&buf,cur.row+1,tail,n)<0) {
        memcpy(l->s+cur.col,tail,n+1);l->n+=n;buf.bytes+=n;free(tail);msg("Buffer full");return -1;
    }
    free(tail);cur.row++;cur.col=0;changed();return 0;
}
static void join_previous(void)
{
    if(!cur.row)return;
    struct line *a=&buf.v[cur.row-1],*b=&buf.v[cur.row];
    if(reserve_line(a,a->n+b->n)<0){msg("Out of memory");return;}
    size_t col=a->n;memcpy(a->s+a->n,b->s,b->n+1);a->n+=b->n;
    free(b->s);memmove(b,b+1,(buf.n-cur.row-1)*sizeof *b);
    buf.n--;cur.row--;cur.col=col;changed();
}
static size_t word_forward(size_t col)
{
    struct line *l=&buf.v[cur.row];
    while(col<l->n && !isspace((unsigned char)l->s[col]))col=next_char(l->s,l->n,col);
    while(col<l->n && isspace((unsigned char)l->s[col]))col++;
    return col;
}
static size_t word_back(size_t col)
{
    struct line *l=&buf.v[cur.row];
    while(col && isspace((unsigned char)l->s[prev_char(l->s,col)]))col=prev_char(l->s,col);
    while(col && !isspace((unsigned char)l->s[prev_char(l->s,col)]))col=prev_char(l->s,col);
    return col;
}
static int find_pattern(int direction)
{
    if(!pattern[0]){msg("No previous search");return 0;}
    size_t row=cur.row,col=cur.col,plen=strlen(pattern);
    for(size_t step=0;step<=buf.n;step++) {
        struct line *l=&buf.v[row];
        if(direction>0) {
            size_t start=step?0:next_char(l->s,l->n,col);
            char *p=start<=l->n?strstr(l->s+start,pattern):NULL;
            if(p && (step<buf.n || (size_t)(p-l->s)<=col)) {
                cur.row=row;cur.col=(size_t)(p-l->s);return 1;
            }
        } else {
            size_t limit=step?l->n:col;
            for(size_t i=limit;i>0;) {
                i=prev_char(l->s,i);
                if(i+plen<=l->n && !memcmp(l->s+i,pattern,plen) &&
                   (step<buf.n || i>=col)){cur.row=row;cur.col=i;return 1;}
            }
        }
        row=direction>0?(row+1)%buf.n:(row?row-1:buf.n-1);
    }
    msg("Pattern not found");return 0;
}
static size_t display_col(const struct line *l,size_t col)
{
    size_t n=0;
    for(size_t i=0;i<col && i<l->n;i++) {
        unsigned char c=(unsigned char)l->s[i];
        if(c=='\t')n+=8-n%8;
        else if((c&0xc0)!=0x80)n++;
    }
    return n;
}
static void render_line(const struct line *l,size_t start,size_t width)
{
    size_t col=0,written=0;
    for(size_t i=0;i<l->n && written<width;i++) {
        unsigned char c=(unsigned char)l->s[i];
        if(c=='\t') {
            size_t spaces=8-col%8;
            while(spaces--){if(col>=start && written<width){putchar(' ');written++;}col++;}
        } else if((c&0xc0)==0x80) {
            if(col>start && written)putchar(c);
        } else {
            if(col>=start){putchar(c<32 || c==127?'?':c);written++;}
            col++;
        }
    }
}
static void redraw(void)
{
    struct winsize ws={0};unsigned rows=24,cols=80;
    if(ioctl(0,TIOCGWINSZ,&ws)==0){if(ws.ws_row>=3)rows=ws.ws_row;if(ws.ws_col>=8)cols=ws.ws_col;}
    if(rows>200)rows=200;
    if(cols>500)cols=500;
    size_t body=rows-1;
    clamp();
    if(cur.row<top)top=cur.row;
    if(cur.row>=top+body)top=cur.row-body+1;
    size_t visual=display_col(&buf.v[cur.row],cur.col);
    size_t margin=numbers?7:0;
    if(visual<left)left=visual;
    if(visual>=left+cols-margin)left=visual-(cols-margin)+1;
    for(size_t r=0;r<body;r++) {
        printf("\033[%lu;1H\033[2K",(unsigned long)(r+1));
        if(top+r<buf.n) {
            if(numbers)printf("%5lu  ",(unsigned long)(top+r+1));
            render_line(&buf.v[top+r],left,cols-margin);
        } else putchar('~');
    }
    printf("\033[%u;1H\033[2K",rows);
    if(mode==2) {
        putchar(cmd[0]);fwrite(cmd+1,1,cmdlen?cmdlen-1:0,stdout);
        printf("\033[%u;%luH",rows,(unsigned long)(cmdlen<cols?cmdlen+1:cols));
    } else {
        if(mode==1)fputs("-- INSERT --",stdout);
        else if(message[0])fwrite(message,1,strlen(message)<cols?strlen(message):cols,stdout);
        else printf("%s%s  %lu/%lu",filename[0]?filename:"[No Name]",modified?" [+]":"",
                    (unsigned long)(cur.row+1),(unsigned long)buf.n);
        printf("\033[%lu;%luH",(unsigned long)(cur.row-top+1),(unsigned long)(visual-left+margin+1));
    }
    fflush(stdout);
}
static int read_byte(int timeout)
{
    struct pollfd p={0,POLLIN,0};
    for(;;) {
        int r=poll(&p,1,timeout);
        if(r<0 && errno==EINTR && !interrupted)continue;
        if(r<=0)return r==0?-2:-1;
        unsigned char c;ssize_t n=read(0,&c,1);
        if(n==1)return c;
        if(n<0 && (errno==EINTR || errno==EAGAIN) && !interrupted)continue;
        return -1;
    }
}
enum {KEY_ESC=256,KEY_UP,KEY_DOWN,KEY_LEFT,KEY_RIGHT,KEY_HOME,KEY_END,KEY_DEL};
static int key(void)
{
    static int queued=-1;
    int c=queued>=0?queued:read_byte(200);queued=-1;
    if(c!=27)return c;
    int next=read_byte(35);
    if(next!='[' && next!='O'){if(next>=0)queued=next;return KEY_ESC;}
    int n=read_byte(35);
    if(n=='A')return KEY_UP;
    if(n=='B')return KEY_DOWN;
    if(n=='C')return KEY_RIGHT;
    if(n=='D')return KEY_LEFT;
    if(n=='H')return KEY_HOME;
    if(n=='F')return KEY_END;
    if(n>='0' && n<='9') {
        int value=n-'0',t;
        while((t=read_byte(35))>='0' && t<='9')if(value<100)value=value*10+t-'0';
        if(t=='~'){if(value==3)return KEY_DEL;if(value==1 || value==7)return KEY_HOME;
            if(value==4 || value==8)return KEY_END;}
    }
    return 0;
}
static void command(void)
{
    cmd[cmdlen]=0;char prefix=cmd[0],*s=cmd+1;
    mode=0;
    if(prefix=='/' || prefix=='?') {
        if(*s)snprintf(pattern,sizeof pattern,"%s",s);
        search_direction=prefix=='/'?1:-1;find_pattern(search_direction);return;
    }
    while(*s==' ')s++;
    char *arg=s;
    while(*arg && *arg!=' ')arg++;
    if(*arg){*arg++=0;while(*arg==' ')arg++;}else arg=NULL;
    if(!strcmp(s,"q") || !strcmp(s,"quit")) {
        if(modified)msg("No write since last change (use :q!)");else quit=1;
    } else if(!strcmp(s,"q!") || !strcmp(s,"quit!"))quit=1;
    else if(!strcmp(s,"w") || !strcmp(s,"write") || !strcmp(s,"wq") || !strcmp(s,"x")) {
        int exit_after=!strcmp(s,"wq") || !strcmp(s,"x");
        if(!save_file(arg && *arg?arg:filename) && exit_after)quit=1;
    } else if(!strcmp(s,"e") || !strcmp(s,"edit") || !strcmp(s,"e!")) {
        if(modified && strcmp(s,"e!"))msg("No write since last change (use :e!)");
        else {char path[PATH_MAX];snprintf(path,sizeof path,"%s",arg && *arg?arg:filename);load_file(path);}
    } else if(!strcmp(s,"help") || !strcmp(s,"h"))
        msg("i insert  dd delete  u undo  / search  :wq save and quit  :q! discard");
    else if(!strcmp(s,"set") && arg && (!strcmp(arg,"number") || !strcmp(arg,"nu")))numbers=1;
    else if(!strcmp(s,"set") && arg && (!strcmp(arg,"nonumber") || !strcmp(arg,"nonu")))numbers=0;
    else if(isdigit((unsigned char)*s)) {
        unsigned long n;
        if(!number(s,10,&n) && n && n<=buf.n){cur.row=n-1;cur.col=0;}
        else msg("Invalid line number");
    } else if(!*s){} else msg("Unknown command");
}
struct yank {char *s;size_t n;int whole;};
static struct yank y;
static void yank_text(const char *s,size_t n,int whole)
{
    char *p=malloc(n+1);
    if(!p){msg("Out of memory");return;}
    memcpy(p,s,n);p[n]=0;free(y.s);y=(struct yank){p,n,whole};
}
static void delete_line(void)
{
    struct line *l=&buf.v[cur.row];yank_text(l->s,l->n,1);
    if(buf.n==1){buf.bytes-=l->n;l->n=0;l->s[0]=0;cur.col=0;}
    else {
        buf.bytes-=l->n;free(l->s);
        memmove(l,l+1,(buf.n-cur.row-1)*sizeof *l);buf.n--;
        if(cur.row==buf.n)cur.row--;
        cur.col=0;
    }
    changed();
}
static void paste(int before)
{
    if(!y.s){msg("Nothing to put");return;}
    if(y.whole) {
        size_t at=cur.row+(before?0:1);
        if(add_line(&buf,at,y.s,y.n)<0){msg("Buffer full");return;}
        cur.row=at;cur.col=0;changed();
    } else {
        struct line *l=&buf.v[cur.row];
        if(!before)cur.col=next_char(l->s,l->n,cur.col);
        insert_bytes(y.s,y.n);if(cur.col)cur.col=prev_char(l->s,cur.col);
    }
}
int main(int argc,char **argv)
{
    if(argc==2 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {
        puts("usage: vi [file]\n"
             "Normal mode: h j k l move, 0 $ line edges, i a o insert,\n"
             "dd delete line, yy copy line, p put, u undo, / ? search, n N repeat.\n"
             "Commands: :w :q :q! :wq :x :e :e! :set number :help");
        return finish_output();
    }
    if(argc>2)return usage("vi [file]");
    if(!isatty(0) || !isatty(1)){dprintf(2,"vi: terminal required\n");return 1;}
    if(argc==2 && strlen(argv[1])>=sizeof filename)return usage("vi [file]");
    if(load_file(argc==2?argv[1]:"")<0){dprintf(2,"vi: %s\n",message);return 1;}
    if(tcgetattr(0,&saved)<0){clear_buffer(&buf);return complain("vi");}
    struct termios raw=saved;
    raw.c_lflag&=~(tcflag_t)(ICANON|ECHO|ECHONL);
    raw.c_cc[VMIN]=1;raw.c_cc[VTIME]=0;
    if(tcsetattr(0,TCSANOW,&raw)<0){clear_buffer(&buf);return complain("vi");}
    signal(SIGINT,on_signal);signal(SIGTERM,on_signal);signal(SIGHUP,on_signal);
    unsigned count=0;int pending=0;
    redraw();
    while(!quit && !interrupted) {
        int c=key();if(c==-2)continue;if(c<0)break;
        message[0]=0;
        struct line *l=&buf.v[cur.row];
        if(mode==2) {
            if(c==KEY_ESC){mode=0;cmdlen=0;}
            else if(c=='\r' || c=='\n'){command();cmdlen=0;}
            else if(c==8 || c==127){if(cmdlen>1)cmdlen--;}
            else if(c>=32 && c<256 && cmdlen+1<sizeof cmd)cmd[cmdlen++]=(char)c;
            redraw();continue;
        }
        if(c==KEY_UP || (!mode && c=='k')){if(cur.row)cur.row--;clamp();}
        else if(c==KEY_DOWN || (!mode && c=='j')){if(cur.row+1<buf.n)cur.row++;clamp();}
        else if(c==KEY_LEFT || (!mode && c=='h'))cur.col=prev_char(l->s,cur.col);
        else if(c==KEY_RIGHT || (!mode && c=='l')){cur.col=next_char(l->s,l->n,cur.col);clamp();}
        else if(c==KEY_HOME || (!mode && (c=='0' || c=='^')))cur.col=0;
        else if(c==KEY_END || (!mode && c=='$')){cur.col=l->n;clamp();}
        else if(mode==1) {
            if(c==KEY_ESC){mode=0;if(cur.col)cur.col=prev_char(l->s,cur.col);clamp();}
            else if(c=='\r' || c=='\n')split_line();
            else if(c==8 || c==127) {
                if(cur.col){size_t p=prev_char(l->s,cur.col);erase_range(p,cur.col);}
                else join_previous();
            } else if(c==KEY_DEL && cur.col<l->n)erase_range(cur.col,next_char(l->s,l->n,cur.col));
            else if(c>=32 && c<256){char byte=(char)c;insert_bytes(&byte,1);}
            else if(c=='\t'){char tab='\t';insert_bytes(&tab,1);}
        } else if(c>='1' && c<='9') {if(count<10000)count=count*10+(unsigned)(c-'0');}
        else {
            unsigned repeat=count?count:1;count=0;
            if(pending) {
                int op=pending;pending=0;
                if(op=='g' && c=='g'){cur=(struct position){0,0};}
                else if((op=='d'||op=='y'||op=='c') && c==op) {
                    if(op!='y' && snapshot()<0)continue;
                    if(op=='y')yank_text(l->s,l->n,1);
                    else {while(repeat-- && cur.row<buf.n)delete_line();if(op=='c')mode=1;}
                } else if((op=='d'||op=='c'||op=='y') && (c=='w' || c=='$')) {
                    size_t end=c=='$'?l->n:word_forward(cur.col);
                    yank_text(l->s+cur.col,end-cur.col,0);
                    if(op!='y' && snapshot()==0){erase_range(cur.col,end);if(op=='c')mode=1;}
                } else if(op=='Z' && c=='Z'){if(!modified || !save_file(filename))quit=1;}
                else if(op=='Z' && c=='Q'){msg("Use :q! to discard changes");}
            } else if(c==':' || c=='/' || c=='?') {mode=2;cmd[0]=(char)c;cmdlen=1;}
            else if(c=='g' || c=='d' || c=='y' || c=='c' || c=='Z')pending=c;
            else if(c=='G'){cur.row=repeat==1?buf.n-1:(repeat<=buf.n?repeat-1:buf.n-1);cur.col=0;}
            else if(c=='w' || c=='b') {
                while(repeat--) {
                    if(c=='w' && cur.col>=l->n && cur.row+1<buf.n){cur.row++;cur.col=0;l=&buf.v[cur.row];}
                    else if(c=='b' && !cur.col && cur.row){cur.row--;l=&buf.v[cur.row];cur.col=l->n;}
                    else cur.col=c=='w'?word_forward(cur.col):word_back(cur.col);
                }
                clamp();
            } else if(c=='n' || c=='N')find_pattern(c=='n'?search_direction:-search_direction);
            else if(c=='u' || c==18) {
                if(!have_other)msg("Nothing to undo");
                else {
                    struct buffer tmp=buf;buf=other;other=tmp;
                    struct position p=cur;cur=previous;previous=p;
                    int m=modified;modified=other_modified;other_modified=m;clamp();
                }
            } else if(c=='i' || c=='a' || c=='I' || c=='A' || c=='o' || c=='O') {
                if(snapshot()<0)continue;
                if(c=='a')cur.col=next_char(l->s,l->n,cur.col);
                else if(c=='I')cur.col=0;
                else if(c=='A')cur.col=l->n;
                else if(c=='o' || c=='O') {
                    size_t at=cur.row+(c=='o'?1:0);
                    if(add_line(&buf,at,"",0)<0){msg("Buffer full");continue;}
                    cur.row=at;cur.col=0;changed();
                }
                mode=1;
            } else if(c=='x' || c=='X' || c=='D' || c=='C') {
                if(snapshot()<0)continue;
                size_t start=cur.col,end=cur.col;
                if(c=='X')for(unsigned k=0;k<repeat;k++)start=prev_char(l->s,start);
                else if(c=='D' || c=='C')end=l->n;
                else for(unsigned k=0;k<repeat;k++)end=next_char(l->s,l->n,end);
                yank_text(l->s+start,end-start,0);erase_range(start,end);
                if(c=='C')mode=1;else clamp();
            } else if(c=='p' || c=='P') {if(!snapshot())paste(c=='P');}
            else if(c=='\r' || c=='\n') {if(cur.row+1<buf.n)cur.row++;cur.col=0;}
            else if(c==KEY_ESC)pending=0;
        }
        redraw();
    }
    tcsetattr(0,TCSANOW,&saved);
    struct winsize final_size={0};unsigned last_row=24;
    if(ioctl(0,TIOCGWINSZ,&final_size)==0 && final_size.ws_row>=3)
        last_row=final_size.ws_row>200?200:final_size.ws_row;
    printf("\033[0m\033[%u;1H\033[2K",last_row);fflush(stdout);
    clear_buffer(&buf);clear_buffer(&other);free(y.s);
    return interrupted?1:0;
}
