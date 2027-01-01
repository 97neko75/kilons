/* Exercise the freestanding amd64 routines without interposing on libc. */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
void *kilons_memset(void *,int,size_t);
void *kilons_memcpy(void *,const void *,size_t);
void *kilons_memmove(void *,const void *,size_t);
int main(void) {
    unsigned char a[320],b[320],expected[320];
    for(size_t n=0;n<=256;n++)for(size_t offset=0;offset<16;offset++) {
        memset(a,0x5a,sizeof a);memcpy(expected,a,sizeof a);
        memset(expected+offset,0x123,n);
        assert(kilons_memset(a+offset,0x123,n)==a+offset);
        assert(!memcmp(a,expected,sizeof a));
        for(size_t i=0;i<sizeof b;i++)b[i]=(unsigned char)(i*37);
        memcpy(expected,a,sizeof a);memcpy(expected+offset,b+15-offset,n);
        assert(kilons_memcpy(a+offset,b+15-offset,n)==a+offset);
        assert(!memcmp(a,expected,sizeof a));
        for(int delta=-12;delta<=12;delta++) {
            memcpy(a,b,sizeof a);memcpy(expected,b,sizeof a);
            size_t from=16+(offset%4),to=(size_t)((int)from+delta);
            memmove(expected+to,expected+from,n);
            assert(kilons_memmove(a+to,a+from,n)==a+to);
            assert(!memcmp(a,expected,sizeof a));
        }
    }
    puts("amd64 memory operations: sizes, alignment, guards and overlap PASS");
    return 0;
}
