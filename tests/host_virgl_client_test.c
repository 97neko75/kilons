/* Host-side device model for the userspace virgl client. */
#include "../system/gui/virgl_client.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <unistd.h>

enum { MOCK_FD=42, MAX_EVENTS=64 };
static int opened,open_error,close_error,cap_mode,fake_pid=123;
static unsigned calls[8],closes,fail_op,fail_call;
static int fail_errno;
static struct { uint8_t *data; size_t size; } resources[10];
static struct { unsigned op,id,offset,size; } chunks[MAX_EVENTS];
static struct kgpu_submit batches[8];
static unsigned chunk_count,batch_count;

pid_t __wrap_getpid(void) {return (pid_t)fake_pid;}
int __wrap_open(const char *path,int flags,...) {
    assert(path && !strcmp(path,"/dev/gpu0"));
    assert((flags&O_ACCMODE)==O_RDWR && (flags&O_CLOEXEC));
    assert(!opened);
    if(open_error){errno=open_error;return -1;}
    opened=1;
    return MOCK_FD;
}
int __wrap_close(int fd) {
    assert(fd==MOCK_FD && opened);
    opened=0;closes++;
    for(unsigned i=2;i<10;i++) {
        free(resources[i].data);
        resources[i].data=NULL;resources[i].size=0;
    }
    if(close_error){errno=close_error;return -1;}
    return 0;
}
int __wrap_ioctl(int fd,unsigned long op,...) {
    assert(fd==MOCK_FD && opened && op>=KGPU_GET_CAPS && op<=KGPU_WRITE);
    unsigned index=(unsigned)(op-KGPU_GET_CAPS)+1U;
    assert(index>=1 && index<=7);
    calls[index]++;
    if(fail_op==op && calls[index]==fail_call){errno=fail_errno;return -1;}
    va_list ap;va_start(ap,op);void *arg=va_arg(ap,void *);va_end(ap);
    assert(arg);
    if(op==KGPU_GET_CAPS) {
        struct kgpu_caps *c=arg;
        memset(c,0,sizeof *c);c->id=1;c->version=3;c->size=4;c->data[0]=77;
        if(cap_mode==1)c->size=0;
        if(cap_mode==2)c->size=KGPU_CAP_BYTES+1U;
        if(cap_mode==3)c->id=0;
    } else if(op==KGPU_CREATE_TEXTURE) {
        struct kgpu_texture *r=arg;
        assert(r->id>=2 && r->id<10 && !resources[r->id].data);
        size_t size=r->format==KGPU_BUFFER?r->width:(size_t)r->width*r->height*4U;
        resources[r->id].data=calloc(1,size);
        assert(resources[r->id].data);
        resources[r->id].size=size;
    } else if(op==KGPU_DESTROY) {
        struct kgpu_destroy *r=arg;
        assert(r->id>=2 && r->id<10 && resources[r->id].data);
        free(resources[r->id].data);resources[r->id].data=NULL;resources[r->id].size=0;
    } else if(op==KGPU_TRANSFER) {
        struct kgpu_transfer *r=arg;
        assert(r->id>=2 && r->id<10 && resources[r->id].data);
        assert(r->direction==KGPU_TO_HOST || r->direction==KGPU_FROM_HOST);
    } else if(op==KGPU_READ || op==KGPU_WRITE) {
        struct kgpu_chunk *r=arg;
        assert(r->id>=2 && r->id<10 && resources[r->id].data);
        assert(r->size<=KGPU_CHUNK && r->offset<=resources[r->id].size &&
               r->size<=resources[r->id].size-r->offset);
        assert(chunk_count<MAX_EVENTS);
        chunks[chunk_count].op=(unsigned)op;chunks[chunk_count].id=r->id;
        chunks[chunk_count].offset=r->offset;chunks[chunk_count++].size=r->size;
        if(op==KGPU_READ)memcpy(r->data,resources[r->id].data+r->offset,r->size);
        else memcpy(resources[r->id].data+r->offset,r->data,r->size);
    } else if(op==KGPU_SUBMIT) {
        struct kgpu_submit *r=arg;
        assert(r->count && r->count<=KGPU_MAX_WORDS && batch_count<8);
        batches[batch_count++]=*r;
    } else assert(0);
    return 0;
}
static void reset_mock(void) {
    assert(!opened);
    memset(calls,0,sizeof calls);memset(chunks,0,sizeof chunks);
    memset(batches,0,sizeof batches);
    open_error=close_error=cap_mode=0;fake_pid=123;
    fail_errno=EIO;
    fail_op=fail_call=closes=chunk_count=batch_count=0;
}
static unsigned op_count(unsigned long op) {return calls[op-KGPU_GET_CAPS+1U];}
static void fail_next(unsigned long op,unsigned n) {
    fail_op=(unsigned)op;fail_call=op_count(op)+n;
}
static void expect_error(int result,int error) {assert(result==-1 && errno==error);}

