/* Compare AMD64 x87 conversions with the host C library. The host library
 * is resolved explicitly because the target libc is linked into this test. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
_Thread_local int errno;
extern void *dlopen(const char *,int);
extern void *dlsym(void *,const char *);
static uint64_t random_state=0x59e7ad934158df21ULL;
static uint64_t next_random(void)
{
    random_state^=random_state<<13;random_state^=random_state>>7;random_state^=random_state<<17;
    return random_state;
}
int main(void)
{
    void *lib=dlopen("libc.so.6",2);
    assert(lib);
    int (*host_format)(char *,size_t,const char *,...)=dlsym(lib,"snprintf");
    long double (*host_parse)(const char *,char **)=dlsym(lib,"strtold");
    assert(host_format && host_parse);
    const char *formats[]={"%.*Le","%.*Lf","%.*Lg","%.*La"};
    for(unsigned i=0;i<160;i++) {
        union {long double f;unsigned char bytes[16];} x={0};
        uint64_t sig=next_random()|1ULL<<63;
        unsigned exponent=(i<4? (i%2?32760U:1U):16383U+(unsigned)(next_random()%2001)-1000U);
        for(unsigned j=0;j<8;j++)x.bytes[j]=(unsigned char)(sig>>(8*j));
        x.bytes[8]=(unsigned char)exponent;x.bytes[9]=(unsigned char)(exponent>>8);
        for(unsigned f=0;f<4;f++){
            char actual[6000],expected[6000];
            int precision=(int)(next_random()%23);
            int a=snprintf(actual,sizeof actual,formats[f],precision,x.f);
            int b=host_format(expected,sizeof expected,formats[f],precision,x.f);
            assert(a>=0 && b>=0 && a<(int)sizeof actual && b<(int)sizeof expected);
            if(f==3) {
                /* The x87 hex leading digit convention may differ. */
                if(host_parse(actual,NULL)!=host_parse(expected,NULL)) {
                    fprintf(stderr,"Hex mismatch precision %d: %s / %s\n",precision,actual,expected);
                    return 1;
                }
            } else if(strcmp(actual,expected)) {
                fprintf(stderr,"Mismatch format %s precision %d: %.80s / %.80s\n",
                        formats[f],precision,actual,expected);
                return 1;
            }
            assert(strtold(expected,NULL)==host_parse(expected,NULL));
        }
    }
    puts("AMD64 extended precision differential conversions PASS");
    return 0;
}
int kilons_unget_bytes(const unsigned char *p,size_t n,FILE *f)
{(void)p;(void)n;(void)f;return -1;}
