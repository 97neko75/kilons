#ifndef KILONS_QT_GL_BRIDGE_H
#define KILONS_QT_GL_BRIDGE_H
#ifdef __cplusplus
extern "C" {
#endif
void *kilons_qgl_create(unsigned width,unsigned height);
void kilons_qgl_destroy(void *context);
int kilons_qgl_resize(void *context,unsigned width,unsigned height);
void kilons_qgl_current(void *context);
void kilons_qgl_viewport(int width,int height);
int kilons_qgl_read(void *context,int width,int height,void *pixels);
void (*kilons_qgl_proc(const char *name))(void);
#ifdef __cplusplus
}
#endif
#endif
