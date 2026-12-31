#include "pthread_impl.h"

extern void __kilons_cancel_entry(void);
int pthread_setcanceltype(int new, int *old)
{
	struct pthread *self = __pthread_self();
	if (new > 1U) return EINVAL;
	if (old) *old = self->cancelasync;
	self->cancelasync = new;
	__syscall(616,2,new,__kilons_cancel_entry);
	if (new) pthread_testcancel();
	return 0;
}