static void test_open(void) {
    reset_mock();open_error=ENOENT;
    assert(!virgl_client_open(NULL) && errno==ENOENT && closes==0);
    open_error=0;fail_next(KGPU_GET_CAPS,1);close_error=EBADF;
    assert(!virgl_client_open(NULL) && errno==EIO && closes==1);
    for(int mode=1;mode<=3;mode++) {
        reset_mock();cap_mode=mode;
        assert(!virgl_client_open(NULL) && errno==EIO && closes==1);
    }
    reset_mock();
    expect_error(virgl_client_close(NULL),EINVAL);
    expect_error(virgl_client_get_caps(NULL,NULL),EINVAL);
}
static void test_resources(void) {
    reset_mock();
    virgl_client *c=virgl_client_open(NULL);assert(c);
    struct kgpu_caps caps;
    assert(!virgl_client_get_caps(c,&caps));
    assert(caps.id==1 && caps.version==3 && caps.size==4 && caps.data[0]==77);
    assert(op_count(KGPU_GET_CAPS)==1);
    expect_error(virgl_client_get_caps(c,NULL),EINVAL);
    expect_error(virgl_client_resource_create(c,1,1,1,KGPU_BGRA8),EINVAL);
    expect_error(virgl_client_resource_create(c,10,1,1,KGPU_BGRA8),EINVAL);
    expect_error(virgl_client_resource_create(c,2,0,1,KGPU_BGRA8),EINVAL);
    expect_error(virgl_client_resource_create(c,2,1025,1,KGPU_BGRA8),EINVAL);
    expect_error(virgl_client_resource_create(c,2,1024,1024,KGPU_BGRA8),EINVAL);
    expect_error(virgl_client_resource_create(c,2,UINT32_MAX,UINT32_MAX,KGPU_BGRA8),EINVAL);
    expect_error(virgl_client_resource_create(c,2,1,2,KGPU_BUFFER),EINVAL);
    expect_error(virgl_client_resource_create(c,2,65537,1,KGPU_BUFFER),EINVAL);
    expect_error(virgl_client_resource_create(c,2,1,1,999),EINVAL);
    assert(!op_count(KGPU_CREATE_TEXTURE));
    fail_next(KGPU_CREATE_TEXTURE,1);
    expect_error(virgl_client_resource_create(c,2,100,40,KGPU_BGRA8),EIO);
    assert(!virgl_client_resource_create(c,2,100,40,KGPU_BGRA8));
    expect_error(virgl_client_resource_create(c,2,1,1,KGPU_BGRA8),EEXIST);
    assert(!virgl_client_resource_create(c,3,65536,1,KGPU_BUFFER));
    assert(!virgl_client_resource_create(c,4,32,32,KGPU_Z24S8));
    assert(!virgl_client_resource_create(c,5,8,8,KGPU_BGRX8));
    assert(!virgl_client_resource_create(c,6,8,8,KGPU_RGBA8));
    uint8_t in[9000],out[9000];
    for(size_t i=0;i<sizeof in;i++)in[i]=(uint8_t)(i*31U);
    memset(out,0,sizeof out);
    assert(!virgl_client_resource_write(c,2,13,in,sizeof in));
    assert(chunk_count==3 && chunks[0].offset==13 && chunks[0].size==4096 &&
           chunks[1].offset==4109 && chunks[1].size==4096 &&
           chunks[2].offset==8205 && chunks[2].size==808);
    assert(!virgl_client_resource_transfer(c,2,KGPU_TO_HOST));
    assert(!virgl_client_resource_transfer(c,2,KGPU_FROM_HOST));
    assert(!virgl_client_resource_read(c,2,13,out,sizeof out));
    assert(chunk_count==6 && !memcmp(in,out,sizeof in));
    unsigned io_before=chunk_count;
    assert(!virgl_client_resource_read(c,2,16000,NULL,0));
    assert(!virgl_client_resource_write(c,2,16000,NULL,0));
    expect_error(virgl_client_resource_read(c,2,16001,NULL,0),EINVAL);
    expect_error(virgl_client_resource_read(c,2,SIZE_MAX,out,1),EINVAL);
    expect_error(virgl_client_resource_read(c,2,1,out,SIZE_MAX),EINVAL);
    expect_error(virgl_client_resource_write(c,2,0,NULL,1),EINVAL);
    expect_error(virgl_client_resource_read(c,9,0,out,1),EINVAL);
    expect_error(virgl_client_resource_transfer(c,2,0),EINVAL);
    expect_error(virgl_client_resource_transfer(c,9,KGPU_TO_HOST),EINVAL);
    assert(chunk_count==io_before);
    fail_next(KGPU_WRITE,2);
    expect_error(virgl_client_resource_write(c,3,0,in,sizeof in),EIO);
    assert(!memcmp(resources[3].data,in,KGPU_CHUNK));
    assert(resources[3].data[KGPU_CHUNK]==0);
    memset(out,0xff,sizeof out);fail_next(KGPU_READ,2);
    expect_error(virgl_client_resource_read(c,2,13,out,sizeof out),EIO);
    assert(!memcmp(in,out,KGPU_CHUNK) && out[KGPU_CHUNK]==0xff);
    fail_next(KGPU_TRANSFER,1);
    expect_error(virgl_client_resource_transfer(c,2,KGPU_TO_HOST),EIO);
    fail_next(KGPU_DESTROY,1);
    expect_error(virgl_client_resource_destroy(c,2),EIO);
    assert(!virgl_client_resource_destroy(c,2));
    expect_error(virgl_client_resource_destroy(c,2),EINVAL);
    assert(!virgl_client_resource_create(c,2,1,1,KGPU_BGRA8));
    fake_pid++;
    expect_error(virgl_client_resource_destroy(c,2),EPERM);
    fake_pid--;
    assert(!virgl_client_close(c) && closes==1);
}
static void test_submit(void) {
    reset_mock();virgl_client *c=virgl_client_open(NULL);assert(c);
    uint32_t words[1112]={0};
    words[0]=600U<<16;words[601]=499U<<16;words[1101]=10U<<16;
    for(size_t i=1;i<601;i++)words[i]=(uint32_t)i;
    for(size_t i=602;i<1101;i++)words[i]=(uint32_t)i;
    for(size_t i=1102;i<1112;i++)words[i]=(uint32_t)i;
    size_t submitted=999;
    assert(!virgl_client_submit(c,words,1112,&submitted));
    assert(submitted==1112 && batch_count==2 && batches[0].count==601 &&
           batches[1].count==511);
    assert(!memcmp(batches[0].words,words,601*sizeof *words));
    assert(!memcmp(batches[1].words,words+601,511*sizeof *words));
    unsigned before=op_count(KGPU_SUBMIT);
    words[1101]=11U<<16;
    expect_error(virgl_client_submit(c,words,1112,&submitted),EINVAL);
    assert(!submitted && op_count(KGPU_SUBMIT)==before);
    words[1101]=10U<<16;
    uint32_t oversized=1024U<<16;
    expect_error(virgl_client_submit(c,&oversized,1,&submitted),E2BIG);
    assert(!submitted && op_count(KGPU_SUBMIT)==before);
    expect_error(virgl_client_submit(c,NULL,1,&submitted),EINVAL);
    expect_error(virgl_client_submit(c,words,0,&submitted),EINVAL);
    expect_error(virgl_client_submit(c,words,SIZE_MAX,&submitted),EINVAL);
    uint32_t exact[KGPU_MAX_WORDS+1]={0};
    exact[0]=(KGPU_MAX_WORDS-1U)<<16;
    assert(!virgl_client_submit(c,exact,KGPU_MAX_WORDS+1,&submitted));
    assert(submitted==KGPU_MAX_WORDS+1 && batches[2].count==KGPU_MAX_WORDS &&
           batches[3].count==1);
    fail_next(KGPU_SUBMIT,1);fail_errno=EINTR;
    before=op_count(KGPU_SUBMIT);
    expect_error(virgl_client_submit(c,words,1112,&submitted),EINTR);
    assert(!submitted && op_count(KGPU_SUBMIT)==before+1);
    fail_errno=EIO;
    fail_next(KGPU_SUBMIT,2);
    expect_error(virgl_client_submit(c,words,1112,&submitted),EIO);
    assert(submitted==601 && op_count(KGPU_SUBMIT)==before+3);
    assert(!virgl_client_close(c));
}
static void test_close_errors(void) {
    reset_mock();virgl_client *c=virgl_client_open(NULL);assert(c);
    assert(!virgl_client_resource_create(c,2,1,1,KGPU_BGRA8));
    assert(!virgl_client_resource_create(c,3,1,1,KGPU_BGRA8));
    fail_next(KGPU_DESTROY,1);close_error=EBADF;
    expect_error(virgl_client_close(c),EIO);
    assert(closes==1 && op_count(KGPU_DESTROY)==2);
    reset_mock();c=virgl_client_open(NULL);assert(c);close_error=EBADF;
    expect_error(virgl_client_close(c),EBADF);
    reset_mock();c=virgl_client_open(NULL);assert(c);
    assert(!virgl_client_resource_create(c,2,1,1,KGPU_BGRA8));
    fake_pid++;
    expect_error(virgl_client_get_caps(c,NULL),EPERM);
    assert(!virgl_client_close(c) && !op_count(KGPU_DESTROY));
}
int main(void) {
    test_open();test_resources();test_submit();test_close_errors();
    puts("virgl client mock PASS");
    return 0;
}
