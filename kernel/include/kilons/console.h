#ifndef KILONS_CONSOLE_H
#define KILONS_CONSOLE_H
#include <stddef.h>
#include <stdbool.h>
#define KILONS_CONSOLE_COLS 80u
#define KILONS_CONSOLE_ROWS 25u
/* rows, columns, pixel width, pixel height, as in struct winsize */
void console_get_winsize(unsigned short size[4]);
void console_set_scale(unsigned scale);
void console_init(void);
void console_clear(void);
void console_putc(char ch);
/* User terminal output is excluded from the kernel log. */
void console_tty_putc(char ch);
void console_write(const char *text);
void console_screen_putc(char ch);
void console_cursor_left(void);
void console_cursor_right(void);
/* Screen-only startup presentation. Serial output remains available verbatim. */
void console_boot_begin(bool verbose);
void console_boot_stage(const char *name);
void console_boot_finish(void);
void console_boot_abort(void);
size_t console_log_read(size_t offset, char *out, size_t capacity);
#endif
