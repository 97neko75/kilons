#ifndef KILONS_KEYBOARD_H
#define KILONS_KEYBOARD_H
/* Nonblocking IRQ-driven keyboard queue, US PS/2 set 1. */
/* Above ASCII so that Ctrl-U and Home remain distinct events. */
enum { KEY_UP=128,KEY_DOWN,KEY_LEFT,KEY_RIGHT,KEY_HOME,KEY_END,KEY_DELETE,
       KEY_PAGEUP,KEY_PAGEDOWN };
int amd64_i8042_presence(void);
const char *keyboard_init(void);
void keyboard_service(void);
/* Feed a translated set-1 scancode from a keyboard transport. */
void keyboard_feed_scancode(uint8_t scancode);
int keyboard_mouse_ready(void);
int keyboard_available(void);
char keyboard_poll(void);
#endif
