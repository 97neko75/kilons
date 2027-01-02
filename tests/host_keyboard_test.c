#include <assert.h>
#include <stdio.h>
#include "../kernel/drivers/keyboard.c"

int amd64_i8042_presence(void) { return 0; }

int main(void) {
    decode(0x2a);
    decode(0x36);
    assert(decode(0x1e) == 'A');
    decode(0xaa);
    assert(decode(0x1e) == 'A');
    decode(0xb6);
    assert(decode(0x1e) == 'a');
    decode(0x3a);
    decode(0x36);
    assert(decode(0x1e) == 'a');
    decode(0xb6);
    assert(decode(0x1e) == 'A');
    decode(0x1d);
    assert(decode(0x16)==21 && decode(0x2e)==3);
    assert(decode(0x20)==4 && decode(0x20)==0);
    decode(0xa0);
    assert(decode(0x13)==18); /* Ctrl-R */
    assert(decode(0x21)==6 && decode(0x30)==2); /* Ctrl-F, Ctrl-B */
    decode(0x9d);
    decode(0xe0);
    assert((unsigned char)decode(0x47)==KEY_HOME && KEY_HOME!=21);
    decode(0xe0);
    assert((unsigned char)decode(0x49)==KEY_PAGEUP);
    decode(0xe0);
    assert((unsigned char)decode(0x51)==KEY_PAGEDOWN);
    puts("PS/2 independent Shift keys and Caps Lock PASS");
}
