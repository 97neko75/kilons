#ifndef KILONS_GUI_FONT_H
#define KILONS_GUI_FONT_H
#include "graphics.h"
/* One raster font per application. Failed initialization leaves the built-in
 * bitmap renderer available. Coordinates passed to kg_text are top aligned. */
int kg_font_init(const char *path,unsigned pixels);
int kg_font_init_face(const char *path,long face_index,unsigned pixels);
void kg_font_shutdown(void);
int kg_font_width(const char *utf8);
#endif
