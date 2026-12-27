#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Each stream owns its descriptor. The shared descriptor offset is
 * adjusted when buffered input is discarded or its logical position queried. */
struct kilons_file {
    struct kilons_file *next;
    int fd,readable,writable,eof,error,ungot,buffering,owned,last,orientation;
    unsigned char *buffer;
    unsigned char extra[3];
    unsigned extra_count;
    size_t length,used,capacity;
};

enum { READING=1, WRITING };
static struct kilons_file initial[]={
    {.fd=0,.readable=1,.ungot=EOF,.buffering=_IOFBF},
    {.fd=1,.writable=1,.ungot=EOF,.buffering=_IOLBF},
    {.fd=2,.writable=1,.ungot=EOF,.buffering=_IONBF},
};
FILE *stdin=&initial[0],*stdout=&initial[1],*stderr=&initial[2];
static FILE *opened;

int fwide(FILE *stream, int mode)
{
    if (!stream) { errno = EINVAL; return 0; }
    if (!stream->orientation && mode) stream->orientation = mode > 0 ? 1 : -1;
    return stream->orientation;
}

static int stream_error(FILE *stream,int error)
{
    stream->error=1;
    errno=error;
    return EOF;
}

static int stream_mode(const char *mode,int *flags)
{
    switch(*mode) {
    case 'r':*flags=O_RDONLY;break;
    case 'w':*flags=O_WRONLY|O_CREAT|O_TRUNC;break;
    case 'a':*flags=O_WRONLY|O_CREAT|O_APPEND;break;
    default:errno=EINVAL;return -1;
    }
    int seen_b=0,seen_x=0,seen_plus=0;
    for(const char *p=mode+1;*p;p++) {
        if(*p=='b' && !seen_b++)continue;
        if(*p=='+' && !seen_plus++) {
            *flags=(*flags&~O_ACCMODE)|O_RDWR;
            continue;
        }
        if(*p=='x' && *mode=='w' && !seen_x++){*flags|=O_EXCL;continue;}
        errno=EINVAL;
        return -1;
    }
    return 0;
}

static FILE *new_stream(int fd,int flags)
{
    FILE *stream=malloc(sizeof *stream);
    if(!stream)return NULL;
    *stream=(FILE){.next=opened,.fd=fd,.ungot=EOF,.buffering=_IOFBF,
                   .readable=(flags&O_ACCMODE)!=O_WRONLY,.writable=(flags&O_ACCMODE)!=O_RDONLY};
    opened=stream;
    return stream;
}

FILE *fopen(const char *restrict path,const char *restrict mode)
{
    int flags;
    if(stream_mode(mode,&flags)<0)return NULL;
    int fd=open(path,flags,0666);
    if(fd<0)return NULL;
    FILE *stream=new_stream(fd,flags);
    if(!stream){int saved=errno;close(fd);errno=saved;}
    return stream;
}

FILE *fdopen(int fd,const char *mode)
{
    int flags;
    if(stream_mode(mode,&flags)<0)return NULL;
    int current=fcntl(fd,F_GETFL);
    if(current<0)return NULL;
    int requested=flags&O_ACCMODE,access_mode=current&O_ACCMODE;
    if((requested==O_RDWR && access_mode!=O_RDWR) ||
       (requested==O_RDONLY && access_mode==O_WRONLY) ||
       (requested==O_WRONLY && access_mode==O_RDONLY)) {
        errno=EINVAL;
        return NULL;
    }
    FILE *stream=new_stream(fd,flags);
    if(stream && (flags&O_APPEND) && fcntl(fd,F_SETFL,current|O_APPEND)<0) {
        int saved=errno;
        opened=stream->next;
        free(stream);
        errno=saved;
        return NULL;
    }
    return stream;
}

static size_t unread(FILE *stream)
{
    return stream->length-stream->used+(stream->ungot!=EOF)+stream->extra_count;
}

static void ensure_buffer(FILE *stream)
{
    if(stream->buffer || stream->buffering==_IONBF)return;
    if(!stream->capacity)stream->capacity=BUFSIZ;
    int saved=errno;
    stream->buffer=malloc(stream->capacity);
    if(stream->buffer)stream->owned=1;
    else stream->buffering=_IONBF;
    errno=saved;
}

