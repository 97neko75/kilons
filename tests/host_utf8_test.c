#include <assert.h>
#include <errno.h>
#include <langinfo.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <stdio.h>

_Thread_local int errno;
/* The hosted conversion test does not use target FILE streams. */
int kilons_unget_bytes(const unsigned char *p,size_t n,FILE *f)
{ (void)p;(void)n;(void)f;return -1; }

int main(void)
{
    wchar_t wc=0,out[16]={0};
    mbstate_t state=0;
    char bytes[16]={0};
    assert(!strcmp(setlocale(LC_ALL,NULL),"C"));
    assert(mbrtowc(&wc,"\xc3\xa9",2,&state)==(size_t)-1 && errno==EILSEQ);
    assert(!strcmp(setlocale(LC_CTYPE,"C.UTF-8"),"C.UTF-8"));
    assert(MB_CUR_MAX==4 && !strcmp(nl_langinfo(CODESET),"UTF-8"));
    assert(iswalpha(0x4e2d) && iswalpha(0x00e9) && towupper(0x00e9)==0x00c9);
    assert(iswspace(0x3000) && wcwidth(0x4e2d)==2 && wcwidth(0x0301)==0);
    assert(wcwidth(0x1f30d)==2 && wcwidth(0x1f)==-1);
    assert(mbrtowc(&wc,"\xf0\x9f",2,&state)==(size_t)-2 && !mbsinit(&state));
    assert(mbrtowc(&wc,"\x8c\x8d",2,&state)==2 && wc==0x1f30d && mbsinit(&state));
    assert(wcrtomb(bytes,wc,&state)==4 && !memcmp(bytes,"\xf0\x9f\x8c\x8d",4));
    const char *bad[]={"\xc0\xaf","\xed\xa0\x80","\xf4\x90\x80\x80","\xe2X","\x80"};
    for(unsigned i=0;i<sizeof bad/sizeof *bad;i++) {
        state=0;errno=0;
        assert(mbrtowc(&wc,bad[i],4,&state)==(size_t)-1 && errno==EILSEQ && mbsinit(&state));
    }
    const char *src="A\xe4\xb8\xad\xf0\x9f\x8c\x8d";
    const char *p=src;state=0;
    assert(mbsrtowcs(NULL,&p,0,&state)==3 && p==src);
    assert(mbsrtowcs(out,&p,2,&state)==2 && *p==(char)0xf0 && out[1]==0x4e2d);
    assert(mbsrtowcs(out+2,&p,2,&state)==1 && !p && out[2]==0x1f30d && !out[3]);
    const wchar_t *wide=out,*q=wide;
    assert(wcsrtombs(NULL,&q,0,&state)==8 && q==wide);
    assert(wcsrtombs(bytes,&q,3,&state)==1 && q==wide+1);
    assert(wcsrtombs(bytes+1,&q,15,&state)==7 && !q && !strcmp(bytes,src));
    wchar_t formatted[16];
    assert(swprintf(formatted,16,L"%ls:%d",L"中文",42)==5);
    assert(!wcscmp(formatted,L"中文:42"));
    assert(swprintf(formatted,3,L"%ls",L"中文")==2);
    assert(swprintf(formatted,2,L"%ls",L"中文")<0);
    assert(snprintf(bytes,sizeof bytes,"%.4ls",L"中日")==3);
    assert(!strcmp(bytes,"中"));
    locale_t c=newlocale(LC_ALL_MASK,"C",(locale_t)0);
    locale_t u=newlocale(LC_CTYPE_MASK,"C.UTF-8",(locale_t)0);
    assert(c && u && !strcmp(nl_langinfo_l(CODESET,c),"ANSI_X3.4-1968"));
    assert(!strcmp(nl_langinfo_l(CODESET,u),"UTF-8"));
    assert(uselocale(c)==LC_GLOBAL_LOCALE && MB_CUR_MAX==1);
    assert(!iswalpha(0x4e2d) && iswalpha_l(0x4e2d,u) && !iswalpha_l(0x4e2d,c));
    assert(towlower_l(0x00c9,u)==0x00e9 && towlower_l(0x00c9,c)==0x00c9);
    locale_t duplicate=duplocale(c);assert(duplicate);
    assert(uselocale(u)==c && MB_CUR_MAX==4);
    assert(uselocale(LC_GLOBAL_LOCALE)==u);
    freelocale(duplicate);freelocale(c);freelocale(u);
    assert(!setlocale(LC_ALL,"invalid"));
    assert(!strcmp(setlocale(LC_ALL,"C"),"C") && MB_CUR_MAX==1);
    puts("C/UTF-8 locale, restartable conversions and invalid sequences PASS");
    return 0;
}
