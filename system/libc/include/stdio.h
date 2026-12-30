#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_STDIO_H
#define KILONS_STDIO_H

#include <stdarg.h>
#include <stddef.h>
#include <sys/types.h>

typedef struct kilons_file FILE;
typedef off_t fpos_t;
#define EOF (-1)
#define BUFSIZ 1024
#define FOPEN_MAX 64
#define FILENAME_MAX 256
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define _IOFBF 0
#define _IOLBF 1
#define _IONBF 2

extern FILE *stdin,*stdout,*stderr;

FILE *popen(const char *,const char *);
int pclose(FILE *);
FILE *fopen(const char *__restrict,const char *__restrict);
FILE *fdopen(int,const char *);
FILE *freopen(const char *__restrict,const char *__restrict,FILE *__restrict);
FILE *fmemopen(void *,size_t,const char *);
FILE *open_memstream(char **,size_t *);
void flockfile(FILE *);
int ftrylockfile(FILE *);
void funlockfile(FILE *);
int getc_unlocked(FILE *);
int getchar_unlocked(void);
int putc_unlocked(int,FILE *);
int putchar_unlocked(int);
size_t fread_unlocked(void *__restrict,size_t,size_t,FILE *__restrict);
size_t fwrite_unlocked(const void *__restrict,size_t,size_t,FILE *__restrict);
int vasprintf(char **__restrict,const char *__restrict,va_list);
int asprintf(char **__restrict,const char *__restrict,...);
char *ctermid(char *);
int fclose(FILE *);
int fflush(FILE *);
int fileno(FILE *);
void clearerr(FILE *);
int feof(FILE *);
int ferror(FILE *);
size_t fread(void *__restrict,size_t,size_t,FILE *__restrict);
size_t fwrite(const void *__restrict,size_t,size_t,FILE *__restrict);
int fgetc(FILE *);
int getc(FILE *);
int getchar(void);
int ungetc(int,FILE *);
char *fgets(char *__restrict,int,FILE *__restrict);
int fputc(int,FILE *);
int putc(int,FILE *);
int putchar(int);
int fputs(const char *__restrict,FILE *__restrict);
int puts(const char *);
int fseek(FILE *,long,int);
long ftell(FILE *);
int fseeko(FILE *,off_t,int);
off_t ftello(FILE *);
int fgetpos(FILE *__restrict,fpos_t *__restrict);
int fsetpos(FILE *,const fpos_t *);
void rewind(FILE *);
void setbuf(FILE *__restrict,char *__restrict);
int setvbuf(FILE *__restrict,char *__restrict,int,size_t);
ssize_t getdelim(char **__restrict,size_t *__restrict,int,FILE *__restrict);
ssize_t getline(char **__restrict,size_t *__restrict,FILE *__restrict);

int printf(const char *__restrict,...);
int fprintf(FILE *__restrict,const char *__restrict,...);
int vprintf(const char *__restrict,va_list);
int vfprintf(FILE *__restrict,const char *__restrict,va_list);
int dprintf(int,const char *__restrict,...);
int vdprintf(int,const char *__restrict,va_list);
int sprintf(char *__restrict,const char *__restrict,...);
int vsprintf(char *__restrict,const char *__restrict,va_list);
int snprintf(char *__restrict,size_t,const char *__restrict,...);
int vsnprintf(char *__restrict,size_t,const char *__restrict,va_list);
FILE *tmpfile(void);
int scanf(const char *__restrict,...);
int fscanf(FILE *__restrict,const char *__restrict,...);
int sscanf(const char *__restrict,const char *__restrict,...);
int vscanf(const char *__restrict,va_list);
int vfscanf(FILE *__restrict,const char *__restrict,va_list);
int vsscanf(const char *__restrict,const char *__restrict,va_list);
void perror(const char *);

int rename(const char *,const char *);
int renameat(int,const char *,int,const char *);
int remove(const char *);

#endif

#ifdef __cplusplus
}
#endif
