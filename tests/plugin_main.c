extern int dep_add(int);
static int initialized;
__thread int plugin_tls_value=17;
int plugin_tls_get(void) {return plugin_tls_value;}
void plugin_tls_set(int value) {plugin_tls_value=value;}
__attribute__((constructor)) static void start(void) {initialized=7;}
int plugin_value(int value) {return initialized+dep_add(value);}

static int *unload_flag;
void plugin_watch(int *flag) {unload_flag=flag;}
__attribute__((destructor)) static void finish(void) {
    if(unload_flag)*unload_flag=1;
}
