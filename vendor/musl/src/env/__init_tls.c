#define SYSCALL_NO_TLS 1
#include "pthread_impl.h"
#include "libc.h"
#include <stdint.h>
#include <string.h>
/* The kernel installs the initial AMD64 variant-II TLS block. Its private
 * auxv entries describe the static template for subsequent pthreads. */
volatile int __thread_list_lock;

int __init_tp(void *p)
{
    pthread_t td=p;
    td->self=td;
    int r=__set_thread_area(TP_ADJ(p));
    if(r<0)return -1;
    libc.can_do_threads=1;
    td->detach_state=DT_JOINABLE;
    td->tid=__syscall(SYS_set_tid_address,&__thread_list_lock);
    td->locale=&libc.global_locale;
    td->robust_list.head=&td->robust_list.head;
    td->robust_list.off=(char *)&((pthread_mutex_t *)0)->_m_lock-(char *)&((pthread_mutex_t *)0)->_m_next;
    __syscall(632,&td->robust_list,3*sizeof(long));
    td->sysinfo=__sysinfo;
    td->next=td->prev=td;
    return 0;
}

void __init_tls(size_t *aux)
{
    (void)aux;
    size_t *av=libc.auxv;
    size_t size=0,align=1,image=0,filesz=0;
    for(;av && av[0];av+=2) {
        if(av[0]==0x6b03)size=av[1];
        if(av[0]==0x6b04)align=av[1];
        if(av[0]==0x6b05)image=av[1];
        if(av[0]==0x6b06)filesz=av[1];
    }
    if(align>4096 || (align&(align-1)) || filesz>size || (filesz && !image))a_crash();
    uintptr_t tp=__get_tp();
    size_t span=(size+align-1)&-align;
    static struct tls_module mod;
    if(size) {
        mod=(struct tls_module){.image=(void *)image,.len=filesz,.size=span,.align=align,.offset=span};
        libc.tls_head=&mod;libc.tls_cnt=1;
    }
    libc.tls_align=align<16?16:align;
    libc.tls_size=(2*sizeof(void *)+sizeof(struct pthread)+span+align+15)&-16UL;
    static uintptr_t dtv[2];
    dtv[0]=libc.tls_cnt;dtv[1]=tp-span;
    ((struct pthread *)tp)->dtv=dtv;
    if(__init_tp((void *)tp)<0)a_crash();
}

void *__copy_tls(unsigned char *mem)
{
	pthread_t td;
	struct tls_module *p;
	size_t i;
	uintptr_t *dtv;

#ifdef TLS_ABOVE_TP
	dtv = (uintptr_t*)(mem + libc.tls_size) - (libc.tls_cnt + 1);

	mem += -((uintptr_t)mem + sizeof(struct pthread)) & (libc.tls_align-1);
	td = (pthread_t)mem;
	mem += sizeof(struct pthread);

	for (i=1, p=libc.tls_head; p; i++, p=p->next) {
		dtv[i] = (uintptr_t)(mem + p->offset) + DTP_OFFSET;
		memcpy(mem + p->offset, p->image, p->len);
	}
#else
	dtv = (uintptr_t *)mem;

	mem += libc.tls_size - sizeof(struct pthread);
	mem -= (uintptr_t)mem & (libc.tls_align-1);
	td = (pthread_t)mem;

	for (i=1, p=libc.tls_head; p; i++, p=p->next) {
		dtv[i] = (uintptr_t)(mem - p->offset) + DTP_OFFSET;
		memset(mem - p->offset, 0, p->size);
		if (p->len) memcpy(mem - p->offset, p->image, p->len);
	}
#endif
	dtv[0] = libc.tls_cnt;
	td->dtv = dtv;
	return td;
}

