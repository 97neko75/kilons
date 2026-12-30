/* Freestanding ELF inputs for the kernel TLS loader test. */
#ifdef TLS_BSS_ONLY
__thread int tls_bss;
void _start(void) { tls_bss++;for(;;){} }
#else
__thread unsigned tls_initialized=0x12345678U;
__thread unsigned char tls_aligned[32] __attribute__((aligned(64)))={3};
__thread unsigned tls_bss;
void _start(void) { tls_bss=tls_initialized+tls_aligned[0];for(;;){} }
#endif
