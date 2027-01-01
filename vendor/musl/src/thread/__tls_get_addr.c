#include "pthread_impl.h"

/* Kilons assigns runtime-loaded TLS modules IDs with the high bit set.
 * The port supplies this hook when dlopen is linked into the program. */
static void *no_dynamic_tls(tls_mod_off_t *v) { (void)v; return 0; }
weak_alias(no_dynamic_tls, __kilons_dynamic_tls);

void *__tls_get_addr(tls_mod_off_t *v)
{
	if (v[0] >> (8*sizeof(v[0])-1)) return __kilons_dynamic_tls(v);
	pthread_t self = __pthread_self();
	if (!self->dtv || v[0] > self->dtv[0]) return 0;
	return (void *)(self->dtv[v[0]] + v[1]);
}
