#ifndef KILONS_EGL_NATIVE_H
#define KILONS_EGL_NATIVE_H
#include <stdint.h>
/* Native window adapter. The caller owns this record until EGL surface
 * destruction. present receives tightly packed, top-down RGBA8 pixels and
 * must copy them before returning. Return zero on success. */
#define KILONS_EGL_WINDOW_VERSION 1U
struct kilons_egl_window {
    unsigned version;
    unsigned width,height;
    void *user;
    int (*present)(void *user,const uint8_t *rgba,unsigned width,unsigned height);
};
#endif
