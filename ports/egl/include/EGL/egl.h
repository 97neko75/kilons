#ifndef KILONS_EGL_H
#define KILONS_EGL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define EGL_VERSION_1_0 1
#define EGL_VERSION_1_1 1
#define EGL_VERSION_1_2 1
#define EGL_VERSION_1_3 1
#define EGL_VERSION_1_4 1
/* The implemented subset is described in ports/egl/README.md. */
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef int32_t EGLint;
typedef void *EGLDisplay;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef void *EGLSurface;
typedef void *EGLNativeDisplayType;
typedef void *EGLNativeWindowType;
typedef void *EGLNativePixmapType;
typedef void (*__eglMustCastToProperFunctionPointerType)(void);
#define EGL_FALSE 0
#define EGL_TRUE 1
#define EGL_DEFAULT_DISPLAY ((EGLNativeDisplayType)0)
#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_SURFACE ((EGLSurface)0)
#define EGL_SUCCESS 0x3000
#define EGL_NOT_INITIALIZED 0x3001
#define EGL_BAD_ACCESS 0x3002
#define EGL_BAD_ALLOC 0x3003
#define EGL_BAD_ATTRIBUTE 0x3004
#define EGL_BAD_CONFIG 0x3005
#define EGL_BAD_CONTEXT 0x3006
#define EGL_BAD_CURRENT_SURFACE 0x3007
#define EGL_BAD_DISPLAY 0x3008
#define EGL_BAD_MATCH 0x3009
#define EGL_BAD_NATIVE_WINDOW 0x300B
#define EGL_BAD_PARAMETER 0x300C
#define EGL_BAD_SURFACE 0x300D
#define EGL_BAD_NATIVE_PIXMAP 0x300A
#define EGL_BUFFER_SIZE 0x3020
#define EGL_ALPHA_SIZE 0x3021
#define EGL_BLUE_SIZE 0x3022
#define EGL_GREEN_SIZE 0x3023
#define EGL_RED_SIZE 0x3024
#define EGL_DEPTH_SIZE 0x3025
#define EGL_STENCIL_SIZE 0x3026
#define EGL_CONFIG_ID 0x3028
#define EGL_CONFIG_CAVEAT 0x3027
#define EGL_LEVEL 0x3029
#define EGL_MAX_PBUFFER_HEIGHT 0x302A
#define EGL_MAX_PBUFFER_PIXELS 0x302B
#define EGL_MAX_PBUFFER_WIDTH 0x302C
#define EGL_NATIVE_RENDERABLE 0x302D
#define EGL_NATIVE_VISUAL_ID 0x302E
#define EGL_NATIVE_VISUAL_TYPE 0x302F
#define EGL_SURFACE_TYPE 0x3033
#define EGL_TRANSPARENT_TYPE 0x3034
#define EGL_SAMPLE_BUFFERS 0x3032
#define EGL_LUMINANCE_SIZE 0x303D
#define EGL_ALPHA_MASK_SIZE 0x303E
#define EGL_COLOR_BUFFER_TYPE 0x303F
#define EGL_RGB_BUFFER 0x308E
#define EGL_CONFORMANT 0x3042
#define EGL_MIN_SWAP_INTERVAL 0x303B
#define EGL_MAX_SWAP_INTERVAL 0x303C
#define EGL_NONE 0x3038
#define EGL_SAMPLES 0x3031
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_DRAW 0x3059
#define EGL_READ 0x305A
#define EGL_VENDOR 0x3053
#define EGL_VERSION 0x3054
#define EGL_EXTENSIONS 0x3055
#define EGL_CLIENT_APIS 0x308D
#define EGL_CORE_NATIVE_ENGINE 0x305B
#define EGL_OPENGL_ES_API 0x30A0
#define EGL_OPENGL_ES_BIT 0x0001
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_WINDOW_BIT 0x0004
#define EGL_PBUFFER_BIT 0x0001
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_DONT_CARE ((EGLint)-1)
#define EGL_SWAP_BEHAVIOR 0x3093
#define EGL_BUFFER_DESTROYED 0x3095
EGLDisplay eglGetDisplay(EGLNativeDisplayType);
EGLBoolean eglInitialize(EGLDisplay,EGLint *,EGLint *);
EGLBoolean eglTerminate(EGLDisplay);
EGLint eglGetError(void);
const char *eglQueryString(EGLDisplay,EGLint);
EGLBoolean eglGetConfigs(EGLDisplay,EGLConfig *,EGLint,EGLint *);
EGLBoolean eglChooseConfig(EGLDisplay,const EGLint *,EGLConfig *,EGLint,EGLint *);
EGLBoolean eglGetConfigAttrib(EGLDisplay,EGLConfig,EGLint,EGLint *);
EGLBoolean eglBindAPI(EGLenum);
EGLenum eglQueryAPI(void);
EGLContext eglCreateContext(EGLDisplay,EGLConfig,EGLContext,const EGLint *);
EGLBoolean eglDestroyContext(EGLDisplay,EGLContext);
EGLSurface eglCreatePbufferSurface(EGLDisplay,EGLConfig,const EGLint *);
EGLSurface eglCreateWindowSurface(EGLDisplay,EGLConfig,EGLNativeWindowType,const EGLint *);
EGLBoolean eglDestroySurface(EGLDisplay,EGLSurface);
EGLBoolean eglMakeCurrent(EGLDisplay,EGLSurface,EGLSurface,EGLContext);
EGLDisplay eglGetCurrentDisplay(void);
EGLContext eglGetCurrentContext(void);
EGLSurface eglGetCurrentSurface(EGLint);
EGLBoolean eglQuerySurface(EGLDisplay,EGLSurface,EGLint,EGLint *);
EGLBoolean eglQueryContext(EGLDisplay,EGLContext,EGLint,EGLint *);
EGLBoolean eglSwapBuffers(EGLDisplay,EGLSurface);
EGLBoolean eglSwapInterval(EGLDisplay,EGLint);
EGLBoolean eglSurfaceAttrib(EGLDisplay,EGLSurface,EGLint,EGLint);
EGLBoolean eglWaitClient(void);
EGLBoolean eglWaitGL(void);
EGLBoolean eglWaitNative(EGLint);
EGLBoolean eglReleaseThread(void);
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *);
#ifdef __cplusplus
}
#endif
#endif
