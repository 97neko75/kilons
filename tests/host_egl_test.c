#include "host_egl_device.inc"
#include <EGL/egl.h>
#include <EGL/kilons.h>
#include <GLES2/gl2kilons.h>
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static unsigned calls;
static int present(void *user,const uint8_t *data,unsigned w,unsigned h) {
    assert(user==&calls && data && w==3 && h==2);
    calls++;return 0;
}
struct binding {EGLDisplay d;EGLSurface s;EGLContext c;int expected;};
static void *other(void *p) {
    struct binding *b=p;
    assert(eglGetError()==EGL_SUCCESS);
    assert(!eglGetCurrentContext());
    assert(!eglBindAPI(0) && eglGetError()==EGL_BAD_PARAMETER);
    if(b->expected) {
        assert(!eglMakeCurrent(b->d,b->s,b->s,b->c));
        assert(eglGetError()==EGL_BAD_ACCESS);
    } else {
        assert(eglMakeCurrent(b->d,b->s,b->s,b->c));
        /* The pthread key destructor must unbind on thread exit. */
    }
    return NULL;
}
int main(void) {
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    assert(d && !eglGetConfigs(d,NULL,0,NULL) && eglGetError()==EGL_NOT_INITIALIZED);
    EGLint major=0,minor=0,n=0;
    assert(eglInitialize(d,&major,&minor) && major==1 && minor==4);
    EGLConfig config;
    assert(eglGetConfigs(d,&config,1,&n) && n==1);
    EGLint bad[]={EGL_RED_SIZE,9,EGL_NONE};
    assert(eglChooseConfig(d,bad,&config,1,&n) && !n);
    EGLint es2[]={EGL_RENDERABLE_TYPE,EGL_OPENGL_ES2_BIT,EGL_NONE};
    assert(eglChooseConfig(d,es2,&config,1,&n) && n==1);
    EGLint es1[]={EGL_RENDERABLE_TYPE,EGL_OPENGL_ES_BIT,EGL_NONE};
    assert(eglChooseConfig(d,es1,&config,1,&n) && !n);
    assert(eglGetConfigAttrib(d,config,EGL_MAX_PBUFFER_PIXELS,&n) && n==262144);
    EGLint invalid[]={0x1234,0,EGL_NONE};
    assert(!eglChooseConfig(d,invalid,&config,1,&n) && eglGetError()==EGL_BAD_ATTRIBUTE);
    EGLint attr[]={EGL_CONTEXT_CLIENT_VERSION,2,EGL_NONE};
    EGLContext c=eglCreateContext(d,config,EGL_NO_CONTEXT,attr);assert(c);
    EGLint size[]={EGL_WIDTH,8,EGL_HEIGHT,4,EGL_NONE};
    EGLSurface pb=eglCreatePbufferSurface(d,config,size);assert(pb);
    assert(eglMakeCurrent(d,pb,pb,c) && eglGetCurrentContext()==c);
    assert(eglGetProcAddress("glClear") && !eglGetProcAddress("unknown"));
    assert(eglGetProcAddress("eglCreateContext"));
    assert(eglSwapInterval(d,1) && eglWaitClient() && eglWaitGL());
    assert(eglWaitNative(EGL_CORE_NATIVE_ENGINE));
    assert(!eglWaitNative(0) && eglGetError()==EGL_BAD_PARAMETER);
    assert(eglSurfaceAttrib(d,pb,EGL_SWAP_BEHAVIOR,EGL_BUFFER_DESTROYED));
    glClearColor(1,0,0,1);glClear(GL_COLOR_BUFFER_BIT);
    assert(glGetError()==GL_NO_ERROR && eglSwapBuffers(d,pb));
    EGLint v;
    assert(eglQuerySurface(d,pb,EGL_WIDTH,&v) && v==8);
    pthread_t thread;struct binding binding={d,pb,c,1};
    assert(!pthread_create(&thread,NULL,other,&binding) && !pthread_join(thread,NULL));
    assert(eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
    binding.expected=0;
    assert(!pthread_create(&thread,NULL,other,&binding) && !pthread_join(thread,NULL));
    assert(eglMakeCurrent(d,pb,pb,c));
    struct kilons_egl_window win={KILONS_EGL_WINDOW_VERSION,3,2,&calls,present};
    EGLSurface ws=eglCreateWindowSurface(d,config,&win,NULL);assert(ws);
    assert(eglMakeCurrent(d,ws,ws,c));
    glPixelStorei(GL_PACK_ALIGNMENT,8);
    assert(eglSwapBuffers(d,ws) && calls==1);
    /* An invalid resize must preserve the current target. */
    win.width=1025;win.height=2;
    assert(!eglMakeCurrent(d,ws,ws,c) && eglGetError()==EGL_BAD_MATCH);
    assert(eglGetCurrentContext()==c);
    assert(eglQuerySurface(d,ws,EGL_WIDTH,&v) && v==3);
    win.width=5;win.height=2;
    assert(eglMakeCurrent(d,ws,ws,c));
    assert(eglQuerySurface(d,ws,EGL_WIDTH,&v) && v==5);
    assert(eglDestroySurface(d,ws));
    assert(!eglQuerySurface(d,ws,EGL_WIDTH,&v) && eglGetError()==EGL_BAD_SURFACE);
    assert(eglDestroyContext(d,c));
    assert(eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
    assert(eglDestroySurface(d,pb));
    EGLContext last=eglCreateContext(d,config,EGL_NO_CONTEXT,attr);
    EGLSurface final_surface=eglCreatePbufferSurface(d,config,size);
    assert(last && final_surface && eglMakeCurrent(d,final_surface,final_surface,last));
    assert(eglTerminate(d));
    assert(eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
    assert(eglReleaseThread());
    puts("EGL configuration / resize / presentation / lifetime / TLS PASS");
}
