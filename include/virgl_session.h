#ifndef KILONS_VIRGL_SESSION_H
#define KILONS_VIRGL_SESSION_H
#include <sys/virtio_gpu.h>
/* Translate session-local resource references in the supported virgl command
 * subset. Object handles remain context-local. Validate the entire stream
 * before modifying it, so malformed submissions never reach the device. */
static inline int kgpu_resource_ref(uint32_t *word,unsigned base,unsigned mask,int write) {
    unsigned id=*word;
    if(!id)return 1;
    if(id<2 || id>9 || !(mask&(1U<<id)))return 0;
    if(write)*word=base+id-2;
    return 1;
}
static inline int kgpu_remap_submit(struct kgpu_submit *s,unsigned base,unsigned mask) {
    if(!s || !s->count || s->count>KGPU_MAX_WORDS || base<2 || base>UINT32_MAX-7)return 0;
    for(int pass=0;pass<2;pass++) {
        for(unsigned pos=0;pos<s->count;) {
            uint32_t head=s->words[pos];
            unsigned op=head&255U,obj=(head>>8)&255U,n=head>>16;
            if(n>s->count-pos-1)return 0;
            uint32_t *v=&s->words[pos+1];
            if(op==1) { /* CREATE */
                if(obj<1 || obj>8) return 0;
                if((obj==6 || obj==8) &&
                   (n<2 || !kgpu_resource_ref(v+1,base,mask,pass)))return 0;
            } else if(op==6) { /* SET_VERTEX_BUFFERS */
                if(n%3)return 0;
                for(unsigned j=2;j<n;j+=3)
                    if(!kgpu_resource_ref(v+j,base,mask,pass))return 0;
            } else if(op==11) { /* SET_INDEX_BUFFER */
                if((n!=1 && n!=3) || !kgpu_resource_ref(v,base,mask,pass))return 0;
            } else {
                /* Only the context-local operations emitted by our encoder. */
                switch(op) {
                case 2:case 3:case 4:case 5:case 7:case 8:case 10:
                case 12:case 13:case 15:case 18:case 31:break;
                default:return 0;
                }
            }
            pos+=n+1;
        }
    }
    return 1;
}
#endif
