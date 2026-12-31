#ifndef KILONS_SYS_INPUT_EVENT_H
#define KILONS_SYS_INPUT_EVENT_H
#include <stdint.h>
/* Event records are read atomically from /dev/input/event0. Codes follow
 * the common Linux input-event numbering for keyboard and relative mouse. */
struct kilons_input_event { uint64_t time_ns; uint16_t type,code; int32_t value; };
#define EV_SYN 0
#define EV_KEY 1
#define EV_REL 2
#define SYN_REPORT 0
#define SYN_DROPPED 3
#define REL_X 0
#define REL_Y 1
#define REL_WHEEL 8
#define BTN_LEFT 0x110
#define BTN_RIGHT 0x111
#define BTN_MIDDLE 0x112
#define BTN_SIDE 0x113
#define BTN_EXTRA 0x114
#define KINPUT_KEY_ESC 1
#define KINPUT_KEY_ENTER 28
#define KINPUT_KEY_LEFTCTRL 29
#define KINPUT_KEY_LEFTSHIFT 42
#define KINPUT_KEY_RIGHTSHIFT 54
#define KINPUT_KEY_RIGHTCTRL 97
#define KINPUT_KEY_HOME 102
#define KINPUT_KEY_UP 103
#define KINPUT_KEY_LEFT 105
#define KINPUT_KEY_RIGHT 106
#define KINPUT_KEY_END 107
#define KINPUT_KEY_DOWN 108
#define KINPUT_KEY_DELETE 111
#endif
