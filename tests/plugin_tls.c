__thread int plugin_tls_value=17;
int plugin_tls_get(void) { return plugin_tls_value; }
void plugin_tls_set(int value) { plugin_tls_value=value; }
static int relr_value=1234;
int *plugin_relr_pointer=&relr_value;
