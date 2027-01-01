extern int shared_value;
extern int shared_function(int);
extern int lib_initialized(void);
__thread int main_tls=19;
static int local;
__attribute__((constructor)) static void init_main(void) {local=1;}
void _start(void) {local=shared_function(main_tls)+shared_value+lib_initialized();}
/* The runtime exports this ABI symbol for general-dynamic TLS references. */
void *__tls_get_addr(const void *index) {return (void *)index;}
static int local_relr=5678;
int *main_relr_pointer=&local_relr;