static size_t write_bytes(FILE *stream,const unsigned char *buf,size_t count)
{
    size_t used=0;
    while(used<count) {
        ssize_t n=write(stream->fd,buf+used,count-used);
        if(n<0) {
            if(errno==EINTR)continue;
            stream->error=1;
            break;
        }
        if(n==0){stream_error(stream,EIO);break;}
        used+=(size_t)n;
    }
    return used;
}

static int flush_output(FILE *stream)
{
    size_t written=write_bytes(stream,stream->buffer,stream->length);
    if(written==stream->length){stream->length=0;return 0;}
    stream->length-=written;
    memmove(stream->buffer,stream->buffer+written,stream->length);
    return EOF;
}

int fflush(FILE *stream)
{
    if(!stream) {
        int status=0;
        for(unsigned i=0;i<sizeof initial/sizeof initial[0];i++)
            if(initial[i].last==WRITING && fflush(&initial[i])==EOF)status=EOF;
        for(FILE *p=opened;p;p=p->next)
            if(p->last==WRITING && fflush(p)==EOF)status=EOF;
        return status;
    }
    if(stream->fd<0)return stream_error(stream,EBADF);
    if(stream->last==WRITING)return flush_output(stream);
    if(stream->last==READING && unread(stream)) {
        int saved=errno;
        if(lseek(stream->fd,-(off_t)unread(stream),SEEK_CUR)<0) {
            if(errno!=ESPIPE)return stream_error(stream,errno);
            errno=saved;
            return 0;
        }
        stream->length=stream->used=0;
        stream->ungot=EOF;stream->extra_count=0;
    }
    return 0;
}

int fclose(FILE *stream)
{
    if(stream->fd<0)return stream_error(stream,EBADF);
    int rc=stream->last==WRITING?fflush(stream):0,previous=errno;
    if(close(stream->fd)<0 && !rc){rc=EOF;previous=errno;}
    if(stream->owned)free(stream->buffer);
    FILE **link=&opened;
    while(*link && *link!=stream)link=&(*link)->next;
    if(*link){*link=stream->next;free(stream);}
    else *stream=(FILE){.fd=-1,.ungot=EOF};
    if(rc)errno=previous;
    return rc;
}

int fileno(FILE *stream)
{
    if(stream->fd<0)errno=EBADF;
    return stream->fd;
}

void clearerr(FILE *stream) { stream->eof=stream->error=0; }
int feof(FILE *stream) { return stream->eof; }
int ferror(FILE *stream) { return stream->error; }

int setvbuf(FILE *restrict stream,char *restrict buffer,int mode,size_t size)
{
    if(stream->last || stream->fd<0 ||
       (mode!=_IOFBF && mode!=_IOLBF && mode!=_IONBF)) {
        errno=EINVAL;
        return -1;
    }
    if(stream->owned)free(stream->buffer);
    stream->owned=0;
    stream->buffering=mode;
    stream->buffer=(mode==_IONBF || !size)?NULL:(unsigned char *)buffer;
    stream->capacity=mode==_IONBF?0:size;
    return 0;
}

void setbuf(FILE *restrict stream,char *restrict buffer)
{
    (void)setvbuf(stream,buffer,buffer?_IOFBF:_IONBF,BUFSIZ);
}

static int prepare(FILE *stream,int direction)
{
    if(stream->fd<0 || (direction==READING?!stream->readable:!stream->writable))
        return stream_error(stream,EBADF);
    if(stream->last && stream->last!=direction) {
        if(fflush(stream)==EOF)return EOF;
        stream->length=stream->used=0;
        stream->ungot=EOF;stream->extra_count=0;
    }
    stream->last=direction;
    ensure_buffer(stream);
    return 0;
}

static ssize_t read_bytes(FILE *stream,unsigned char *buffer,size_t wanted)
{
    ssize_t n;
    do {n=read(stream->fd,buffer,wanted);}while(n<0 && errno==EINTR);
    if(n<0)stream->error=1;
    else if(!n)stream->eof=1;
    return n;
}

