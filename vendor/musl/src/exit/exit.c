#include <stdlib.h>
#include <stdint.h>
#include "libc.h"

static void dummy()
{
}

/* atexit.c and __stdio_exit.c override these. the latter is linked
 * as a consequence of linking either __toread.c or __towrite.c. */
weak_alias(dummy, __funcs_on_exit);
weak_alias(dummy, __stdio_exit);
weak_alias(dummy, _fini);

extern weak hidden void (*const __fini_array_start)(void), (*const __fini_array_end)(void);

static void libc_exit_fini(void)
{
	uintptr_t a = (uintptr_t)&__fini_array_end;
	for (; a>(uintptr_t)&__fini_array_start; a-=sizeof(void(*)()))
		(*(void (**)())(a-sizeof(void(*)())))();
	_fini();
}

weak_alias(libc_exit_fini, __libc_exit_fini);

_Noreturn void exit(int code)
{
	__funcs_on_exit();
	/* The kernel orders startup DSOs in reverse dependency order. */
	size_t *aux = libc.auxv;
	void (**fini)(void) = 0;
	for (; aux && aux[0]; aux += 2)
		if (aux[0] == 0x6b02) fini = (void (**)(void))aux[1];
	if (fini) for (; *fini; fini++) (*fini)();
	else __libc_exit_fini();
	__stdio_exit();
	_Exit(code);
}
