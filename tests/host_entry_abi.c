/* Exercise the real crt0 with a kernel-style initial stack on Linux AMD64. */
extern char **environ;

__attribute__((naked,noinline)) static int entry_alignment(void)
{
    __asm__ volatile("mov %rsp,%rax; and $15,%eax; ret");
}

static int equal(const char *a,const char *b)
{
    if(!a || !b)return 0;
    while(*a && *a==*b){a++;b++;}
    return *a==*b;
}

int main(int argc,char **argv)
{
    if(entry_alignment()!=8 || argc!=2 || !equal(argv[1],"argument") ||
       argv[2] || !environ || !equal(environ[0],"KILONS_ENTRY_TEST=ok") ||
       environ[1])return 1;
    return 0;
}
