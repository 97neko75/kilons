#ifdef KILONS_FREETYPE
#include "font.h"
#endif
/* A read-only graphical directory browser and text-file viewer. */
#include "app.h"
#include <sys/input_event.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define ENTRIES 256
#define PREVIEW 8192
#define ROW_H 20
#define LIST_Y 64
struct entry {char name[128];int directory;long size;};
static struct entry entries[ENTRIES];
static unsigned count,selected,first;
static int preview,limited;
static char path[PATH_MAX]="/",filename[PATH_MAX],status_text[96],data[PREVIEW+1];
static size_t data_size;
static int compare(const void *aa,const void *bb) {
    const struct entry *a=aa,*b=bb;
    if(a->directory!=b->directory)return b->directory-a->directory;
    return strcmp(a->name,b->name);
}
static int join(char out[PATH_MAX],const char *base,const char *name) {
    int n=snprintf(out,PATH_MAX,"%s%s%s",base,strcmp(base,"/")?"/":"",name);
    return n>=0 && n<PATH_MAX;
}
static void load_dir(void) {
    count=selected=first=0;preview=limited=0;status_text[0]=0;
    DIR *dir=opendir(path);
    if(!dir){snprintf(status_text,sizeof status_text,"Cannot open directory");return;}
    struct dirent *d;
    while((d=readdir(dir))) {
        if(!strcmp(d->d_name,".") || !strcmp(d->d_name,".."))continue;
        if(count==ENTRIES){limited=1;break;}
        struct entry *e=&entries[count];
        size_t name_length=strlen(d->d_name);
        if(name_length>=sizeof e->name)continue;
        char full[PATH_MAX];struct stat st;
        if(!join(full,path,d->d_name) || stat(full,&st)<0)continue;
        memcpy(e->name,d->d_name,name_length+1);
        e->directory=!!S_ISDIR(st.st_mode);e->size=st.st_size;count++;
    }
    closedir(dir);qsort(entries,count,sizeof entries[0],compare);
    if(limited)snprintf(status_text,sizeof status_text,"Showing first %d entries",ENTRIES);
}
static void parent(void) {
    if(preview){load_dir();return;}
    size_t n=strlen(path);
    while(n>1 && path[n-1]=='/')path[--n]=0;
    while(n>1 && path[n-1]!='/')path[--n]=0;
    if(n>1)path[n-1]=0;
    load_dir();
}
static void open_selected(void) {
    if(selected>=count)return;
    char full[PATH_MAX],canonical[PATH_MAX];
    if(!join(full,path,entries[selected].name) || !realpath(full,canonical)) {
        snprintf(status_text,sizeof status_text,"Cannot resolve path");return;
    }
    if(entries[selected].directory) {
        strcpy(path,canonical);load_dir();return;
    }
    struct stat st;
    if(stat(canonical,&st)<0 || !S_ISREG(st.st_mode)) {
        snprintf(status_text,sizeof status_text,"Only regular files can be viewed");return;
    }
    int fd=open(canonical,O_RDONLY|O_NONBLOCK|O_CLOEXEC);
    if(fd<0){snprintf(status_text,sizeof status_text,"Cannot open file");return;}
    ssize_t n=read(fd,data,PREVIEW);close(fd);
    if(n<0){snprintf(status_text,sizeof status_text,"Cannot read file");return;}
    for(ssize_t i=0;i<n;i++) {
        unsigned char c=(unsigned char)data[i];
        if(c!='\n' && c!='\t' && c!='\r' && (c<32 || c>126)) {
            snprintf(status_text,sizeof status_text,"Binary file preview unavailable");return;
        }
    }
    data_size=(size_t)n;data[data_size]=0;
    strcpy(filename,entries[selected].name);
    preview=1;first=0;status_text[0]=0;
}
static unsigned preview_lines(void) {
    unsigned lines=1;
    for(size_t i=0;i<data_size;i++)if(data[i]=='\n')lines++;
    return lines;
}
static void draw(struct kg_surface s) {
    struct kg_rect all={0,0,s.width,s.height};
    kg_fill(s,all,0xffe6edf2);
    kg_fill(s,(struct kg_rect){0,0,s.width,32},0xff28668b);
    kg_text(s,12,8,preview?filename:"Files",0xffffffff,all);
    kg_fill(s,(struct kg_rect){0,32,s.width,30},0xffc8d7e1);
    kg_text(s,8,39,"Up",0xff182838,all);
    kg_text(s,40,39,path,0xff182838,all);
    int rows=(s.height-LIST_Y-24)/ROW_H;
    if(rows<0)rows=0;
    if(!preview) {
        for(int r=0;r<rows && first+(unsigned)r<count;r++) {
            unsigned i=first+(unsigned)r;int y=LIST_Y+r*ROW_H;
            if(i==selected)kg_fill(s,(struct kg_rect){0,y,s.width,ROW_H},0xffaecfe1);
            kg_text(s,8,y+2,entries[i].directory?"DIR":"   ",0xff28668b,all);
            kg_text(s,40,y+2,entries[i].name,0xff182838,all);
        }
    } else {
        unsigned line=0;size_t pos=0;
        while(pos<data_size && line<first)if(data[pos++]=='\n')line++;
        for(int r=0;r<rows && pos<data_size;r++) {
            char text[128];size_t n=0;
            while(pos<data_size && data[pos]!='\n') {
                char c=data[pos++];if(c=='\r')continue;
                if(c=='\t')c=' ';
                if(n+1<sizeof text)text[n++]=c;
            }
            if(pos<data_size)pos++;
            text[n]=0;kg_text(s,8,LIST_Y+r*ROW_H+2,text,0xff182838,all);
        }
    }
    int y=s.height-22;
    kg_fill(s,(struct kg_rect){0,y,s.width,22},0xffc8d7e1);
    char info[96];
    if(status_text[0])snprintf(info,sizeof info,"%s",status_text);
    else if(preview)snprintf(info,sizeof info,"Text preview   Backspace: return");
    else snprintf(info,sizeof info,"%u entries   Enter: open   Backspace: up",count);
    kg_text(s,8,y+3,info,0xff354656,all);
}
static void move_selection(int delta,int rows) {
    if(rows<1)rows=1;
    if(preview) {
        unsigned lines=preview_lines();
        if(delta<0 && first)first--;
        if(delta>0 && first+1<lines)first++;
        return;
    }
    if(!count)return;
    if(delta<0 && selected)selected--;
    if(delta>0 && selected+1<count)selected++;
    if(selected<first)first=selected;
    if(selected>=first+(unsigned)rows)first=selected-(unsigned)rows+1;
}
int main(void) {
#ifdef KILONS_FREETYPE
    (void)kg_font_init("/usr/share/fonts/DejaVuSans.ttf",16);
#endif

    struct kg_surface s={0};struct kg_client c;
    if(kg_app_size(&s,560,380)<0)return 1;
    if(kg_client_open(&c,"Files",s.width,s.height)<0){free(s.pixels);return 1;}
    load_dir();int dirty=1;
    for(;;) {
        if(dirty) {
            draw(s);
            if(kg_client_present(&c,s,(struct kg_rect){0,0,s.width,s.height})<0)break;
            dirty=0;
        }
        struct pollfd p={c.fd,POLLIN,0};
        int n=poll(&p,1,-1);
        if(n<0 && errno==EINTR)continue;
        if(n<0 || (p.revents&(POLLERR|POLLNVAL)))break;
        struct kg_message m;int rc;
        while((rc=kg_client_event(&c,&m))>0) {
            if(m.type==KG_EVENT_CLOSE)goto done;
            if(m.type==KG_EVENT_CONFIGURE && kg_app_size(&s,m.c,m.d)==0)dirty=1;
            int rows=(s.height-LIST_Y-24)/ROW_H;
            if(m.type==KG_EVENT_KEY && m.b) {
                if(m.a==KINPUT_KEY_UP)move_selection(-1,rows);
                else if(m.a==KINPUT_KEY_DOWN)move_selection(1,rows);
                else if(m.a==KINPUT_KEY_ENTER && !preview)open_selected();
                else if(m.a==14)parent();
                dirty=1;
            }
            if(m.type==KG_EVENT_WHEEL && m.c) {
                move_selection(m.c>0?1:-1,rows);dirty=1;
            }
            if(m.type==KG_EVENT_POINTER && (m.d&1) && (m.c&1)) {
                if(m.b>=32 && m.b<62)parent();
                else if(!preview && m.b>=LIST_Y && m.b<LIST_Y+rows*ROW_H) {
                    unsigned i=first+(unsigned)(m.b-LIST_Y)/ROW_H;
                    if(i<count){selected=i;open_selected();}
                }
                dirty=1;
            }
        }
        if(rc<0 || (p.revents&POLLHUP))break;
    }
done:
    kg_client_close(&c);free(s.pixels);return 0;
}
