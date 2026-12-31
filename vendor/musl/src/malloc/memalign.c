#define _BSD_SOURCE
#include <stdlib.h>
extern void *__kilons_aligned_alloc(size_t, size_t);

void *memalign(size_t align, size_t len)
{
	return __kilons_aligned_alloc(align, len);
}
