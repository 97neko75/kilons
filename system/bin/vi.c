#include "common.h"
#include <termios.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <signal.h>
#include <regex.h>
#include <limits.h>

/* A small vi for the kilons console and POSIX terminals. Lines contain bytes;
 * cursor positions always point to the start of a UTF-8 sequence. */
#define FILE_LIMIT (8u * 1024u * 1024u)
#define LINE_LIMIT 262144u
#define HISTORY_LIMIT 32
#define HISTORY_BYTES (32u * 1024u * 1024u)
#define SCREEN_ROWS 200
#define SCREEN_COLS 500
#define CMD_LIMIT 1024
#define REPEAT_LIMIT 9999
#define KEY_LIMIT 4096

struct line { char *s; size_t n, cap; };
struct buffer { struct line *v; size_t n, cap, bytes; int newline; };
struct position { size_t row, col; };
struct state { struct buffer b; struct position pos; uint64_t revision; };
struct history { struct state v[HISTORY_LIMIT]; size_t n, bytes; };
struct register_data { char *s; size_t n; int linewise; };
static struct buffer buf;
static struct position cur;
static struct position marks[26];
static unsigned char mark_set[26];
static struct history undo, redo;
static struct state transaction;
static int in_transaction, touched;
static uint64_t revision, saved_revision, next_revision, mutations;
static struct register_data reg;
static size_t top, left, goal;
static int mode, quit, failed, number_on, relative_on, autoindent, expandtab;
static int ignorecase, wrapscan=1, readonly, tabstop=8, shiftwidth=4;
static char filename[PATH_MAX], message[256], command_line[CMD_LIMIT], pattern[CMD_LIMIT];
static struct stat file_stamp;
static int have_stamp;
static size_t command_len;
static int search_direction=1;
static char **files;
static int file_count, file_index;
static struct termios saved_termios;
static int terminal_active;
static volatile sig_atomic_t stop_signal, resize_signal, suspend_signal, continue_signal, interrupt_signal;

