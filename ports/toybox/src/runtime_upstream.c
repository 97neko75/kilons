/* Extracted from Toybox; see UPSTREAM.md and upstream LICENSE. */
#include "toys.h"
static void (*do_lines_bridge)(char **pline, long len);
static void loopfile_lines_bridge(int fd, char *name) { (void)name; do_lines(fd, '\n', do_lines_bridge); }

/* lib/lib.c: verror_msg */
void verror_msg(char *msg, int err, va_list va)
{
  char *s = ": %s";

  // Exit silently in a pipeline
  if (err != EPIPE) {
    fprintf(stderr, "%s: ", toys.which->name);
    if (msg) vfprintf(stderr, msg, va);
    else s+=2;
    if (err>0) fprintf(stderr, s, strerror(err));
    if (err<0 && CFG_TOYBOX_HELP)
      fprintf(stderr, " (see \"%s --help\")", toys.which->name);
    if (msg || err) putc('\n', stderr);
  }
  if (!toys.exitval) toys.exitval = (toys.which->flags>>24) ? : 1;
}

/* lib/lib.c: error_msg */
void error_msg(char *msg, ...)
{
  va_list va;

  va_start(va, msg);
  verror_msg(msg, 0, va);
  va_end(va);
}

/* lib/lib.c: perror_msg */
void perror_msg(char *msg, ...)
{
  va_list va;

  va_start(va, msg);
  verror_msg(msg, errno, va);
  va_end(va);
}

/* lib/lib.c: error_exit */
void error_exit(char *msg, ...)
{
  va_list va;

  va_start(va, msg);
  verror_msg(msg, 0, va);
  va_end(va);

  xexit();
}

/* lib/lib.c: perror_exit */
void perror_exit(char *msg, ...)
{
  va_list va;

  va_start(va, msg);
  verror_msg(msg, errno, va);
  va_end(va);

  xexit();
}

/* lib/lib.c: help_exit */
void help_exit(char *msg, ...)
{
  va_list va;

  if (!msg) show_help(1);
  else {
    va_start(va, msg);
    verror_msg(msg, -1, va);
    va_end(va);
  }

  xexit();
}

/* lib/lib.c: error_msg_raw */
void error_msg_raw(char *msg)
{
  error_msg("%s", msg);
}

/* lib/lib.c: perror_msg_raw */
void perror_msg_raw(char *msg)
{
  perror_msg("%s", msg);
}

/* lib/lib.c: error_exit_raw */
void error_exit_raw(char *msg)
{
  error_exit("%s", msg);
}

/* lib/lib.c: perror_exit_raw */
void perror_exit_raw(char *msg)
{
  perror_exit("%s", msg);
}

/* lib/lib.c: readall */
ssize_t readall(int fd, void *buf, size_t len)
{
  size_t count = 0;

  while (count<len) {
    int i = read(fd, (char *)buf+count, len-count);
    if (!i) break;
    if (i<0) return i;
    count += i;
  }

  return count;
}

/* lib/lib.c: writeall */
ssize_t writeall(int fd, void *buf, size_t len)
{
  size_t count = 0;

  while (count<len) {
    int i = write(fd, count+(char *)buf, len-count);
    if (i<1) return i;
    count += i;
  }

  return count;
}

/* lib/lib.c: lskip */
off_t lskip(int fd, off_t offset)
{
  off_t cur = lseek(fd, 0, SEEK_CUR);

  if (cur != -1) {
    off_t end = lseek(fd, 0, SEEK_END) - cur;

    if (end > 0 && end < offset) return offset - end;
    end = offset+cur;
    if (end == lseek(fd, end, SEEK_SET)) return 0;
    perror_exit("lseek");
  }

  while (offset>0) {
    int try = offset>sizeof(libbuf) ? sizeof(libbuf) : offset, or;

    or = readall(fd, libbuf, try);
    if (or < 0) perror_exit("lskip to %lld", (long long)offset);
    else offset -= or;
    if (or < try) break;
  }

  return offset;
}

/* lib/lib.c: estrtol */
long long estrtol(char *str, char **end, int base)
{
  errno = 0;

  return strtoll(str, end, base);
}

/* lib/lib.c: xstrtol */
long long xstrtol(char *str, char **end, int base)
{
  long long l = estrtol(str, end, base);

  if (errno) perror_exit_raw(str);

  return l;
}

