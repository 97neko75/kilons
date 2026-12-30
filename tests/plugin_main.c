extern int dep_add(int);
static int initialized;
__attribute__((constructor)) static void start(void) {initialized=7;}
int plugin_value(int value) {return initialized+dep_add(value);}

static int *unload_flag;
void plugin_watch(int *flag) {unload_flag=flag;}
__attribute__((destructor)) static void finish(void) {
    if(unload_flag)*unload_flag=1;
}