static void message_set(const char *s) { snprintf(message,sizeof message,"%s",s); }
static int error_message(const char *prefix) {
    snprintf(message,sizeof message,"%.100s: %.140s",prefix,strerror(errno)); return -1;
}
static size_t next_char(const char *s,size_t n,size_t p) {
    if(p>=n)return n;
    p++; while(p<n && ((unsigned char)s[p]&0xc0)==0x80)p++;
    return p;
}
static size_t prev_char(const char *s,size_t p) {
    if(!p)return 0;
    p--; while(p && ((unsigned char)s[p]&0xc0)==0x80)p--;
    return p;
}
static void buffer_free(struct buffer *b) {
    for(size_t i=0;i<b->n;i++)free(b->v[i].s);
    free(b->v); memset(b,0,sizeof *b);
}
static int line_reserve(struct line *l,size_t n) {
    if(n>FILE_LIMIT){errno=ENOMEM;return -1;}
    if(n+1<=l->cap)return 0;
    size_t cap=l->cap?l->cap:32;
    while(cap<n+1)cap*=2;
    char *p=realloc(l->s,cap);
    if(!p)return -1;
    l->s=p;l->cap=cap;return 0;
}
static int line_add(struct buffer *b,size_t at,const char *s,size_t n) {
    if(at>b->n || b->n>=LINE_LIMIT || n>FILE_LIMIT-b->bytes){errno=ENOMEM;return -1;}
    struct line l={0};
    if(line_reserve(&l,n)<0)return -1;
    if(n)memcpy(l.s,s,n);
    l.s[n]=0;l.n=n;
    if(b->n==b->cap){
        size_t cap=b->cap?b->cap*2:16;
        if(cap>LINE_LIMIT)cap=LINE_LIMIT;
        struct line *v=realloc(b->v,cap*sizeof *v);
        if(!v){free(l.s);return -1;}
        b->v=v;b->cap=cap;
    }
    memmove(b->v+at+1,b->v+at,(b->n-at)*sizeof *b->v);
    b->v[at]=l;b->n++;b->bytes+=n;return 0;
}
static int buffer_clone(struct buffer *out,const struct buffer *src) {
    struct buffer tmp={0};tmp.newline=src->newline;
    for(size_t i=0;i<src->n;i++)
        if(line_add(&tmp,tmp.n,src->v[i].s,src->v[i].n)<0){buffer_free(&tmp);return -1;}
    *out=tmp;return 0;
}
static void state_free(struct state *s) {buffer_free(&s->b);memset(s,0,sizeof *s);}
static size_t state_size(const struct state *s) {
    return s->b.bytes+s->b.cap*sizeof(struct line)+s->b.n*32;
}
static void history_clear(struct history *h) {
    for(size_t i=0;i<h->n;i++)state_free(&h->v[i]);
    h->n=h->bytes=0;
}
static void history_drop(struct history *h) {
    if(!h->n)return;
    h->bytes-=state_size(&h->v[0]);state_free(&h->v[0]);
    memmove(h->v,h->v+1,(h->n-1)*sizeof h->v[0]);h->n--;
}
static void history_push(struct history *h,struct state *s) {
    size_t size=state_size(s);
    while(h->n && (h->n==HISTORY_LIMIT || size>HISTORY_BYTES-h->bytes))history_drop(h);
    if(size>HISTORY_BYTES){state_free(s);return;}
    h->v[h->n++]=*s;h->bytes+=size;memset(s,0,sizeof *s);
}
static int transaction_begin(void) {
    if(in_transaction)return 0;
    memset(&transaction,0,sizeof transaction);
    if(buffer_clone(&transaction.b,&buf)<0){message_set("Out of memory");return -1;}
    transaction.pos=cur;transaction.revision=revision;
    in_transaction=1;touched=0;return 0;
}
static void touch(void) {
    touched=1;mutations++;
}
static void transaction_end(void) {
    if(!in_transaction)return;
    if(touched){
        history_push(&undo,&transaction);history_clear(&redo);
        revision=++next_revision;
    } else state_free(&transaction);
    in_transaction=touched=0;
}
static void history_move(struct history *from,struct history *to,const char *empty) {
    transaction_end();
    if(!from->n){message_set(empty);return;}
    struct state current={buf,cur,revision};
    struct state target=from->v[--from->n];
    from->bytes-=state_size(&target);
    history_push(to,&current);
    buf=target.b;cur=target.pos;revision=target.revision;
    top=left=0;
}
static void clamp(void) {
    if(cur.row>=buf.n)cur.row=buf.n-1;
    struct line *l=&buf.v[cur.row];
    if(cur.col>l->n)cur.col=l->n;
    while(cur.col && cur.col<l->n && ((unsigned char)l->s[cur.col]&0xc0)==0x80)cur.col--;
    if(!mode && cur.col==l->n && l->n)cur.col=prev_char(l->s,cur.col);
}
static int insert_bytes(const char *s,size_t n) {
    struct line *l=&buf.v[cur.row];
    if(n>FILE_LIMIT-buf.bytes || line_reserve(l,l->n+n)<0){message_set("Buffer full");return -1;}
    memmove(l->s+cur.col+n,l->s+cur.col,l->n-cur.col+1);
    memcpy(l->s+cur.col,s,n);l->n+=n;buf.bytes+=n;cur.col+=n;touch();return 0;
}
static void erase_bytes(size_t a,size_t b) {
    struct line *l=&buf.v[cur.row];
    if(b>l->n)b=l->n;
    if(a>=b)return;
    memmove(l->s+a,l->s+b,l->n-b+1);
    l->n-=b-a;buf.bytes-=b-a;cur.col=a;touch();
}
static int split_line(void) {
    struct line *l=&buf.v[cur.row];
    size_t n=l->n-cur.col;
    /* Move the suffix without counting it twice against the buffer limit. */
    char *tail=malloc(n+1);
    if(!tail){message_set("Out of memory");return -1;}
    memcpy(tail,l->s+cur.col,n);tail[n]=0;
    l->n=cur.col;l->s[l->n]=0;buf.bytes-=n;
    if(line_add(&buf,cur.row+1,tail,n)<0){
        memcpy(l->s+cur.col,tail,n+1);l->n+=n;buf.bytes+=n;
        free(tail);message_set("Buffer full");return -1;
    }
    free(tail);cur.row++;cur.col=0;touch();return 0;
}
static int join_next(size_t row,int space) {
    if(row+1>=buf.n)return 0;
    struct line *a=&buf.v[row],*b=&buf.v[row+1];
    size_t skip=0;
    if(space)while(skip<b->n && (b->s[skip]==' ' || b->s[skip]=='\t'))skip++;
    size_t sep=space && a->n && skip<b->n && a->s[a->n-1]!=' ';
    if(sep && buf.bytes>=FILE_LIMIT){message_set("Buffer full");return -1;}
    if(line_reserve(a,a->n+sep+b->n-skip)<0){message_set("Out of memory");return -1;}
    size_t col=a->n;
    if(sep)a->s[a->n++]=' ';
    memcpy(a->s+a->n,b->s+skip,b->n-skip+1);a->n+=b->n-skip;
    buf.bytes+=sep;buf.bytes-=skip;free(b->s);
    memmove(b,b+1,(buf.n-row-2)*sizeof *b);buf.n--;
    cur.row=row;cur.col=col;touch();return 1;
}
static int register_lines(size_t a,size_t b) {
    size_t n=0;
    for(size_t i=a;i<=b;i++)n+=buf.v[i].n+1;
    char *p=malloc(n+1);
    if(!p){message_set("Out of memory");return -1;}
    size_t at=0;
    for(size_t i=a;i<=b;i++){memcpy(p+at,buf.v[i].s,buf.v[i].n);at+=buf.v[i].n;p[at++]='\n';}
    p[at]=0;free(reg.s);reg=(struct register_data){p,n,1};return 0;
}
static void remove_lines(size_t a,size_t b) {
    size_t count=b-a+1;
    if(count==buf.n){
        for(size_t i=0;i<buf.n;i++){buf.bytes-=buf.v[i].n;free(buf.v[i].s);}
        /* Reuse the vector and one empty allocation. */
        buf.n=1;buf.v[0]=(struct line){0};
        if(line_reserve(&buf.v[0],0)<0){failed=1;quit=1;return;}
        buf.v[0].s[0]=0;cur=(struct position){0,0};
    } else {
        for(size_t i=a;i<=b;i++){buf.bytes-=buf.v[i].n;free(buf.v[i].s);}
        memmove(buf.v+a,buf.v+b+1,(buf.n-b-1)*sizeof *buf.v);buf.n-=count;
        cur.row=a<buf.n?a:buf.n-1;cur.col=0;
    }
    touch();
}
/* File I/O keeps the original newline state and rejects NUL-containing files. */
static int buffer_read(const char *path,struct buffer *out,struct stat *info) {
    FILE *f=fopen(path,"rb");
    if(!f)return error_message(path);
    struct stat st;
    if(fstat(fileno(f),&st)<0 || !S_ISREG(st.st_mode)){
        fclose(f);errno=EINVAL;return error_message("Not a regular file");
    }
    if(st.st_size<0 || (uintmax_t)st.st_size>FILE_LIMIT){fclose(f);message_set("File too large");return -1;}
    struct buffer b={0};struct line line={0};size_t total=0;int ch,rc=-1;
    while((ch=fgetc(f))!=EOF){
        if(++total>FILE_LIMIT || ch==0){message_set("Binary file or file too large");goto done;}
        if(ch=='\n'){
            if(line_add(&b,b.n,line.s,line.n)<0)goto memory;
            line.n=0;b.newline=1;
        } else {
            if(line_reserve(&line,line.n+1)<0)goto memory;
            line.s[line.n++]=(char)ch;b.newline=0;
        }
    }
    if(ferror(f)){error_message("Read");goto done;}
    if(line.n && line_add(&b,b.n,line.s,line.n)<0)goto memory;
    if(!b.n && line_add(&b,0,"",0)<0)goto memory;
    if(!total)b.newline=0;
    if(info)*info=st;
    *out=b;memset(&b,0,sizeof b);rc=0;goto done;
memory:
    message_set("Out of memory");
done:
    free(line.s);buffer_free(&b);fclose(f);return rc;
}
static int open_file(const char *path,int force) {
    if(strlen(path)>=sizeof filename){message_set("File name too long");return -1;}
    struct buffer b={0};struct stat st;int exists=0;
    if(*path && stat(path,&st)<0 && errno==ENOENT){
        if(line_add(&b,0,"",0)<0){message_set("Out of memory");return -1;}
        b.newline=1;
    } else if(*path) {
        if(buffer_read(path,&b,&st)<0)return -1;
        exists=1;
    } else {
        if(line_add(&b,0,"",0)<0){message_set("Out of memory");return -1;}
        b.newline=1;
    }
    (void)force;
    transaction_end();buffer_free(&buf);buf=b;
    history_clear(&undo);history_clear(&redo);
    memset(mark_set,0,sizeof mark_set);
    cur=(struct position){0,0};top=left=goal=0;
    revision=saved_revision=++next_revision;
    have_stamp=exists;
    if(exists)file_stamp=st;
    memmove(filename,path,strlen(path)+1);
    snprintf(message,sizeof message,"\"%.200s\"%s %lu lines",*filename?filename:"[No Name]",
             *filename && access(filename,F_OK)<0?" [New]":"",(unsigned long)buf.n);
    return 0;
}
static int modified(void) {return revision!=saved_revision || touched;}
static int same_stamp(const struct stat *a,const struct stat *b) {
    return a->st_dev==b->st_dev && a->st_ino==b->st_ino &&
        a->st_size==b->st_size && a->st_mtim.tv_sec==b->st_mtim.tv_sec &&
        a->st_mtim.tv_nsec==b->st_mtim.tv_nsec &&
        a->st_ctim.tv_sec==b->st_ctim.tv_sec && a->st_ctim.tv_nsec==b->st_ctim.tv_nsec;
}
static int write_range(int fd,size_t a,size_t b,int whole) {
    for(size_t i=a;i<=b;i++){
        struct line *l=&buf.v[i];
        if(send_bytes(fd,l->s,l->n)<0)return -1;
        if(i<b || !whole || buf.newline)if(send_bytes(fd,"\n",1)<0)return -1;
    }
    return 0;
}
static int save_file(const char *path,int force,size_t a,size_t b,int whole,int rename_file) {
    if(!path || !*path){message_set("No file name");return -1;}
    if(strlen(path)>=sizeof filename){message_set("File name too long");return -1;}
    if(readonly && !force){message_set("Read-only mode (use :w!)");return -1;}
    char target[PATH_MAX],temp[PATH_MAX];struct stat entry,original,stage;
    int exists=lstat(path,&entry)==0;
    if(!exists && errno!=ENOENT)return error_message("Inspect");
    int current=!strcmp(path,filename) && *filename;
    unsigned permissions;
    if(exists){
        if(stat(path,&original)<0 || !S_ISREG(original.st_mode)){message_set("Target is not a regular file");return -1;}
        if(!force && ((!current) || !have_stamp || !same_stamp(&file_stamp,&original))){
            message_set(current?"File changed on disk (use :w!)":"File exists (use :w!)");return -1;
        }
        if(original.st_nlink>1){message_set("Cannot safely replace a hard-linked file");return -1;}
        if(!force && access(path,W_OK)<0)return error_message("File is not writable");
        if(!realpath(path,target))return error_message("Resolve");
        permissions=(unsigned)original.st_mode&07777;
    } else {
        if(current && have_stamp && !force){message_set("File removed on disk (use :w!)");return -1;}
        snprintf(target,sizeof target,"%s",path);
        unsigned mask=umask(0);umask(mask);permissions=0666u&~mask;
    }
    const char *slash=strrchr(target,'/');size_t dir=slash?(size_t)(slash-target)+1:0;
    if(dir+sizeof ".vi-XXXXXX">sizeof temp){message_set("File name too long");return -1;}
    memcpy(temp,target,dir);memcpy(temp+dir,".vi-XXXXXX",sizeof ".vi-XXXXXX");
    int fd=mkstemp(temp);
    if(fd<0)return error_message("Create temporary file");
    int err=0,errnum=0;
    if(exists && (fstat(fd,&stage)<0 ||
       ((stage.st_uid!=original.st_uid || stage.st_gid!=original.st_gid) &&
        fchown(fd,original.st_uid,original.st_gid)<0)))err=1;
    if(!err && write_range(fd,a,b,whole)<0)err=1;
    if(!err && fchmod(fd,permissions)<0)err=1;
    if(!err && fsync(fd)<0)err=1;
    if(err)errnum=errno;
    if(close(fd)<0 && !err){err=1;errnum=errno;}
    if(!err){
        struct stat now;
        int present=stat(target,&now)==0;
        if((exists && (!present || !same_stamp(&original,&now))) ||
           (!exists && (present || errno!=ENOENT))){
            unlink(temp);message_set("Target changed while saving");return -1;
        }
    }
    if(!err && rename(temp,target)<0){err=1;errnum=errno;}
    if(err){unlink(temp);errno=errnum;return error_message("Write failed");}
    if(rename_file && path!=filename)memmove(filename,path,strlen(path)+1);
    if(rename_file && stat(path,&file_stamp)==0)have_stamp=1;
    if(whole && rename_file){transaction_end();saved_revision=revision;}
    snprintf(message,sizeof message,"\"%.180s\" %lu lines written",path,(unsigned long)(b-a+1));
    return 0;
}
static size_t first_nonblank(size_t row) {
    struct line *l=&buf.v[row];size_t p=0;
    while(p<l->n && (l->s[p]==' ' || l->s[p]=='\t'))p++;
    return p;
}
static int word_class(unsigned char c,int big) {
    if(isspace(c))return 0;
    return big || c>=128 || isalnum(c) || c=='_' ? 1:2;
}
static int pos_equal(struct position a,struct position b) {return a.row==b.row && a.col==b.col;}
static int pos_less(struct position a,struct position b) {return a.row<b.row || (a.row==b.row && a.col<b.col);}
static int step_forward(struct position *p) {
    struct line *l=&buf.v[p->row];
    if(p->col<l->n){p->col=next_char(l->s,l->n,p->col);return 1;}
    if(p->row+1<buf.n){p->row++;p->col=0;return 1;}
    return 0;
}
static int step_back(struct position *p) {
    if(p->col){p->col=prev_char(buf.v[p->row].s,p->col);return 1;}
    if(p->row){p->row--;p->col=buf.v[p->row].n;return 1;}
    return 0;
}
static int class_at(struct position p,int big) {
    struct line *l=&buf.v[p.row];
    return p.col<l->n?word_class((unsigned char)l->s[p.col],big):0;
}
static struct position word_move(struct position p,int key) {
    int big=isupper(key),k=tolower(key),cl=class_at(p,big);
    if(k=='w'){
        if(cl)while(class_at(p,big)==cl && step_forward(&p)){}
        while(!class_at(p,big) && step_forward(&p)){}
    } else if(k=='b'){
        if(!step_back(&p))return p;
        while(!class_at(p,big)){struct position q=p;if(!step_back(&q))return p;p=q;}
        cl=class_at(p,big);
        while(1){struct position q=p;if(!step_back(&q) || class_at(q,big)!=cl)break;p=q;}
    } else {
        struct position q=p;
        if(!step_forward(&q))return p;
        while(!class_at(q,big)){struct position t=q;if(!step_forward(&t))return p;q=t;}
        p=q;cl=class_at(p,big);
        while(1){q=p;if(!step_forward(&q) || class_at(q,big)!=cl)break;p=q;}
    }
    return p;
}
/* Display columns account for tabs and common wide Unicode characters. */
static int utf_width(const char *s,size_t n,size_t p) {
    unsigned char c=(unsigned char)s[p];uint32_t u;size_t len;
    if(c<128)return c<32 || c==127?1:1;
    if((c&0xe0)==0xc0){u=c&31;len=2;}
    else if((c&0xf0)==0xe0){u=c&15;len=3;}
    else if((c&0xf8)==0xf0){u=c&7;len=4;}
    else return 1;
    if(len>n-p)return 1;
    for(size_t i=1;i<len;i++){
        unsigned char t=(unsigned char)s[p+i];if((t&0xc0)!=0x80)return 1;
        u=(u<<6)|(t&63);
    }
    if((u>=0x300 && u<=0x36f) || (u>=0xfe00 && u<=0xfe0f))return 0;
    if((u>=0x1100 && u<=0x115f) || (u>=0x2e80 && u<=0xa4cf) ||
       (u>=0xac00 && u<=0xd7a3) || (u>=0xf900 && u<=0xfaff) ||
       (u>=0xfe10 && u<=0xfe6f) || (u>=0xff01 && u<=0xff60) ||
       (u>=0x1f300 && u<=0x1faff) || (u>=0x20000 && u<=0x3fffd))return 2;
    return 1;
}
static size_t visual_col(const struct line *l,size_t col) {
    size_t v=0;
    for(size_t p=0;p<col && p<l->n;p=next_char(l->s,l->n,p))
        v+=l->s[p]=='\t'?(size_t)tabstop-v%(size_t)tabstop:(size_t)utf_width(l->s,l->n,p);
    return v;
}
static size_t byte_at_visual(const struct line *l,size_t v) {
    size_t col=0,p=0;
    while(p<l->n){
        size_t w=l->s[p]=='\t'?(size_t)tabstop-col%(size_t)tabstop:(size_t)utf_width(l->s,l->n,p);
        if(col+w>v)break;
        col+=w;p=next_char(l->s,l->n,p);
    }
    return p;
}
/* POSIX basic regular expressions. Search at most once around the buffer. */
static int search_find(int direction,int repeat) {
    if(!pattern[0]){message_set("No previous search");return 0;}
    regex_t re;int rc=regcomp(&re,pattern,ignorecase?REG_ICASE:0);
    if(rc){regerror(rc,&re,message,sizeof message);return 0;}
    struct position start=cur,found=cur;int ok=0;
    for(size_t step=0;step<buf.n+(wrapscan?1u:0u);step++){
        if(!wrapscan && ((direction>0 && step>=buf.n-start.row) || (direction<0 && step>start.row)))break;
        size_t row=direction>0?(start.row+step)%buf.n:(start.row+buf.n-(step%buf.n))%buf.n;
        struct line *l=&buf.v[row];size_t offset=0,limit=l->n;int have=0;
        if(step==0 && direction>0)offset=next_char(l->s,l->n,start.col);
        if(step==buf.n && direction>0)limit=start.col;
        if(step==buf.n && direction<0)offset=start.col;
        while(offset<=l->n && offset<=limit){
            regmatch_t m;
            if(regexec(&re,l->s+offset,1,&m,offset?REG_NOTBOL:0))break;
            size_t a=offset+(size_t)m.rm_so, end=offset+(size_t)m.rm_eo;
            if(a>limit)break;
            if(direction>0){
                if(step==buf.n && a>=start.col)break;
                found=(struct position){row,a};have=1;break;
            }
            if((step!=0 || a<start.col) && (step!=buf.n || a>=start.col)){
                found=(struct position){row,a};have=1;
            }
            if(end>l->n || a==l->n)break;
            offset=next_char(l->s,l->n,a);
        }
        if(have){cur=found;ok=1;break;}
    }
    regfree(&re);
    if(!ok)snprintf(message,sizeof message,"Pattern not found: %.200s",pattern);
    else if(repeat && ((direction>0 && pos_less(cur,start)) || (direction<0 && pos_less(start,cur))))
        message_set("Search wrapped");
    return ok;
}
static int set_pattern(const char *s,int direction) {
    if(*s){
        if(strlen(s)>=sizeof pattern){message_set("Pattern too long");return 0;}
        snprintf(pattern,sizeof pattern,"%s",s);
    }
    search_direction=direction;return search_find(direction,1);
}
static int bracket_match(struct position *p) {
    static const char *pairs="()[]{}";struct line *l=&buf.v[p->row];
    size_t at=p->col;
    while(at<l->n && !strchr(pairs,l->s[at]))at=next_char(l->s,l->n,at);
    if(at>=l->n)return 0;
    const char *q=strchr(pairs,l->s[at]);int i=(int)(q-pairs),dir=i%2?-1:1;
    char open=pairs[i],close=pairs[i^1];int depth=1;
    struct position t={p->row,at};
    while(dir>0?step_forward(&t):step_back(&t)){
        l=&buf.v[t.row];if(t.col>=l->n)continue;
        char c=l->s[t.col];if(c==open)depth++;else if(c==close && !--depth){*p=t;return 1;}
    }
    return 0;
}