/* lib/lib.c: atolx */
long long atolx(char *numstr)
{
  char *c = numstr, *suffixes="cwbkmgtpe", *end;
  long long val;

  // exclude octal to avoid confusion
  val = xstrtol(numstr, &c, strstr(numstr, "0x") ? 0 : 10);
  if (c != numstr && *c && (end = strchr(suffixes, tolower(*c)))) {
    int shift = end-suffixes-2;
    ++c;
    if (shift==-1) val *= 2;
    else if (!shift) val *= 512;
    else if (shift>0) {
      if (*c && tolower(*c)=='d') {
        c++;
        while (shift--) val *= 1000;
      } else val *= 1LL<<(shift*10);
    }
  }
  while (isspace(*c)) c++;
  if (c==numstr || *c) error_exit("not integer: %s", numstr);

  return val;
}

/* lib/lib.c: stridx */
int stridx(char *haystack, char needle)
{
  char *off;

  if (!needle) return -1;
  off = strchr(haystack, needle);
  if (!off) return -1;

  return off-haystack;
}

/* lib/lib.c: utf8towc */
int utf8towc(unsigned *wc, char *str, unsigned len)
{
  unsigned result, mask, first;
  char *s, c;

  // fast path ASCII
  if (len && *str<128) return !!(*wc = *str);

  result = first = *(s = str++);
  if (result<0xc2 || result>0xf4) return -1;
  for (mask = 6; (first&0xc0)==0xc0; mask += 5, first <<= 1) {
    if (!--len) return -2;
    if (((c = *(str++))&0xc0) != 0x80) return -1;
    result = (result<<6)|(c&0x3f);
  }
  result &= (1<<mask)-1;
  c = str-s;

  // Avoid overlong encodings
  if (result<(unsigned []){0x80,0x800,0x10000}[c-2]) return -1;

  // Limit unicode so it can't encode anything UTF-16 can't.
  if (result>0x10ffff || (result>=0xd800 && result<=0xdfff)) return -1;
  *wc = result;

  return str-s;
}

/* lib/lib.c: chomp */
char *chomp(char *s)
{
  char *p;

  if (s) for (p = s+strlen(s); p>s && (p[-1]=='\r' || p[-1]=='\n'); *--p = 0);

  return s;
}

/* lib/lib.c: unescape */
int unescape(char c)
{
  return "\0\\\a\b\e\f\n\r\t\v"[1+stridx("\\abefnrtv", c)];
}

/* lib/lib.c: unescape2 */
int unescape2(char *out, char **in, int echo)
{
  int len = 1, idx = **in, i, off = 0;
  char *pp[] = {"0%3o%n"+!echo,"x%2x%n","u%4x%n","U%8x%n"};

  if (!(*out = idx)) return 0;
  ++*in;
  if (idx!='\\' || !*in) return 1;
  if ((idx = *((*in)++)) == 'c') *out = 31&*((*in)++);
  else {
    for (i = 0; i<4; i++) {
      if (!sscanf(*in-1, pp[i], &idx, &off) || !off) continue;
      *in += off-1;
      if (i<2) *out = idx;
      else len = wcrtomb(out, idx, 0);

      break;
    }
    if (i==4) {
      if (-1!=(idx = stridx("\\abeEfnrtv'\"?0", idx)))
        *out = "\\\a\b\e\e\f\n\r\t\v'\"?"[idx];
      else --*in;
    }
  }
  return len;
}

/* lib/lib.c: strend */
char *strend(char *str, char *suffix)
{
  long a = strlen(str), b = strlen(suffix);

  if (a>b && !strcmp(str += a-b, suffix)) return str;

  return 0;
}

/* lib/lib.c: strstart */
int strstart(char **a, char *b)
{
  char *c = *a;

  while (*b && *c == *b) b++, c++;
  if (!*b) *a = c;

  return !*b;
}

/* lib/lib.c: same_file */
int same_file(struct stat *st1, struct stat *st2)
{
  return st1->st_ino==st2->st_ino && st1->st_dev==st2->st_dev;
}

/* lib/lib.c: loopfiles_rw */
void loopfiles_rw(char **argv, int flags, int permissions,
  void (*function)(int fd, char *name))
{
  int fd, failok = !(flags&WARN_ONLY), anyway = flags & LOOPFILES_ANYWAY;

  flags &= ~(WARN_ONLY|LOOPFILES_ANYWAY);

  // If no arguments, read from stdin.
  if (!*argv) function((flags & O_ACCMODE) != O_RDONLY ? 1 : 0, "-");
  else do {
    // Filename "-" means read from stdin.
    // Inability to open a file prints a warning, but doesn't exit.

    if (!strcmp(*argv, "-")) fd = 0;
    else if (0>(fd = xnotstdio(open(*argv, flags, permissions))) && !failok) {
      perror_msg_raw(*argv);
      if (!anyway) continue;
    }
    function(fd, *argv);
    if ((flags & O_CLOEXEC) && fd>0) close(fd);
  } while (*++argv);
}

