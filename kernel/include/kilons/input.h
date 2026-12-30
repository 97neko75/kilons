#ifndef KILONS_INPUT_H
#define KILONS_INPUT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/input_event.h>
bool input_open(void);
void input_close(void);
bool input_grabbed(void);
bool input_ready(void);
int input_read(void *,size_t);
void input_set_ticks(uint64_t);
void input_key_scancode(uint8_t);
void input_mouse_byte(uint8_t);
void input_mouse_mode(unsigned device_id);
/* Relative motion from a non-PS/2 input transport. */
void input_pointer_relative(int dx,int dy,unsigned buttons,int wheel);
#endif
