__thread int shared_tls=27;
int shared_value=41;
int shared_function(int x) {return x+shared_value+shared_tls;}
static int initialized;
__attribute__((constructor)) static void init_lib(void) {initialized=1;}
int lib_initialized(void) {return initialized;}
/* Force a packed relative relocation in a writable segment. */
static int relr_value=1234;
int *relr_pointer=&relr_value;
