/* Drive the real session/resource code with a fenced-device model. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/devices/virtio_gpu.c"

static unsigned allocations,fail_type,contexts,resources;
static uint8_t response[4096];
static uint32_t u32(const uint8_t *p) {uint32_t n;memcpy(&n,p,4);return n;}
void *kmalloc(size_t size) {
    void *p=malloc(size);
    if(p)allocations++;
    return p;
}
bool kfree(void *p) {
    assert(p && allocations);allocations--;free(p);return true;
}
uint64_t vm_translate(uint64_t address) {return address;}
bool virtio_gpu_test_request(const uint8_t *cmd,size_t size,uint32_t expected,
                             uint8_t *out,uint32_t *length) {
    uint32_t op=u32(cmd),ctx=u32(cmd+16);
    assert(size>=24 && out && length);
    if(op==fail_type)return false;
    memset(out,0,4096);*length=24;
    if(op==V3_CAP_INFO) {
        uint32_t values[]={1,1,4,0};memcpy(out+24,values,sizeof values);*length=40;
        assert(expected==V3_OK_CAP_INFO);
    } else if(op==V3_CAP) {
        out[24]=42;*length=28;assert(expected==V3_OK_CAP);
    } else {
        assert(expected==GPU_OK);
        if(op==V3_CREATE_CTX){assert(ctx && ctx<=8);contexts|=1U<<ctx;}
        else if(op==V3_DESTROY_CTX){assert(contexts&(1U<<ctx));contexts&=~(1U<<ctx);}
        else if(op==V3_CREATE){assert(ctx==0);resources++;}
        else if(op==UNREF){assert(resources);resources--;}
        else if(op==V3_SUBMIT) {
            assert(contexts&(1U<<ctx));
            assert(u32(cmd+40)==v3_base(ctx)); /* CREATE surface resource */
        }
    }
    return true;
}
int main(void) {
    g.ready=true;g.virgl=true;g.response=response;
    int first=virtio_gpu_session_open(),second=virtio_gpu_session_open();
    assert(first==1 && second==2);
    struct kgpu_texture t={2,8,8,KGPU_BGRA8};
    assert(!virtio_gpu_control(first,KGPU_CREATE_TEXTURE,&t));
    assert(!virtio_gpu_control(second,KGPU_CREATE_TEXTURE,&t));
    assert(allocations==2 && resources==2);
    struct kgpu_chunk chunk={.id=2,.size=4,.data={1,2,3,4}};
    assert(!virtio_gpu_control(first,KGPU_WRITE,&chunk));
    memset(chunk.data,0,4);
    assert(!virtio_gpu_control(second,KGPU_READ,&chunk) && !chunk.data[0]);
    assert(!virtio_gpu_control(first,KGPU_READ,&chunk) && chunk.data[3]==4);
    struct kgpu_submit submit={.count=6,.words={1U|(8U<<8)|(5U<<16),1,2,1,0,0}};
    assert(!virtio_gpu_control(first,KGPU_SUBMIT,&submit));
    assert(!virtio_gpu_control(second,KGPU_SUBMIT,&submit));
    assert(submit.words[2]==2); /* caller input was not rewritten */
    virtio_gpu_session_close(first);
    assert(allocations==1 && resources==1 && !(contexts&(1U<<first)));
    assert(virtio_gpu_control(first,KGPU_READ,&chunk)<0);
    int reuse=virtio_gpu_session_open();assert(reuse==first);
    /* An uncertain device response resets the whole device and invalidates
     * other sessions before their DMA backing is freed. */
    fail_type=V3_CREATE;
    assert(virtio_gpu_control(reuse,KGPU_CREATE_TEXTURE,&t)<0);
    assert(g.broken && !g.ready && !allocations);
    assert(virtio_gpu_control(second,KGPU_READ,&chunk)<0);
    virtio_gpu_session_close(second);virtio_gpu_session_close(reuse);
    puts("virtio GPU sessions / ownership / isolation / reset PASS");
}
