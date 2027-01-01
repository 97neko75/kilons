#include "kilons_gl_bridge.h"
#include <GLES2/gl2kilons.h>
#include <string.h>

void *kilons_qgl_create(unsigned width,unsigned height) {
    return kilons_gles2_create(NULL,width,height);
}
void kilons_qgl_destroy(void *context) { (void)kilons_gles2_destroy(context); }
int kilons_qgl_resize(void *context,unsigned w,unsigned h) { return kilons_gles2_resize(context,w,h)==0; }
void kilons_qgl_current(void *context) { kilons_gles2_make_current(context); }
void kilons_qgl_viewport(int width,int height) { glViewport(0,0,width,height); }
int kilons_qgl_read(void *context,int width,int height,void *pixels) {
    return width>0 && height>0 &&
        kilons_gles2_read_default(context,pixels,(size_t)width*(size_t)height*4)==0;
}
void (*kilons_qgl_proc(const char *name))(void) {
    if(!name)return NULL;
#define KILONS_GL_PROC(fn) if(!strcmp(name,#fn))return (void (*)(void))fn;
#include <GLES2/kilons_procs.inc>
#undef KILONS_GL_PROC
    return NULL;
}
