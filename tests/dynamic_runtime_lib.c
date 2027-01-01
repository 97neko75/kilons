#include <stdlib.h>
static int initialized;
static __thread int local = 19;
static void (*on_finish)(int);
__attribute__((constructor(101))) static void begin(void) { initialized=41; }
__attribute__((destructor(101))) static void end(void) {
    if(on_finish)on_finish('D');
    initialized=0;
}
int runtime_value(void) { return initialized+local; }
int runtime_tls(int n) { int old=local;local=n;return old; }
void runtime_on_finish(void (*callback)(int)) { on_finish=callback; }
