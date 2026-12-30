#include "kilons_gl_bridge.h"
#include <GLES2/gl2kilons.h>
#include <string.h>

void *kilons_qgl_create(unsigned width,unsigned height) {
    return kilons_gles2_create(NULL,width,height);
}
void kilons_qgl_destroy(void *context) { (void)kilons_gles2_destroy(context); }
void kilons_qgl_current(void *context) { kilons_gles2_make_current(context); }
void kilons_qgl_viewport(int width,int height) { glViewport(0,0,width,height); }
int kilons_qgl_read(int width,int height,void *pixels) {
    GLint framebuffer=0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING,&framebuffer);
    if(framebuffer)glBindFramebuffer(GL_FRAMEBUFFER,0);
    glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
    int ok=glGetError()==GL_NO_ERROR;
    if(framebuffer)glBindFramebuffer(GL_FRAMEBUFFER,(GLuint)framebuffer);
    return ok;
}
void (*kilons_qgl_proc(const char *name))(void) {
    if(!name)return NULL;
#define KILONS_GL_PROC(fn) if(!strcmp(name,#fn))return (void (*)(void))fn;
#include "kilons_gl_procs.inc"
#undef KILONS_GL_PROC
    return NULL;
}