/* lib/lib.c: loopfiles */
void loopfiles(char **argv, void (*function)(int fd, char *name))
{
  loopfiles_rw(argv, O_RDONLY|O_CLOEXEC|WARN_ONLY, 0, function);
}

/* lib/lib.c: loopfiles_lines */
void loopfiles_lines(char **argv, void (*function)(char **pline, long len))
{
  do_lines_bridge = function;
  // No O_CLOEXEC because we need to call fclose.
  loopfiles_rw(argv, O_RDONLY|WARN_ONLY, 0, loopfile_lines_bridge);
}

/* lib/lib.c: do_lines */
void do_lines(int fd, char delim, void (*call)(char **pline, long len))
{
  FILE *fp = fd ? xfdopen(fd, "r") : stdin;

  for (;;) {
    char *line = 0;
    size_t capacity = 0;
    ssize_t len = getdelim(&line, &capacity, delim, fp);
    if (len > 0) {
      call(&line, len);
      if (line == (void *)1) break;
      free(line);
    } else break;
  }
  call(0, 0);

  if (fd) fclose(fp);
}

/* lib/lib.c: base64_init */
void base64_init(char *p)
{
  int i;

  for (i = 'A'; i != ':'; i++) {
    if (i == 'Z'+1) i = 'a';
    if (i == 'z'+1) i = '0';
    *(p++) = i;
  }
  *(p++) = '+';
  *(p++) = '/';
}

/* lib/xwrap.c: _xexit */
void _xexit(void)
{
  if (toys.rebound) siglongjmp(*toys.rebound, 1);

  _exit(toys.exitval);
}

/* lib/xwrap.c: xexit */
void xexit(void)
{
  // Call toys.xexit functions in reverse order added.
  while (toys.xexit) {
    struct arg_list *al = llist_pop(&toys.xexit);

    // typecast xexit->arg to a function pointer, then call it using invalid
    // signal 0 to let signal handlers tell actual signal from regular exit.
    ((void (*)(int))(al->arg))(0);

    free(al);
  }
  if (fflush(0) || ferror(stdout)) if (!toys.exitval) perror_msg("write");
  _xexit();
}

/* lib/xwrap.c: xmalloc */
void *xmalloc(long size)
{
  void *ret;
  if (size<0 || !(ret = malloc(size))) error_exit("xmalloc(%ld)", (long)size);

  return ret;
}

/* lib/xwrap.c: xzalloc */
void *xzalloc(long size)
{
  return memset(xmalloc(size), 0, size);
}

/* lib/xwrap.c: xrealloc */
void *xrealloc(void *ptr, long size)
{
  if (size<0 || !(ptr = realloc(ptr, size))) error_exit("xrealloc %ld", size);

  return ptr;
}

/* lib/xwrap.c: xstrndup */
char *xstrndup(char *s, long size)
{
  char *ret;

  if (size<0 ||!(ret = strndup(s, size))) error_exit("xstrndup");

  return ret;
}

/* lib/xwrap.c: xstrdup */
char *xstrdup(char *s)
{
  long len = strlen(s);
  char *c = xmalloc(++len);

  memcpy(c, s, len);

  return c;
}

/* lib/xwrap.c: xferror */
void xferror(FILE *fp)
{
  if (ferror(fp)) perror_exit(fp==stdout ? "stdout" : "write");
}

/* lib/xwrap.c: xprintf */
void xprintf(char *format, ...)
{
  va_list va;
  va_start(va, format);

  vprintf(format, va);
  va_end(va);

  xferror(stdout);
}

/* lib/xwrap.c: xputsl */
void xputsl(char *s, int len)
{
  fwrite(s, 1, len, stdout);
  fflush(stdout);
  xferror(stdout);
}

/* lib/xwrap.c: xputsn */
void xputsn(char *s)
{
  xputsl(s, strlen(s));
}

/* lib/xwrap.c: xputs */
void xputs(char *s)
{
  puts(s);
  xferror(stdout);
}

