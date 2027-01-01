#ifndef KILONS_GLES2_GL2KILONS_H
#define KILONS_GLES2_GL2KILONS_H

#include <GLES2/gl2.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kilons_gles2_context kilons_gles2_context;

/* Open an exclusive virgl session and create an offscreen color/depth target.
 * NULL device selects /dev/gpu0. Failure returns NULL and sets errno. */
kilons_gles2_context *kilons_gles2_create(const char *device, unsigned width,
                                          unsigned height);
/* Resize the default color/depth target. GL objects and viewport state are
 * retained. Returns -1 with errno on failure. A device error can lose the
 * context; allocation failure leaves the old target intact. */
int kilons_gles2_resize(kilons_gles2_context *context, unsigned width, unsigned height);
/* Read the entire default framebuffer as tightly packed, bottom-up RGBA8.
 * Independent of GL framebuffer bindings and pixel packing. */
int kilons_gles2_read_default(kilons_gles2_context *,void *pixels,size_t bytes);
/* The current context is thread-local. Serialize access to each context. */
void kilons_gles2_make_current(kilons_gles2_context *context);
/* Release the session even if closing fails. Returns -1 with errno on failure. */
int kilons_gles2_destroy(kilons_gles2_context *context);

/* Set TGSI source for a shader. Use glCompileShader and glLinkProgram next.
 * Vertex IN[n] is vertex attribute n. Uniform uN occupies CONST[N] in both
 * stages. The accepted TGSI subset and validation limits are in README.md. */
void glShaderSourceTGSIKILONS(GLuint shader, GLsizei count,
                              const GLchar *const *strings, const GLint *lengths);

#ifdef __cplusplus
}
#endif
#endif