size_t fread(void *restrict dst,size_t size,size_t count,FILE *restrict stream)
{
    if(stream && !stream->orientation)stream->orientation=-1;
    if(!size || !count)return 0;
    if(count>SIZE_MAX/size){stream_error(stream,EOVERFLOW);return 0;}
    if(prepare(stream,READING)==EOF || stream->eof)return 0;
    unsigned char *out=dst;
    size_t wanted=size*count,done=0;
    if(stream->ungot!=EOF){out[done++]=(unsigned char)stream->ungot;stream->ungot=EOF;}
    while(done<wanted && stream->extra_count)out[done++]=stream->extra[--stream->extra_count];
    while(done<wanted) {
        if(stream->used<stream->length) {
            size_t available=stream->length-stream->used;
            size_t take=available<wanted-done?available:wanted-done;
            memcpy(out+done,stream->buffer+stream->used,take);
            stream->used+=take;
            done+=take;
            continue;
        }
        stream->length=stream->used=0;
        if(!stream->buffer || wanted-done>=stream->capacity) {
            size_t request=wanted-done;
            if(request>SSIZE_MAX)request=SSIZE_MAX;
            ssize_t n=read_bytes(stream,out+done,request);
            if(n<=0)break;
            done+=(size_t)n;
        } else {
            ssize_t n=read_bytes(stream,stream->buffer,stream->capacity);
            if(n<=0)break;
            stream->length=(size_t)n;
        }
    }
    return done/size;
}

size_t fwrite(const void *restrict src,size_t size,size_t count,FILE *restrict stream)
{
    if(stream && !stream->orientation)stream->orientation=-1;
    if(!size || !count)return 0;
    if(count>SIZE_MAX/size){stream_error(stream,EOVERFLOW);return 0;}
    if(prepare(stream,WRITING)==EOF)return 0;
    const unsigned char *in=src;
    size_t wanted=size*count,done=0;
    if(!stream->buffer)return write_bytes(stream,in,wanted)/size;
    while(done<wanted) {
        if(stream->length==stream->capacity && flush_output(stream)==EOF)break;
        size_t take=stream->capacity-stream->length;
        if(take>wanted-done)take=wanted-done;
        const unsigned char *newline=stream->buffering==_IOLBF?memchr(in+done,'\n',take):NULL;
        if(newline)take=(size_t)(newline-(in+done))+1;
        memcpy(stream->buffer+stream->length,in+done,take);
        stream->length+=take;
        done+=take;
        if((newline || stream->length==stream->capacity) && flush_output(stream)==EOF)
            return (done-take)/size;
    }
    return done/size;
}

int fgetc(FILE *stream)
{
    unsigned char value;
    return fread(&value,1,1,stream)==1?value:EOF;
}

int getc(FILE *stream) { return fgetc(stream); }
int getchar(void) { return fgetc(stdin); }

int ungetc(int value,FILE *stream)
{
    if(value==EOF || stream->ungot!=EOF || stream->extra_count || prepare(stream,READING)==EOF)return EOF;
    stream->ungot=(unsigned char)value;
    stream->eof=0;
    return stream->ungot;
}

/* Push back one encoded wide character as a unit. */
int kilons_unget_bytes(const unsigned char *bytes,size_t n,FILE *stream)
{
    if(!stream || !n || n>4 || stream->ungot!=EOF || stream->extra_count ||
       prepare(stream,READING)==EOF)return -1;
    stream->ungot=bytes[0];stream->extra_count=(unsigned)n-1;
    for(size_t i=1;i<n;i++)stream->extra[n-1-i]=bytes[i];
    stream->eof=0;return 0;
}

char *fgets(char *restrict buf,int size,FILE *restrict stream)
{
    if(size<=0)return NULL;
    int i=0;
    while(i<size-1) {
        int c=fgetc(stream);
        if(c==EOF){if(!i || ferror(stream))return NULL;break;}
        buf[i++]=(char)c;
        if(c=='\n')break;
    }
    buf[i]=0;
    return buf;
}