enum { K_UP=256,K_DOWN,K_LEFT,K_RIGHT,K_HOME,K_END,K_DEL,K_PGUP,K_PGDN,K_EOF };
static int pending_byte=-1;
static int read_byte(int timeout) {
    if(interrupt_signal){interrupt_signal=0;return 27;}
    if(pending_byte>=0){int c=pending_byte;pending_byte=-1;return c;}
    struct pollfd p={STDIN_FILENO,POLLIN,0};
    for(;;){
        int r=poll(&p,1,timeout);
        if(r<0 && errno==EINTR){
            if(interrupt_signal){interrupt_signal=0;return 27;}
            if(stop_signal || suspend_signal || resize_signal)return -2;
            continue;
        }
        if(r<=0)return r? -1:-2;
        unsigned char c;ssize_t n=read(STDIN_FILENO,&c,1);
        if(n==1)return c;
        if(n<0 && errno==EINTR){
            if(interrupt_signal){interrupt_signal=0;return 27;}
            if(stop_signal)return -2;
            continue;
        }
        return -1;
    }
}
static int read_key(void) {
    int c=read_byte(200);
    if(c==-1)return K_EOF;
    if(c<0 || c!=27)return c;
    int next=read_byte(90);
    if(next<0)return 27;
    if(next!='[' && next!='O'){pending_byte=next;return 27;}
    char seq[24];size_t n=0;
    while(n<sizeof seq-1){
        int x=read_byte(90);
        if(x<0)break;
        seq[n++]=(char)x;
        if(x>=0x40 && x<=0x7e)break;
    }
    seq[n]=0;
    if(!n)return 27;
    switch(seq[n-1]){
    case 'A':return K_UP;case 'B':return K_DOWN;
    case 'C':return K_RIGHT;case 'D':return K_LEFT;
    case 'H':return K_HOME;case 'F':return K_END;
    case '~':
        if(!strcmp(seq,"1~") || !strcmp(seq,"7~"))return K_HOME;
        if(!strcmp(seq,"4~") || !strcmp(seq,"8~"))return K_END;
        if(!strcmp(seq,"3~"))return K_DEL;
        if(!strcmp(seq,"5~"))return K_PGUP;
        if(!strcmp(seq,"6~"))return K_PGDN;
        break;
    }
    return -3;
}
static void signal_handler(int sig) {
    if(sig==SIGWINCH)resize_signal=1;
    else if(sig==SIGTSTP)suspend_signal=1;
    else if(sig==SIGCONT)continue_signal=1;
    else if(sig==SIGINT)interrupt_signal=1;
    else stop_signal=sig;
}
static void terminal_restore(void) {
    if(terminal_active){tcsetattr(STDIN_FILENO,TCSANOW,&saved_termios);terminal_active=0;}
}
static int terminal_enter(void) {
    struct termios raw=saved_termios;
    raw.c_lflag&=(tcflag_t)~(ICANON|ECHO|ECHONL);
    raw.c_cc[VMIN]=1;raw.c_cc[VTIME]=0;
    if(tcsetattr(STDIN_FILENO,TCSANOW,&raw)<0)return -1;
    terminal_active=1;return 0;
}
static int setup_signals(void) {
    struct sigaction sa;memset(&sa,0,sizeof sa);
    sa.sa_handler=signal_handler;sigemptyset(&sa.sa_mask);
    const int sigs[]={SIGINT,SIGTERM,SIGHUP,SIGWINCH,SIGTSTP,SIGCONT};
    for(size_t i=0;i<sizeof sigs/sizeof sigs[0];i++)
        if(sigaction(sigs[i],&sa,NULL)<0)return -1;
    return 0;
}
static void handle_suspend(void) {
    if(!suspend_signal)return;
    suspend_signal=0;terminal_restore();fflush(stdout);
    struct sigaction sa,old;memset(&sa,0,sizeof sa);
    sa.sa_handler=SIG_DFL;sigemptyset(&sa.sa_mask);
    sigaction(SIGTSTP,&sa,&old);raise(SIGTSTP);sigaction(SIGTSTP,&old,NULL);
    if(!stop_signal && terminal_enter()<0)stop_signal=SIGTERM;
    resize_signal=1;
}

