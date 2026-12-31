#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <unistd.h>
#define CHECK(x) do { if(!(x)) { static const char msg[]="posix24check: FAIL\n"; write(2,msg,sizeof msg-1); return 1; } } while(0)
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdint.h>

int main(void)
{
    char d[5]={'X','X','X','X','X'};
    CHECK(strlcpy(d,"abcdef",0)==6 && d[0]=='X');
    CHECK(strlcpy(d,"abcdef",sizeof d)==6 && !strcmp(d,"abcd"));
    CHECK(strlcat(d,"xyz",sizeof d)==7 && !strcmp(d,"abcd"));
    char unterminated[3]={'a','b','c'};
    CHECK(strlcat(unterminated,"de",3)==5 && unterminated[2]=='c');
    CHECK(strlcpy(d,"a",sizeof d)==1);
    CHECK(strlcat(d,"bc",sizeof d)==3 && !strcmp(d,"abc"));
    char copy[5]={0};
    CHECK(memccpy(copy,"abcd",'c',4)==copy+3 && !memcmp(copy,"abc",3));
    CHECK(!memccpy(copy,"abcd",'z',4));
    const char hay[]={'a',0,'b',0,'c'}, needle[]={0,'b'};
    CHECK(memmem(hay,sizeof hay,needle,sizeof needle)==hay+1);
    CHECK(memmem(hay,sizeof hay,needle,0)==hay);
    CHECK(!memmem(hay,1,needle,sizeof needle));
    wchar_t w[4];
    CHECK(wcslcpy(w,L"abcd",4)==4 && !wcscmp(w,L"abc"));
    CHECK(wcslcat(w,L"xy",4)==5 && !wcscmp(w,L"abc"));
    CHECK(wcslcpy(w,L"a",4)==1 && wcslcat(w,L"b",4)==2 && !wcscmp(w,L"ab"));
    unsigned char *p=malloc(16);
    CHECK(p);p[0]=42;errno=0;
    CHECK(!reallocarray(p,SIZE_MAX,2) && errno==ENOMEM && p[0]==42);
    void *q=reallocarray(p,8,4);CHECK(q);free(q);
    static const char ok[]="posix24check: PASS\n";
    write(1,ok,sizeof ok-1);
    return 0;
}