int fputc(int value,FILE *stream)
{
    unsigned char c=(unsigned char)value;
    return fwrite(&c,1,1,stream)==1?c:EOF;
}

int putc(int value,FILE *stream) { return fputc(value,stream); }
int putchar(int value) { return fputc(value,stdout); }

int fputs(const char *restrict data,FILE *restrict stream)
{
    size_t n=strlen(data);
    return fwrite(data,1,n,stream)==n?0:EOF;
}

int puts(const char *data)
{
    return fputs(data,stdout)==EOF || fputc('\n',stdout)==EOF?EOF:0;
}

off_t ftello(FILE *stream)
{
    off_t at=lseek(stream->fd,0,SEEK_CUR);
    if(at<0)return at;
    if(stream->last==READING)at-=(off_t)unread(stream);
    if(stream->last==WRITING) {
        int flags=fcntl(stream->fd,F_GETFL);
        if(flags<0)return -1;
        if(stream->length && (flags&O_APPEND)) {
            struct stat info;
            if(fstat(stream->fd,&info)<0)return -1;
            at=info.st_size;
        }
        if((uint64_t)stream->length>(uint64_t)(LONG_MAX-at)){errno=EOVERFLOW;return -1;}
        at+=(off_t)stream->length;
    }
    return at;
}

long ftell(FILE *stream) { return ftello(stream); }

int fseeko(FILE *stream,off_t offset,int origin)
{
    if(stream->last==WRITING && fflush(stream)==EOF)return -1;
    if(stream->last==READING && origin==SEEK_CUR) {
        off_t back=(off_t)unread(stream);
        if(offset<LONG_MIN+back){errno=EOVERFLOW;return -1;}
        offset-=back;
    }
    if(lseek(stream->fd,offset,origin)<0)return -1;
    stream->eof=0;
    stream->length=stream->used=0;
    stream->ungot=EOF;stream->extra_count=0;
    stream->last=0;
    return 0;
}

int fseek(FILE *stream,long offset,int origin) { return fseeko(stream,offset,origin); }

int fgetpos(FILE *restrict stream,fpos_t *restrict pos)
{
    off_t at=ftello(stream);
    if(at<0)return -1;
    *pos=at;
    return 0;
}

int fsetpos(FILE *stream,const fpos_t *pos) { return fseeko(stream,*pos,SEEK_SET); }
void rewind(FILE *stream) { (void)fseeko(stream,0,SEEK_SET);clearerr(stream); }

ssize_t getdelim(char **restrict line,size_t *restrict capacity,int delimiter,FILE *restrict stream)
{
    if(!line || !capacity){errno=EINVAL;return -1;}
    if(!*line)*capacity=0;
    size_t length=0;
    for(;;) {
        int c=fgetc(stream);
        if(c==EOF) {
            if(!length || ferror(stream))return -1;
            break;
        }
        if(length>=(size_t)SSIZE_MAX){errno=EOVERFLOW;return -1;}
        if(*capacity<length+2) {
            size_t want=*capacity>32?*capacity:32;
            if(want<=SIZE_MAX/2)want*=2;
            if(want<length+2)want=length+2;
            char *next=realloc(*line,want);
            if(!next)return -1;
            *line=next;
            *capacity=want;
        }
        (*line)[length++]=(char)c;
        if(c==(unsigned char)delimiter)break;
    }
    (*line)[length]=0;
    return (ssize_t)length;
}

ssize_t getline(char **restrict line,size_t *restrict capacity,FILE *restrict stream)
{
    return getdelim(line,capacity,'\n',stream);
}

void perror(const char *message)
{
    int saved=errno;
    if(message && *message){fputs(message,stderr);fputs(": ",stderr);}
    fputs(strerror(saved),stderr);
    fputc('\n',stderr);
    errno=saved;
}

FILE *tmpfile(void)
{
    char path[]="/tmp/stream-XXXXXX";
    int fd=mkstemp(path);
    if(fd<0)return NULL;
    FILE *out=unlink(path)<0?NULL:fdopen(fd,"w+");
    if(!out){int saved=errno;close(fd);errno=saved;}
    return out;
}
