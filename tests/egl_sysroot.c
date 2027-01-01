#include <stddef.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
/* Compile and link against the exported target sysroot without host headers. */
int main(void) {
    EGLDisplay display=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major,minor,count,attributes[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    EGLConfig config;
    if(!eglInitialize(display,&major,&minor) ||
       !eglGetConfigs(display,&config,1,&count) || !count)return 1;
    EGLContext context=eglCreateContext(display,config,EGL_NO_CONTEXT,attributes);
    EGLSurface surface=eglCreatePbufferSurface(display,config,NULL);
    if(!context || !surface || !eglMakeCurrent(display,surface,surface,context))return 1;
    glClear(GL_COLOR_BUFFER_BIT);
    eglSwapBuffers(display,surface);
    eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    eglDestroySurface(display,surface);eglDestroyContext(display,context);
    return !eglTerminate(display);
}