static unsigned rows=24,cols=80;
static char screen[SCREEN_ROWS][SCREEN_COLS*4+64];
static int screen_valid;
static void screen_size(void) {
    struct winsize ws;
    unsigned r=24,c=80;
    if(ioctl(STDOUT_FILENO,TIOCGWINSZ,&ws)==0){
        if(ws.ws_row)r=ws.ws_row;
        if(ws.ws_col)c=ws.ws_col;
    }
    if(r>SCREEN_ROWS)r=SCREEN_ROWS;
    if(c>SCREEN_COLS)c=SCREEN_COLS;
    if(r<2)r=2;
    if(c<4)c=4;
    if(rows!=r || cols!=c){rows=r;cols=c;screen_valid=0;}
}
static size_t gutter(void) {
    if(!number_on && !relative_on)return 0;
    size_t digits=1,n=buf.n;
    while(n>=10){digits++;n/=10;}
    return digits+1<cols?digits+1:0;
}
static void screen_line(unsigned r,const char *s) {
    if(screen_valid && !strcmp(screen[r],s))return;
    printf("\033[%u;1H\033[2K%s",r+1,s);
    snprintf(screen[r],sizeof screen[r],"%s",s);
}
static void render(void) {
    if(resize_signal || continue_signal){resize_signal=continue_signal=0;screen_valid=0;}
    screen_size();clamp();
    size_t height=rows-1,g=gutter(),width=cols-1-g;
    if(cur.row<top)top=cur.row;
    if(cur.row>=top+height)top=cur.row-height+1;
    size_t vc=visual_col(&buf.v[cur.row],cur.col);
    if(vc<left)left=vc;
    if(vc>=left+width)left=vc-width+1;
    for(unsigned r=0;r<height;r++){
        size_t row=top+r;
        char out[SCREEN_COLS*4+64];size_t n=0;
        if(row>=buf.n){out[n++]='~';out[n]=0;screen_line(r,out);continue;}
        if(g){
            char number[32];size_t value=relative_on && row!=cur.row?
                (row>cur.row?row-cur.row:cur.row-row):row+1;
            int m=snprintf(number,sizeof number,"%*lu ",(int)g-1,(unsigned long)value);
            if(m>0 && (size_t)m<=g){memcpy(out,number,(size_t)m);n=(size_t)m;}
        }
        struct line *l=&buf.v[row];size_t v=0,used=0;
        for(size_t p=0;p<l->n && used<width;){
            size_t q=next_char(l->s,l->n,p),w=l->s[p]=='\t'?
                (size_t)tabstop-v%(size_t)tabstop:(size_t)utf_width(l->s,l->n,p);
            if(v+w<=left && w){v+=w;p=q;continue;}
            size_t start=v;v+=w;
            if(l->s[p]=='\t' || (unsigned char)l->s[p]<32 || l->s[p]==127 || start<left || v>left+width){
                size_t a=start<left?left:start,b=v>left+width?left+width:v;
                while(a<b && n+1<sizeof out){out[n++]=l->s[p]=='\t'||start<left||v>left+width?' ':'^';a++;used++;}
            } else {
                if(n+q-p>=sizeof out)break;
                memcpy(out+n,l->s+p,q-p);n+=q-p;used+=w;
            }
            p=q;
        }
        out[n]=0;screen_line(r,out);
    }
    char status[SCREEN_COLS*4+64];
    if(mode==2)snprintf(status,sizeof status,"%s",command_line);
    else if(mode==1)snprintf(status,sizeof status,"-- INSERT --");
    else if(message[0])snprintf(status,sizeof status,"%s",message);
    else snprintf(status,sizeof status,"%.1024s%s%s %lu/%lu",
        *filename?filename:"[No Name]",modified()?" [+]":"",
        readonly?" [readonly]":"",(unsigned long)cur.row+1,(unsigned long)buf.n);
    /* Avoid writing the final column, which may cause a terminal to wrap. */
    if(strlen(status)>cols-1)status[cols-1]=0;
    screen_line(rows-1,status);
    if(mode==2)printf("\033[%u;%luH",rows,(unsigned long)(command_len<cols-1?command_len+1:cols-1));
    else printf("\033[%u;%luH",(unsigned)(cur.row-top+1),(unsigned long)(g+vc-left+1));
    screen_valid=1;fflush(stdout);
}
static int range_copy(struct position a,struct position b) {
    if(pos_less(b,a)){struct position t=a;a=b;b=t;}
    if(pos_equal(a,b))return -1;
    size_t n=b.col-a.col;
    if(a.row!=b.row){
        n=buf.v[a.row].n-a.col+1+b.col;
        for(size_t i=a.row+1;i<b.row;i++)n+=buf.v[i].n+1;
    }
    char *p=malloc(n+1);
    if(!p){message_set("Out of memory");return -1;}
    size_t at=0;
    if(a.row==b.row){memcpy(p,buf.v[a.row].s+a.col,n);at=n;}
    else {
        struct line *l=&buf.v[a.row];size_t k=l->n-a.col;
        memcpy(p+at,l->s+a.col,k);at+=k;p[at++]='\n';
        for(size_t i=a.row+1;i<b.row;i++){
            l=&buf.v[i];memcpy(p+at,l->s,l->n);at+=l->n;p[at++]='\n';
        }
        memcpy(p+at,buf.v[b.row].s,b.col);at+=b.col;
    }
    p[at]=0;free(reg.s);reg=(struct register_data){p,at,0};return 0;
}
static int range_delete(struct position a,struct position b) {
    if(pos_less(b,a)){struct position t=a;a=b;b=t;}
    if(pos_equal(a,b))return 0;
    cur=a;
    if(a.row==b.row){erase_bytes(a.col,b.col);return 1;}
    struct line *first=&buf.v[a.row],*last=&buf.v[b.row];
    size_t suffix=last->n-b.col,old=first->n;
    if(line_reserve(first,a.col+suffix)<0){message_set("Out of memory");return -1;}
    memcpy(first->s+a.col,last->s+b.col,suffix+1);first->n=a.col+suffix;
    buf.bytes-=old;buf.bytes+=first->n;
    for(size_t i=a.row+1;i<=b.row;i++){buf.bytes-=buf.v[i].n;free(buf.v[i].s);}
    memmove(buf.v+a.row+1,buf.v+b.row+1,(buf.n-b.row-1)*sizeof *buf.v);
    buf.n-=b.row-a.row;touch();return 1;
}
static int paste(int after,size_t count) {
    if(!reg.s || !reg.n){message_set("Nothing to put");return -1;}
    if(transaction_begin()<0)return -1;
    for(size_t k=0;k<count;k++){
        if(reg.linewise){
            size_t at=cur.row+(after?1:0),p=0,first=at;
            while(p<reg.n){
                const char *end=memchr(reg.s+p,'\n',reg.n-p);
                size_t n=end?(size_t)(end-reg.s)-p:reg.n-p;
                if(line_add(&buf,at,reg.s+p,n)<0){message_set("Buffer full");goto done;}
                at++;p+=n+(end?1:0);touch();
            }
            cur=(struct position){first,first_nonblank(first)};
        } else {
            struct line *l=&buf.v[cur.row];
            if(after && cur.col<l->n)cur.col=next_char(l->s,l->n,cur.col);
            size_t p=0;
            while(p<reg.n){
                const char *end=memchr(reg.s+p,'\n',reg.n-p);
                size_t n=end?(size_t)(end-reg.s)-p:reg.n-p;
                if(n && insert_bytes(reg.s+p,n)<0)goto done;
                p+=n;
                if(end){if(split_line()<0)goto done;p++;}
            }
            if(cur.col)cur.col=prev_char(buf.v[cur.row].s,cur.col);
        }
    }
done:
    transaction_end();clamp();return 0;
}
static struct position motion(int key,size_t count,int *linewise,int *inclusive) {
    struct position p=cur;*linewise=0;*inclusive=0;
    struct line *l=&buf.v[p.row];
    if(key=='G'){p.row=count?count-1:buf.n-1;if(p.row>=buf.n)p.row=buf.n-1;p.col=first_nonblank(p.row);*linewise=1;return p;}
    if(!count)count=1;
    for(size_t i=0;i<count;i++){
        l=&buf.v[p.row];
        if(key=='h' || key==K_LEFT){if(p.col)p.col=prev_char(l->s,p.col);else break;}
        else if(key=='l' || key==K_RIGHT){if(p.col<l->n)p.col=next_char(l->s,l->n,p.col);else break;}
        else if(key=='j' || key==K_DOWN){if(p.row+1>=buf.n)break;p.row++;}
        else if(key=='k' || key==K_UP){if(!p.row)break;p.row--;}
        else if(key=='w'||key=='W'||key=='b'||key=='B'||key=='e'||key=='E'){
            struct position q=word_move(p,key);if(pos_equal(q,p))break;p=q;
            if(key=='e'||key=='E')*inclusive=1;
        } else break;
    }
    l=&buf.v[p.row];
    if(key=='0'||key==K_HOME)p.col=0;
    if(key=='^')p.col=first_nonblank(p.row);
    if(key=='$'||key==K_END){p.col=l->n;*inclusive=1;}
    if(key=='j'||key==K_DOWN||key=='k'||key==K_UP)*linewise=1;
    return p;
}
static void operate(int op,struct position end,int linewise,int inclusive) {
    struct position a=cur,b=end;
    if(pos_less(b,a)){struct position t=a;a=b;b=t;}
    if(linewise){
        if(register_lines(a.row,b.row)<0)return;
        if(op=='y'){message_set("Lines yanked");return;}
        if(transaction_begin()<0)return;
        if(op=='c'){
            if(b.row>a.row)remove_lines(a.row+1,b.row);
            cur=(struct position){a.row,0};
            if(buf.v[a.row].n)erase_bytes(0,buf.v[a.row].n);
            mode=1;return;
        }
        remove_lines(a.row,b.row);
        transaction_end();clamp();return;
    }
    if(inclusive){
        struct line *l=&buf.v[b.row];
        if(b.col<l->n)b.col=next_char(l->s,l->n,b.col);
    }
    if(range_copy(a,b)<0)return;
    if(op=='y'){message_set("Text yanked");return;}
    if(transaction_begin()<0)return;
    if(range_delete(a,b)<0){transaction_end();return;}
    if(op=='c'){mode=1;return;}
    transaction_end();clamp();
}
static void enter_insert(int key) {
    if(transaction_begin()<0)return;
    struct line *l=&buf.v[cur.row];
    if(key=='a' && cur.col<l->n)cur.col=next_char(l->s,l->n,cur.col);
    if(key=='I')cur.col=first_nonblank(cur.row);
    if(key=='A')cur.col=l->n;
    if(key=='o' || key=='O'){
        size_t row=cur.row,indent=autoindent?first_nonblank(row):0;
        char *copy=malloc(indent+1);
        if(!copy){message_set("Out of memory");transaction_end();return;}
        memcpy(copy,l->s,indent);copy[indent]=0;
        if(line_add(&buf,row+(key=='o'),copy,indent)<0){
            free(copy);message_set("Buffer full");transaction_end();return;
        }
        free(copy);cur.row=row+(key=='o');cur.col=indent;touch();
    }
    mode=1;message[0]=0;
}
static void insert_newline(void) {
    struct line *l=&buf.v[cur.row];size_t indent=autoindent?first_nonblank(cur.row):0;
    if(indent>cur.col)indent=cur.col;
    char *copy=malloc(indent+1);
    if(!copy){message_set("Out of memory");return;}
    memcpy(copy,l->s,indent);copy[indent]=0;
    if(split_line()==0 && indent)insert_bytes(copy,indent);
    free(copy);
}
static void insert_key(int key) {
    struct line *l=&buf.v[cur.row];
    if(key==27){
        if(cur.col)cur.col=prev_char(l->s,cur.col);
        mode=0;transaction_end();clamp();return;
    }
    if(key==K_LEFT){if(cur.col)cur.col=prev_char(l->s,cur.col);else if(cur.row){cur.row--;cur.col=buf.v[cur.row].n;}return;}
    if(key==K_RIGHT){step_forward(&cur);return;}
    if(key==K_UP || key==K_DOWN){
        size_t v=visual_col(l,cur.col);
        if(key==K_UP && cur.row)cur.row--;
        if(key==K_DOWN && cur.row+1<buf.n)cur.row++;
        cur.col=byte_at_visual(&buf.v[cur.row],v);return;
    }
    if(key==K_HOME){cur.col=0;return;}
    if(key==K_END){cur.col=l->n;return;}
    if(key==K_DEL){
        if(cur.col<l->n)erase_bytes(cur.col,next_char(l->s,l->n,cur.col));
        else if(cur.row+1<buf.n)join_next(cur.row,0);
        return;
    }
    if(key==8 || key==127){
        if(cur.col)erase_bytes(prev_char(l->s,cur.col),cur.col);
        else if(cur.row)join_next(cur.row-1,0);
        return;
    }
    if(key=='\r' || key=='\n'){insert_newline();return;}
    if(key==9 && expandtab){
        size_t n=(size_t)tabstop-visual_col(l,cur.col)%(size_t)tabstop;
        static const char spaces[]="                                ";
        insert_bytes(spaces,n);return;
    }
    if(key==21){
        if(cur.col)erase_bytes(0,cur.col);
        return;
    }
    if(key==23){
        size_t p=cur.col;
        while(p && isspace((unsigned char)l->s[prev_char(l->s,p)]))p=prev_char(l->s,p);
        while(p && !isspace((unsigned char)l->s[prev_char(l->s,p)]))p=prev_char(l->s,p);
        erase_bytes(p,cur.col);return;
    }
    if((key>=32 && key<=255) || key==9){char c=(char)key;insert_bytes(&c,1);}
}
static char *trim(char *s) {
    while(isspace((unsigned char)*s))s++;
    size_t n=strlen(s);
    while(n && isspace((unsigned char)s[n-1]))s[--n]=0;
    return s;
}
static int parse_number(const char *s,size_t *out) {
    if(!*s)return -1;
    size_t n=0;
    while(*s){
        if(!isdigit((unsigned char)*s) || n>1000000){message_set("Invalid number");return -1;}
        n=n*10+(unsigned)(*s++-'0');
    }
    *out=n;return 0;
}
static void set_option(char *arg) {
    if(!*arg){
        snprintf(message,sizeof message,"number=%d relative=%d ai=%d et=%d ic=%d ws=%d ts=%d sw=%d ro=%d",
            number_on,relative_on,autoindent,expandtab,ignorecase,wrapscan,tabstop,shiftwidth,readonly);
        return;
    }
    for(char *p=strtok(arg," \t");p;p=strtok(NULL," \t")){
        if(!strcmp(p,"number") || !strcmp(p,"nu"))number_on=1;
        else if(!strcmp(p,"nonumber") || !strcmp(p,"nonu"))number_on=0;
        else if(!strcmp(p,"relativenumber") || !strcmp(p,"rnu"))relative_on=1;
        else if(!strcmp(p,"norelativenumber") || !strcmp(p,"nornu"))relative_on=0;
        else if(!strcmp(p,"autoindent") || !strcmp(p,"ai"))autoindent=1;
        else if(!strcmp(p,"noautoindent") || !strcmp(p,"noai"))autoindent=0;
        else if(!strcmp(p,"expandtab") || !strcmp(p,"et"))expandtab=1;
        else if(!strcmp(p,"noexpandtab") || !strcmp(p,"noet"))expandtab=0;
        else if(!strcmp(p,"ignorecase") || !strcmp(p,"ic"))ignorecase=1;
        else if(!strcmp(p,"noignorecase") || !strcmp(p,"noic"))ignorecase=0;
        else if(!strcmp(p,"wrapscan") || !strcmp(p,"ws"))wrapscan=1;
        else if(!strcmp(p,"nowrapscan") || !strcmp(p,"nows"))wrapscan=0;
        else if(!strcmp(p,"readonly") || !strcmp(p,"ro"))readonly=1;
        else if(!strcmp(p,"noreadonly") || !strcmp(p,"noro"))readonly=0;
        else if(!strncmp(p,"tabstop=",8) || !strncmp(p,"ts=",3)){
            size_t n;if(parse_number(strchr(p,'=')+1,&n)<0 || n<1 || n>32){message_set("tabstop must be 1..32");return;}
            tabstop=(int)n;
        } else if(!strncmp(p,"shiftwidth=",11) || !strncmp(p,"sw=",3)){
            size_t n;if(parse_number(strchr(p,'=')+1,&n)<0 || n<1 || n>32){message_set("shiftwidth must be 1..32");return;}
            shiftwidth=(int)n;
        } else {snprintf(message,sizeof message,"Unknown option: %.180s",p);return;}
    }
    screen_valid=0;message_set("Options updated");
}
/* Expand replacement &, \& and \\ without executing a shell. */
static int replacement_add(char **out,size_t *len,size_t *cap,const char *s,size_t n) {
    if(n>FILE_LIMIT-*len){errno=ENOMEM;return -1;}
    size_t need=*len+n+1;
    if(need>*cap){
        size_t c=*cap?*cap:64;
        while(c<need)c*=2;
        char *p=realloc(*out,c);if(!p)return -1;
        *out=p;*cap=c;
    }
    memcpy(*out+*len,s,n);*len+=n;(*out)[*len]=0;return 0;
}
static int substitute(char *expr,size_t first,size_t last) {
    if(!*expr){message_set("Missing substitution delimiter");return -1;}
    char delim=*expr++,pat[CMD_LIMIT],rep[CMD_LIMIT];
    size_t i=0,j=0;
    while(*expr && *expr!=delim && i+1<sizeof pat){
        if(*expr=='\\' && expr[1]==delim)expr++;
        pat[i++]=*expr++;
    }
    pat[i]=0;
    if(*expr++!=delim){message_set("Invalid substitution");return -1;}
    while(*expr && *expr!=delim && j+1<sizeof rep){
        if(*expr=='\\' && expr[1]==delim){expr++;rep[j++]=*expr++;}
        else rep[j++]=*expr++;
    }
    rep[j]=0;
    if(*expr==delim)expr++;
    int global=0,ic=ignorecase;
    while(*expr){if(*expr=='g')global=1;else if(*expr=='i')ic=1;else {message_set("Invalid substitution flag");return -1;}expr++;}
    if(!*pat){if(!*pattern){message_set("No previous search");return -1;}snprintf(pat,sizeof pat,"%s",pattern);}
    regex_t re;int rc=regcomp(&re,pat,ic?REG_ICASE:0);
    if(rc){regerror(rc,&re,message,sizeof message);return -1;}
    if(transaction_begin()<0){regfree(&re);return -1;}
    size_t matches=0,lines=0;
    for(size_t row=first;row<=last;row++){
        struct line *l=&buf.v[row];char *out=NULL;size_t len=0,cap=0,off=0,nmatch=0;int bad=0;
        while(off<=l->n){
            regmatch_t m[10];
            if(regexec(&re,l->s+off,10,m,off?REG_NOTBOL:0))break;
            size_t a=off+(size_t)m[0].rm_so,b=off+(size_t)m[0].rm_eo;
            if(replacement_add(&out,&len,&cap,l->s+off,a-off)<0){bad=1;break;}
            for(size_t k=0;rep[k] && !bad;k++){
                if(rep[k]=='&')bad=replacement_add(&out,&len,&cap,l->s+a,b-a)<0;
                else if(rep[k]=='\\' && rep[k+1]){
                    k++;
                    if(rep[k]>='1' && rep[k]<='9'){
                        unsigned group=(unsigned)(rep[k]-'0');
                        if(m[group].rm_so>=0){
                            size_t start=off+(size_t)m[group].rm_so;
                            size_t length=(size_t)(m[group].rm_eo-m[group].rm_so);
                            bad=replacement_add(&out,&len,&cap,l->s+start,length)<0;
                        }
                    } else bad=replacement_add(&out,&len,&cap,rep+k,1)<0;
                }
                else bad=replacement_add(&out,&len,&cap,rep+k,1)<0;
            }
            if(bad)break;
            nmatch++;off=b;
            if(!global)break;
            if(a==b){
                if(off==l->n)break;
                size_t next=next_char(l->s,l->n,off);
                if(replacement_add(&out,&len,&cap,l->s+off,next-off)<0){bad=1;break;}
                off=next;
            }
        }
        if(nmatch && !bad){
            if(replacement_add(&out,&len,&cap,l->s+off,l->n-off)<0 ||
               len>FILE_LIMIT-(buf.bytes-l->n))bad=1;
            else {
                buf.bytes=buf.bytes-l->n+len;
                free(l->s);l->s=out;l->n=len;l->cap=cap;out=NULL;
                touch();matches+=nmatch;lines++;
            }
        }
        free(out);
        if(bad){message_set("Substitution stopped: buffer full");break;}
    }
    regfree(&re);transaction_end();
    if(matches){
        snprintf(pattern,sizeof pattern,"%s",pat);
        cur.row=first;cur.col=0;
        snprintf(message,sizeof message,"%lu substitutions on %lu lines",(unsigned long)matches,(unsigned long)lines);
        return 0;
    }
    message_set("Pattern not found");return -1;
}
static int read_into_buffer(const char *path,size_t after) {
    if(!path || !*path){message_set("No file name");return -1;}
    struct buffer input={0};struct stat info;
    if(buffer_read(path,&input,&info)<0)return -1;
    if(!info.st_size){buffer_free(&input);message_set("Empty file");return 0;}
    if(transaction_begin()<0){buffer_free(&input);return -1;}
    size_t inserted=0;
    for(size_t i=0;i<input.n;i++){
        if(line_add(&buf,after+1+i,input.v[i].s,input.v[i].n)<0){
            /* Restore the original buffer if the complete read cannot fit. */
            buffer_free(&buf);buf=transaction.b;
            memset(&transaction.b,0,sizeof transaction.b);
            cur=transaction.pos;revision=transaction.revision;
            touched=0;
            transaction_end();buffer_free(&input);
            message_set("Read failed: buffer full");return -1;
        }
        inserted++;touch();
    }
    cur.row=after+1;cur.col=first_nonblank(cur.row);
    transaction_end();buffer_free(&input);
    snprintf(message,sizeof message,"%lu lines read",(unsigned long)inserted);
    return 0;
}
static int parse_address(char **text,size_t *row) {
    char *p=*text;
    if(*p=='.'){*row=cur.row;p++;}
    else if(*p=='$'){*row=buf.n-1;p++;}
    else if(isdigit((unsigned char)*p)){
        size_t n=0;
        while(isdigit((unsigned char)*p)){if(n>buf.n){message_set("Invalid address");return -1;}n=n*10+(unsigned)(*p++-'0');}
        if(!n || n>buf.n){message_set("Invalid address");return -1;}
        *row=n-1;
    } else return 0;
    while(*p=='+' || *p=='-'){
        int sign=*p++=='+'?1:-1;size_t n=0;
        while(isdigit((unsigned char)*p)){if(n>buf.n){message_set("Invalid address");return -1;}n=n*10+(unsigned)(*p++-'0');}
        if(!n)n=1;
        if((sign>0 && n>=buf.n-*row) || (sign<0 && n>*row)){message_set("Invalid address");return -1;}
        *row=sign>0?*row+n:*row-n;
    }
    *text=p;return 1;
}
static void execute_command(char *input) {
    char *p=trim(input);
    if(!*p)return;
    size_t first=cur.row,last=cur.row;int addressed=0;
    if(*p=='%'){first=0;last=buf.n-1;p++;addressed=1;}
    else {
        int a=parse_address(&p,&first);
        if(a<0)return;
        if(a){
            addressed=1;last=first;
            if(*p==',' || *p==';'){
                char sep=*p++;
                size_t saved=cur.row;if(sep==';')cur.row=first;
                int b=parse_address(&p,&last);cur.row=saved;
                if(b<=0){message_set("Invalid range");return;}
            }
        }
    }
    if(first>last){message_set("Invalid range");return;}
    if(addressed && !*p){cur.row=last;cur.col=first_nonblank(last);return;}
    while(isspace((unsigned char)*p))p++;
    char *name=p;
    if(*p=='s' && p[1] && !isalnum((unsigned char)p[1]) && p[1]!=' ' && p[1]!='\t'){
        substitute(p+1,addressed?first:cur.row,addressed?last:cur.row);return;
    }
    while(*p && !isspace((unsigned char)*p))p++;
    if(*p)*p++=0;
    p=trim(p);
    int force=0;size_t n=strlen(name);
    if(n && name[n-1]=='!'){force=1;name[--n]=0;}
    if(!strcmp(name,"q") || !strcmp(name,"quit")){
        if(modified() && !force)message_set("No write since last change (use :q!)");
        else quit=1;
    } else if(!strcmp(name,"w") || !strcmp(name,"write") ||
              !strcmp(name,"wq") || !strcmp(name,"x") || !strcmp(name,"xit") ||
              !strcmp(name,"q!")) {
        int exit_after=!strcmp(name,"wq") || !strcmp(name,"x") || !strcmp(name,"xit");
        if((!strcmp(name,"x") || !strcmp(name,"xit")) && !modified()){quit=1;return;}
        int same=!*p || !strcmp(p,filename);
        const char *path=*p?p:filename;
        if(!addressed){first=0;last=buf.n-1;}
        if(save_file(path,force,first,last,!addressed || (first==0 && last==buf.n-1),
                     same || !*filename)==0 && exit_after)quit=1;
    } else if(!strcmp(name,"e") || !strcmp(name,"edit")){
        if(modified() && !force){message_set("No write since last change (use :e!)");return;}
        open_file(*p?p:filename,force);
    } else if(!strcmp(name,"r") || !strcmp(name,"read")){
        read_into_buffer(*p?p:filename,addressed?last:cur.row);
    } else if(!strcmp(name,"f") || !strcmp(name,"file")){
        if(*p){message_set("Use :e to change the current file");return;}
        snprintf(message,sizeof message,"\"%.180s\"%s line %lu of %lu",
            *filename?filename:"[No Name]",modified()?" [+]":"",
            (unsigned long)cur.row+1,(unsigned long)buf.n);
    } else if(!strcmp(name,"h") || !strcmp(name,"help")){
        message_set("i insert  dd delete  u undo  / search  :wq save  :q! discard");
    } else if(!strcmp(name,"n") || !strcmp(name,"next") ||
              !strcmp(name,"previous") || !strcmp(name,"prev") || !strcmp(name,"rewind") || !strcmp(name,"rew")){
        if(modified() && !force){message_set("No write since last change (use !)");return;}
        int dest=!strcmp(name,"rewind") || !strcmp(name,"rew")?0:
            file_index+((!strcmp(name,"previous") || !strcmp(name,"prev"))?-1:1);
        if(dest<0 || dest>=file_count){message_set("No more files");return;}
        if(open_file(files[dest],force)==0)file_index=dest;
    } else if(!strcmp(name,"set"))set_option(p);
    else if(!strcmp(name,"number") || !strcmp(name,"nu")){
        size_t row=addressed?last:cur.row;
        snprintf(message,sizeof message,"%lu %.*s",(unsigned long)row+1,
                 (int)(buf.v[row].n<180?buf.v[row].n:180),buf.v[row].s);
        cur.row=row;cur.col=first_nonblank(row);
    } else if(!strcmp(name,"d") || !strcmp(name,"delete") || !strcmp(name,"y") || !strcmp(name,"yank")){
        struct position a=cur;cur.row=addressed?first:cur.row;cur.col=0;
        struct position b={addressed?last:cur.row,0};
        operate(name[0]=='d'?'d':'y',b,1,0);
        if(name[0]=='y')cur=a;
    } else if(!strcmp(name,"u") || !strcmp(name,"undo"))history_move(&undo,&redo,"Already at oldest change");
    else if(!strcmp(name,"redo"))history_move(&redo,&undo,"Already at newest change");
    else if(!strcmp(name,"version"))message_set("kilons vi v0.6.48-a");
    else snprintf(message,sizeof message,"Unknown command: %.180s",name);
}
static void command_start(int prefix) {
    mode=2;command_line[0]=(char)prefix;command_line[1]=0;command_len=1;message[0]=0;
}
static void command_key(int key) {
    if(key==27){mode=0;message[0]=0;return;}
    if(key=='\r' || key=='\n'){
        int prefix=command_line[0];command_line[command_len]=0;mode=0;
        if(prefix==':')execute_command(command_line+1);
        else {char *p=command_line+1;if(*p)set_pattern(p,prefix=='/'?1:-1);else search_find(prefix=='/'?1:-1,1);}
        clamp();return;
    }
    if(key==8 || key==127){
        if(command_len>1){command_len=prev_char(command_line,command_len);command_line[command_len]=0;}
        else mode=0;
        return;
    }
    if(key==21){command_len=1;command_line[1]=0;return;}
    if(key>=32 && key<=255 && command_len+1<sizeof command_line){
        command_line[command_len++]=(char)key;command_line[command_len]=0;
    }
}
static int indent_line(size_t row,int direction,size_t count) {
    struct line *l=&buf.v[row];size_t n=(size_t)shiftwidth*count;
    if(direction<0){
        size_t p=0,visual=0;
        while(p<l->n && visual<n && (l->s[p]==' ' || l->s[p]=='\t')){
            visual+=l->s[p]=='\t'?(size_t)tabstop-visual%(size_t)tabstop:1;p++;
        }
        if(p){memmove(l->s,l->s+p,l->n-p+1);l->n-=p;buf.bytes-=p;touch();}
        return 0;
    }
    if(n>FILE_LIMIT-buf.bytes || line_reserve(l,l->n+n)<0){message_set("Buffer full");return -1;}
    memmove(l->s+n,l->s,l->n+1);memset(l->s,' ',n);
    l->n+=n;buf.bytes+=n;touch();return 0;
}
static void indent_range(size_t a,size_t b,int direction,size_t count) {
    if(a>b){size_t t=a;a=b;b=t;}
    if(transaction_begin()<0)return;
    for(size_t i=a;i<=b;i++)if(indent_line(i,direction,count)<0)break;
    cur.row=a;cur.col=first_nonblank(a);transaction_end();clamp();
}
static void replace_chars(int key,size_t count) {
    if(key<32 || key>255 || key==127){message_set("Invalid replacement");return;}
    struct line *l=&buf.v[cur.row];size_t p=cur.col;
    for(size_t i=0;i<count;i++){
        if(p>=l->n){message_set("Not enough characters");return;}
        p=next_char(l->s,l->n,p);
    }
    if(transaction_begin()<0)return;
    size_t start=cur.col;erase_bytes(start,p);
    for(size_t i=0;i<count;i++){char c=(char)key;if(insert_bytes(&c,1)<0)break;}
    if(cur.col)cur.col=prev_char(buf.v[cur.row].s,cur.col);
    transaction_end();clamp();
}
static void toggle_chars(size_t count) {
    struct line *l=&buf.v[cur.row];size_t p=cur.col;
    if(p>=l->n || transaction_begin()<0)return;
    for(size_t i=0;i<count && p<l->n;i++){
        unsigned char c=(unsigned char)l->s[p];
        if(c<128 && isalpha(c)){l->s[p]=(char)(islower(c)?toupper(c):tolower(c));touch();}
        size_t next=next_char(l->s,l->n,p);
        if(next==l->n){p=prev_char(l->s,next);break;}
        p=next;
    }
    cur.col=p;transaction_end();clamp();
}
static void join_lines(size_t count) {
    if(cur.row+1>=buf.n){message_set("No following line");return;}
    if(transaction_begin()<0)return;
    size_t row=cur.row;
    for(size_t i=0;i<count && row+1<buf.n;i++)if(join_next(row,1)<0)break;
    transaction_end();clamp();
}
static size_t count_value,op_count;
static int pending_op,pending_arg,pending_gop,has_count;
static void reset_pending(void) {count_value=op_count=0;pending_op=pending_arg=pending_gop=has_count=0;}
static size_t multiplied(size_t a,size_t b) {
    if(!a)a=1;
    if(!b)b=1;
    return a>REPEAT_LIMIT/b?REPEAT_LIMIT:a*b;
}
static int replaying;
static int repeat_keys[KEY_LIMIT],current_keys[KEY_LIMIT];
static size_t repeat_len,current_len;
static uint64_t sequence_mutations;
static void dispatch(int key);
static void repeat_change(size_t count) {
    if(!repeat_len){message_set("No previous change");return;}
    replaying=1;
    for(size_t n=0;n<count && !quit;n++)
        for(size_t i=0;i<repeat_len && !quit;i++)dispatch(repeat_keys[i]);
    replaying=0;
}
static int valid_motion(int key) {
    return key=='h'||key=='l'||key=='j'||key=='k'||key==K_LEFT||key==K_RIGHT||
        key==K_UP||key==K_DOWN||key=='w'||key=='W'||key=='b'||key=='B'||
        key=='e'||key=='E'||key=='0'||key=='^'||key=='$'||key=='G'||
        key==K_HOME||key==K_END;
}
static void normal_key(int key) {
    if(pending_arg){
        int arg=pending_arg;size_t count=op_count?op_count:1;
        pending_arg=0;op_count=0;
        if(arg=='r')replace_chars(key,count);
        else if(arg=='m' && key>='a' && key<='z'){
            marks[key-'a']=cur;mark_set[key-'a']=1;message_set("Mark set");
        } else if((arg=='\'' || arg==96) && key>='a' && key<='z'){
            if(mark_set[key-'a']){
                cur=marks[key-'a'];clamp();
                if(arg=='\'')cur.col=first_nonblank(cur.row);
            } else message_set("Mark not set");
        } else if(arg=='g' && key=='g'){
            size_t row=count-1;if(row>=buf.n)row=buf.n-1;
            if(pending_gop){
                int op=pending_gop;
                if(op=='>' || op=='<')indent_range(cur.row,row,op=='>'?1:-1,1);
                else operate(op,(struct position){row,0},1,0);
            } else {cur.row=row;cur.col=first_nonblank(cur.row);}
        } else if(arg=='Z' && key=='Z'){
            if(!modified() || save_file(filename,0,0,buf.n-1,1,1)==0)quit=1;
        } else if(arg=='Z' && key=='Q'){
            quit=1;
        } else message_set("Unknown command");
        reset_pending();return;
    }
    if((key>='1' && key<='9') || (key=='0' && has_count)){
        unsigned digit=(unsigned)(key-'0');
        count_value=count_value>(REPEAT_LIMIT-digit)/10?REPEAT_LIMIT:count_value*10+digit;
        has_count=1;return;
    }
    size_t n=has_count?count_value:1;int specified=has_count;
    count_value=0;has_count=0;
    if(pending_op){
        int op=pending_op;size_t count=multiplied(op_count,n);
        pending_op=0;op_count=0;
        if(key=='g'){
            pending_arg='g';pending_gop=op;op_count=count;
        } else if(key==op){
            size_t end=cur.row+count-1;if(end>=buf.n)end=buf.n-1;
            if(op=='>' || op=='<')indent_range(cur.row,end,op=='>'?1:-1,1);
            else operate(op,(struct position){end,0},1,0);
        } else if(valid_motion(key)){
            int linewise=0,inclusive=0;
            struct position p=motion(key,key=='G' && !specified && count==1?0:count,&linewise,&inclusive);
            if(op=='>' || op=='<')indent_range(cur.row,p.row,op=='>'?1:-1,1);
            else operate(op,p,linewise,inclusive);
        } else if(key!=27)message_set("Unknown motion");
        return;
    }
    if(key==27){reset_pending();message[0]=0;return;}
    if(key=='d'||key=='y'||key=='c'||key=='>'||key=='<'){
        pending_op=key;op_count=n;return;
    }
    if(key=='r'||key=='m'||key=='\''||key==96||key=='g'||key=='Z'){
        pending_arg=key;op_count=n;return;
    }
    if(valid_motion(key)){
        if(key=='j'||key==K_DOWN||key=='k'||key==K_UP){
            size_t vc=visual_col(&buf.v[cur.row],cur.col);
            int lw=0,inc=0;cur=motion(key,n,&lw,&inc);
            cur.col=byte_at_visual(&buf.v[cur.row],vc);
        } else {
            int lw=0,inc=0;cur=motion(key,key=='G' && !specified?0:n,&lw,&inc);
        }
        clamp();return;
    }
    switch(key){
    case 'i':case 'a':case 'I':case 'A':case 'o':case 'O':enter_insert(key);break;
    case 'x':case K_DEL: {
        struct line *l=&buf.v[cur.row];struct position end=cur;
        for(size_t i=0;i<n && end.col<l->n;i++)end.col=next_char(l->s,l->n,end.col);
        operate('d',end,0,0);break;
    }
    case 'X': {
        struct line *l=&buf.v[cur.row];struct position start=cur;
        for(size_t i=0;i<n && start.col;i++)start.col=prev_char(l->s,start.col);
        operate('d',start,0,0);break;
    }
    case 'Y': {
        size_t end=cur.row+n-1;if(end>=buf.n)end=buf.n-1;
        operate('y',(struct position){end,0},1,0);break;
    }
    case 'D':case 'C': {
        struct position end=cur;size_t row=cur.row+n-1;
        if(row>=buf.n)row=buf.n-1;
        end.row=row;end.col=buf.v[row].n;
        operate(key=='C'?'c':'d',end,0,0);break;
    }
    case 's': {
        struct position end=cur;struct line *l=&buf.v[cur.row];
        for(size_t i=0;i<n && end.col<l->n;i++)end.col=next_char(l->s,l->n,end.col);
        if(pos_equal(cur,end))enter_insert('i');else operate('c',end,0,0);
        break;
    }
    case 'S': {
        size_t end=cur.row+n-1;if(end>=buf.n)end=buf.n-1;
        operate('c',(struct position){end,0},1,0);break;
    }
    case 'p':case 'P':paste(key=='p',n);break;
    case 'J':join_lines(specified?(n>1?n-1:1):1);break;
    case '~':toggle_chars(n);break;
    case 'u': {
        int did=0;
        for(size_t i=0;i<n && undo.n;i++){history_move(&undo,&redo,"Already at oldest change");did=1;}
        if(!did)message_set("Already at oldest change");
        clamp();break;
    }
    case 18: {
        int did=0;
        for(size_t i=0;i<n && redo.n;i++){history_move(&redo,&undo,"Already at newest change");did=1;}
        if(!did)message_set("Already at newest change");
        clamp();break;
    }
    case '.':repeat_change(n);break;
    case ':':case '/':case '?':command_start(key);break;
    case 'n':case 'N':
        for(size_t i=0;i<n;i++)if(!search_find(key=='n'?search_direction:-search_direction,1))break;
        break;
    case '%': {
        struct position p=cur;
        if(bracket_match(&p))cur=p;else message_set("No matching bracket");
        break;
    }
    case 6:case 2:case 4:case 21:case K_PGUP:case K_PGDN: {
        int down=key==6 || key==4 || key==K_PGDN;
        size_t step=(rows>2?rows-2:1)*(key==4||key==21?1:2)/2;
        if(!step)step=1;
        step=multiplied(step,n);
        if(down)cur.row=step>buf.n-1-cur.row?buf.n-1:cur.row+step;
        else cur.row=step>cur.row?0:cur.row-step;
        cur.col=first_nonblank(cur.row);break;
    }
    case 7:
        snprintf(message,sizeof message,"\"%.160s\"%s line %lu of %lu",
            *filename?filename:"[No Name]",modified()?" [+]":"",
            (unsigned long)cur.row+1,(unsigned long)buf.n);break;
    case '\r':case '\n':
        if(cur.row+1<buf.n)cur.row++;
        cur.col=first_nonblank(cur.row);break;
    default:break;
    }
}
static void dispatch(int key) {
    int old_mode=mode;
    if(!replaying){
        if(old_mode==0 && !pending_op && !pending_arg && !has_count && !current_len)
            sequence_mutations=mutations;
        if(current_len<KEY_LIMIT)current_keys[current_len++]=key;
        else current_len=0;
    }
    if(mode==1)insert_key(key);
    else if(mode==2)command_key(key);
    else normal_key(key);
    if(!replaying){
        if(old_mode==2 || mode==2){current_len=0;return;}
        if(!mode && !pending_op && !pending_arg && !has_count){
            if(mutations!=sequence_mutations && current_len && current_len<=KEY_LIMIT &&
               !(old_mode==0 && (key==18 || key=='.'))){
                memcpy(repeat_keys,current_keys,current_len*sizeof *repeat_keys);repeat_len=current_len;
            }
            current_len=0;
        }
    }
}
static void cleanup(void) {
    terminal_restore();transaction_end();
    buffer_free(&buf);history_clear(&undo);history_clear(&redo);free(reg.s);
}
static int show_help(void) {
    puts("usage: vi [file] | vi [-R] [+line] [file ...]\n"
         "       vi --help | --version\n"
         "Normal mode: i a o O, h j k l, w b e, d y c, p P, u, Ctrl-R, .\n"
         "Commands: :w :wq :q :q! :e :n :prev :set :%s/old/new/g\n"
         "Search: /pattern ?pattern n N. Escape returns to normal mode.");
    return 0;
}
int main(int argc,char **argv) {
    int arg=1;size_t initial_line=0;
    while(arg<argc && argv[arg][0]=='-' && argv[arg][1]){
        if(!strcmp(argv[arg],"--")){arg++;break;}
        if(!strcmp(argv[arg],"--help") || !strcmp(argv[arg],"-h"))return show_help();
        if(!strcmp(argv[arg],"--version")){puts("kilons vi v0.6.48-a");return 0;}
        if(!strcmp(argv[arg],"-R"))readonly=1;
        else return usage("vi [file]");
        arg++;
    }
    if(arg<argc && argv[arg][0]=='+' && argv[arg][1]){
        if(parse_number(argv[arg]+1,&initial_line)<0)return usage("vi [file]");
        arg++;
    }
    files=argv+arg;file_count=argc-arg;file_index=0;
    if(!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)){
        fprintf(stderr,"vi: a terminal is required\n");return 1;
    }
    if(open_file(file_count?files[0]:"",0)<0){fprintf(stderr,"vi: %s\n",message);return 1;}
    if(initial_line){cur.row=initial_line>buf.n?buf.n-1:initial_line-1;cur.col=first_nonblank(cur.row);}
    if(tcgetattr(STDIN_FILENO,&saved_termios)<0 || setup_signals()<0 || terminal_enter()<0){
        perror("vi: terminal");cleanup();return 1;
    }
    atexit(cleanup);
    render();
    while(!quit && !stop_signal){
        handle_suspend();if(stop_signal)break;
        if(resize_signal || continue_signal)render();
        int key=read_key();
        if(key==K_EOF){failed=modified()?1:0;break;}
        if(key<0)continue;
        message[0]=0;dispatch(key);
        if(!quit)render();
    }
    terminal_restore();
    printf("\033[%u;1H\033[2K",rows);fflush(stdout);
    return stop_signal?128+stop_signal:failed;
}
