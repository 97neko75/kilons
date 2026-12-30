#ifndef KILONS_COLOR_SCHEME_H
#define KILONS_COLOR_SCHEME_H
#include <stdint.h>
struct kd_colors {uint32_t panel,button,accent,foreground;};
/* Read KDE color scheme groups. Leave the destination unchanged on error. */
int kd_colors_load(const char *,struct kd_colors *);
#endif