/* lib/xwrap.c: xputc */
void xputc(char c)
{
  fputc(c, stdout);
  xferror(stdout);
}

/* lib/xwrap.c: xnotstdio */
int xnotstdio(int fd)
{
  if (fd<0) return fd;

  while (fd<3) {
    int fd2 = xdup(fd);

    close(fd);
    xopen_stdio("/dev/null", O_RDWR);
    fd = fd2;
  }

  return fd;
}

/* lib/xwrap.c: xdup */
int xdup(int fd)
{
  if (fd != -1) {
    fd = dup(fd);
    if (fd == -1) perror_exit("xdup");
  }
  return fd;
}

/* lib/xwrap.c: xopen_stdio */
int xopen_stdio(char *path, int flags)
{
  return xcreate_stdio(path, flags, 0);
}

/* lib/xwrap.c: xcreate_stdio */
int xcreate_stdio(char *path, int flags, int mode)
{
  int fd = open(path, (flags^O_CLOEXEC)&~WARN_ONLY, mode);

  if (fd == -1) ((flags&WARN_ONLY) ? perror_msg_raw : perror_exit_raw)(path);
  return fd;
}

/* lib/xwrap.c: xfdopen */
FILE *xfdopen(int fd, char *mode)
{
  FILE *f = fdopen(fd, mode);

  if (!f) perror_exit("xfdopen");

  return f;
}

/* lib/xwrap.c: xfopen */
FILE *xfopen(char *path, char *mode)
{
  FILE *f = fopen(path, mode);
  if (!f) perror_exit("No file %s", path);
  return f;
}

/* lib/xwrap.c: xread */
size_t xread(int fd, void *buf, size_t len)
{
  ssize_t ret = read(fd, buf, len);
  if (ret < 0) perror_exit("xread");

  return ret;
}

/* lib/xwrap.c: xwrite */
void xwrite(int fd, void *buf, size_t len)
{
  if (len != writeall(fd, buf, len)) perror_exit("xwrite");
}

/* lib/xwrap.c: xparsetime */
long xparsetime(char *arg, long zeroes, long *fraction)
{
  long l, fr = 0, mask = 1;
  char *end;

  if (*arg != '.' && !isdigit(*arg)) error_exit("Not a number '%s'", arg);
  l = strtoul(arg, &end, 10);
  if (*end == '.') {
    end++;
    while (zeroes--) {
      fr *= 10;
      mask *= 10;
      if (isdigit(*end)) fr += *end++-'0';
    }
    while (isdigit(*end)) end++;
  }

  // Parse suffix
  if (*end) {
    int ismhd[]={1,60,3600,86400}, i = stridx("smhd", *end);

    if (i == -1 || *(end+1)) error_exit("Unknown suffix '%s'", end);
    l *= ismhd[i];
    fr *= ismhd[i];
    l += fr/mask;
    fr %= mask;
  }
  if (fraction) *fraction = fr;

  return l;
}

/* lib/xwrap.c: xparsetimespec */
void xparsetimespec(char *arg, struct timespec *ts)
{
  ts->tv_sec = xparsetime(arg, 9, &ts->tv_nsec);
}

/* lib/xwrap.c: xsignal_flags */
void xsignal_flags(int signal, void *handler, int flags)
{
  struct sigaction *sa = (void *)libbuf;

  memset(sa, 0, sizeof(struct sigaction));
  sa->sa_handler = handler;
  sa->sa_flags = flags;

  if (sigaction(signal, sa, 0)) perror_exit("xsignal %d", signal);
}

/* lib/xwrap.c: xsignal */
void xsignal(int signal, void *handler)
{
  xsignal_flags(signal, handler, 0);
}

/* lib/xwrap.c: xgetdelim */
char *xgetdelim(FILE *fp, int delim)
{
  char *new = 0;
  size_t len = 0;
  long ll;

  errno = 0;
  if (1>(ll = getdelim(&new, &len, delim, fp))) {
    if (errno && errno != EINTR) perror_msg("getline");
    free(new);
    new = 0;
  }

  return new;
}

/* lib/xwrap.c: xgetline */
char *xgetline(FILE *fp)
{
  return chomp(xgetdelim(fp, '\n'));
}

long long xparsemillitime(char *arg)
{
  long l, ll;

  l = xparsetime(arg, 3, &ll);

  return (l*1000LL)+ll;
}

void xclose(int fd)
{
  if (fd != -1 && close(fd)) perror_exit("xclose");
}
