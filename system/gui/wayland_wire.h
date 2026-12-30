#ifndef KILONS_WAYLAND_WIRE_H
#define KILONS_WAYLAND_WIRE_H
#include <stdint.h>

/* Wayland wire words use the machine byte order. File descriptors are carried
 * out of band and occupy no bytes in a request or event. */
#define KWL_VERSION_WORD(size, opcode) (((uint32_t)(size)<<16)|(uint32_t)(opcode))
#define KWL_MAX_MESSAGE 65532
#define KWL_CLIENT_ID_MAX UINT32_C(0xfeffffff)
#define KWL_SHM_ARGB8888 0
#define KWL_SHM_XRGB8888 1
#define KWL_KEYMAP_XKB_V1 1
#define KWL_SEAT_POINTER 1
#define KWL_SEAT_KEYBOARD 2

/* Host-only integration tests may use a path-based shim because their
 * TCP adapter cannot carry SCM_RIGHTS. The kilons transport uses Unix
 * sockets and SCM_RIGHTS. */
#define KWL_NATIVE_FD_INTERFACE "kilons_fd_manager_v1"
#define KWL_NATIVE_FD_PREFIX "/tmp/kilons-wl-"
#endif
