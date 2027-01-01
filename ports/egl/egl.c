#include <EGL/egl.h>
#include <EGL/kilons.h>
#include <GLES2/gl2kilons.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Handles are monotonically assigned tokens, so stale handles never alias
 * newly allocated objects. All object lists and ownership are protected by
 * the lock. The selected context and EGL error belong to the calling thread. */
struct ctx {
    struct ctx *next;
    uintptr_t id;
    kilons_gles2_context *gpu;
    void *owner;
    int dead;
};
struct surf {
    struct surf *next;
    uintptr_t id;
    unsigned w,h;
    struct kilons_egl_window *window;
    unsigned refs;
    int dead;
};
struct state { struct ctx *ctx; struct surf *draw,*read; EGLint error; EGLenum api; };
static __thread struct state local;
static pthread_mutex_t mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_key_t key;
static pthread_once_t once=PTHREAD_ONCE_INIT;
static int key_ok,initialized;
static uintptr_t next_id=16;
static struct ctx *contexts;
static struct surf *surfaces;
#define DISPLAY ((EGLDisplay)(uintptr_t)1)
#define CONFIG ((EGLConfig)(uintptr_t)2)
static void lock(void){pthread_mutex_lock(&mutex);}
static void unlock(void){pthread_mutex_unlock(&mutex);}
static int fail(int error){local.error=error;return 0;}
static int display(EGLDisplay d) {
    if(d!=DISPLAY)return fail(EGL_BAD_DISPLAY);
    if(!initialized)return fail(EGL_NOT_INITIALIZED);
    return 1;
}
static uintptr_t token(void) {
    if(next_id==UINTPTR_MAX)return 0;
    return next_id++;
}
static struct ctx *context(EGLContext id) {
    for(struct ctx *c=contexts;c;c=c->next)if(c->id==(uintptr_t)id && !c->dead)return c;
    return NULL;
}
static struct surf *surface(EGLSurface id) {
    for(struct surf *s=surfaces;s;s=s->next)if(s->id==(uintptr_t)id && !s->dead)return s;
    return NULL;
}
static void collect(void) {
    struct ctx **c=&contexts;
    while(*c) {
        if((*c)->dead && !(*c)->owner) {
            struct ctx *old=*c;*c=old->next;
            if(old->gpu)(void)kilons_gles2_destroy(old->gpu);
            free(old);
        } else c=&(*c)->next;
    }
    struct surf **s=&surfaces;
    while(*s) {
        if((*s)->dead && !(*s)->refs) {
            struct surf *old=*s;*s=old->next;free(old);
        } else s=&(*s)->next;
    }
}
static void unbind(void) {
    if(local.ctx)local.ctx->owner=NULL;
    if(local.draw)local.draw->refs--;
    if(local.read && local.read!=local.draw)local.read->refs--;
    local.ctx=NULL;local.draw=NULL;local.read=NULL;
    kilons_gles2_make_current(NULL);
    collect();
}
static void thread_exit(void *p) {
    (void)p;lock();unbind();unlock();
}
static void init_key(void){key_ok=!pthread_key_create(&key,thread_exit);}
EGLDisplay eglGetDisplay(EGLNativeDisplayType native) {
    if(native!=EGL_DEFAULT_DISPLAY){fail(EGL_BAD_PARAMETER);return EGL_NO_DISPLAY;}
    return DISPLAY;
}
EGLBoolean eglInitialize(EGLDisplay d,EGLint *major,EGLint *minor) {
    lock();
    if(d!=DISPLAY){unlock();return fail(EGL_BAD_DISPLAY);}
    initialized=1;if(major)*major=1;if(minor)*minor=4;
    unlock();return EGL_TRUE;
}
EGLBoolean eglTerminate(EGLDisplay d) {
    lock();
    if(d!=DISPLAY){unlock();return fail(EGL_BAD_DISPLAY);}
    initialized=0;
    for(struct ctx *c=contexts;c;c=c->next)c->dead=1;
    for(struct surf *s=surfaces;s;s=s->next)s->dead=1;
    collect();unlock();return EGL_TRUE;
}
EGLint eglGetError(void) {
    int e=local.error?local.error:EGL_SUCCESS;local.error=0;return e;
}
const char *eglQueryString(EGLDisplay d,EGLint name) {
    lock();
    if(!display(d)){unlock();return NULL;}
    const char *s=NULL;
    switch(name) {
    case EGL_VENDOR:s="kilons";break;
    case EGL_VERSION:s="1.4 kilons subset";break;
    case EGL_EXTENSIONS:s="";break;
    case EGL_CLIENT_APIS:s="OpenGL_ES";break;
    default:fail(EGL_BAD_PARAMETER);break;
    }
    unlock();return s;
}
static int attribute(EGLint a,EGLint *value) {
    switch(a) {
    case EGL_BUFFER_SIZE:*value=32;break;
    case EGL_RED_SIZE:case EGL_GREEN_SIZE:case EGL_BLUE_SIZE:case EGL_ALPHA_SIZE:*value=8;break;
    case EGL_DEPTH_SIZE:*value=24;break;
    case EGL_STENCIL_SIZE:*value=8;break;
    case EGL_CONFIG_ID:*value=1;break;
    case EGL_SURFACE_TYPE:*value=EGL_PBUFFER_BIT|EGL_WINDOW_BIT;break;
    case EGL_RENDERABLE_TYPE:*value=EGL_OPENGL_ES2_BIT;break;
    case EGL_CONFIG_CAVEAT:case EGL_TRANSPARENT_TYPE:*value=EGL_NONE;break;
    case EGL_LEVEL:case EGL_NATIVE_RENDERABLE:case EGL_NATIVE_VISUAL_ID:
    case EGL_NATIVE_VISUAL_TYPE:case EGL_SAMPLE_BUFFERS:case EGL_LUMINANCE_SIZE:
    case EGL_ALPHA_MASK_SIZE:case EGL_CONFORMANT:case EGL_MIN_SWAP_INTERVAL:
    case EGL_MAX_SWAP_INTERVAL:*value=0;break;
    case EGL_MAX_PBUFFER_WIDTH:case EGL_MAX_PBUFFER_HEIGHT:*value=1024;break;
    case EGL_MAX_PBUFFER_PIXELS:*value=262144;break;
    case EGL_COLOR_BUFFER_TYPE:*value=EGL_RGB_BUFFER;break;
    case EGL_SAMPLES:*value=0;break;
    default:return 0;
    }
    return 1;
}
EGLBoolean eglGetConfigs(EGLDisplay d,EGLConfig *out,EGLint size,EGLint *count) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    if(!count || size<0){unlock();return fail(EGL_BAD_PARAMETER);}
    *count=out && !size?0:1;if(out && size)out[0]=CONFIG;
    unlock();return EGL_TRUE;
}
EGLBoolean eglChooseConfig(EGLDisplay d,const EGLint *attrs,EGLConfig *out,EGLint size,EGLint *count) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    if(!count || size<0){unlock();return fail(EGL_BAD_PARAMETER);}
    int match=1;
    if(attrs) {
        unsigned i=0;
        for(;i<128 && attrs[i]!=EGL_NONE;i+=2) {
            EGLint a=attrs[i],want=attrs[i+1],got;
            if(!attribute(a,&got)){unlock();return fail(EGL_BAD_ATTRIBUTE);}
            if(want==EGL_DONT_CARE)continue;
            if(a==EGL_SURFACE_TYPE || a==EGL_RENDERABLE_TYPE || a==EGL_CONFORMANT) {
                if(want<0 || (got&want)!=want)match=0;
            } else if(a==EGL_CONFIG_ID || a==EGL_CONFIG_CAVEAT || a==EGL_LEVEL ||
                      a==EGL_NATIVE_RENDERABLE || a==EGL_NATIVE_VISUAL_ID ||
                      a==EGL_NATIVE_VISUAL_TYPE || a==EGL_TRANSPARENT_TYPE ||
                      a==EGL_COLOR_BUFFER_TYPE || a==EGL_MIN_SWAP_INTERVAL ||
                      a==EGL_MAX_SWAP_INTERVAL) {
                if(got!=want)match=0;
            } else if(want<0 || got<want)match=0;
        }
        if(i==128){unlock();return fail(EGL_BAD_ATTRIBUTE);}
    }
    *count=match && (!out || size>0);if(*count && out)out[0]=CONFIG;
    unlock();return EGL_TRUE;
}
EGLBoolean eglGetConfigAttrib(EGLDisplay d,EGLConfig config,EGLint attr,EGLint *out) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    if(config!=CONFIG){unlock();return fail(EGL_BAD_CONFIG);}
    if(!out){unlock();return fail(EGL_BAD_PARAMETER);}
    int ok=attribute(attr,out);unlock();return ok?EGL_TRUE:fail(EGL_BAD_ATTRIBUTE);
}
EGLBoolean eglBindAPI(EGLenum api) {
    if(api!=EGL_OPENGL_ES_API)return fail(EGL_BAD_PARAMETER);
    local.api=api;return EGL_TRUE;
}
EGLenum eglQueryAPI(void){return local.api?local.api:EGL_OPENGL_ES_API;}
EGLContext eglCreateContext(EGLDisplay d,EGLConfig config,EGLContext share,const EGLint *attrs) {
    lock();
    if(!display(d)){unlock();return EGL_NO_CONTEXT;}
    if(config!=CONFIG){unlock();fail(EGL_BAD_CONFIG);return EGL_NO_CONTEXT;}
    if(share!=EGL_NO_CONTEXT){unlock();fail(EGL_BAD_MATCH);return EGL_NO_CONTEXT;}
    if(attrs) {
        unsigned i=0;
        for(;i<128 && attrs[i]!=EGL_NONE;i+=2)
            if(attrs[i]!=EGL_CONTEXT_CLIENT_VERSION || attrs[i+1]!=2) {
                unlock();fail(EGL_BAD_ATTRIBUTE);return EGL_NO_CONTEXT;
            }
        if(i==128){unlock();fail(EGL_BAD_ATTRIBUTE);return EGL_NO_CONTEXT;}
    }
    struct ctx *c=calloc(1,sizeof *c);
    if(!c || !(c->id=token())){free(c);unlock();fail(EGL_BAD_ALLOC);return EGL_NO_CONTEXT;}
    c->next=contexts;contexts=c;unlock();return (EGLContext)c->id;
}
EGLBoolean eglDestroyContext(EGLDisplay d,EGLContext id) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    struct ctx *c=context(id);
    if(!c){unlock();return fail(EGL_BAD_CONTEXT);}
    c->dead=1;collect();unlock();return EGL_TRUE;
}
static int dimensions(unsigned w,unsigned h) {
    return w && h && w<=1024 && h<=1024 && w<=262144U/h;
}
static EGLSurface create_surface(EGLDisplay d,EGLConfig config,unsigned w,unsigned h,
                                 struct kilons_egl_window *window) {
    if(!display(d))return EGL_NO_SURFACE;
    if(config!=CONFIG){fail(EGL_BAD_CONFIG);return EGL_NO_SURFACE;}
    if(!dimensions(w,h)){fail(EGL_BAD_PARAMETER);return EGL_NO_SURFACE;}
    struct surf *s=calloc(1,sizeof *s);
    if(!s || !(s->id=token())){free(s);fail(EGL_BAD_ALLOC);return EGL_NO_SURFACE;}
    s->w=w;s->h=h;s->window=window;s->next=surfaces;surfaces=s;
    return (EGLSurface)s->id;
}
EGLSurface eglCreatePbufferSurface(EGLDisplay d,EGLConfig config,const EGLint *attrs) {
    unsigned w=1,h=1;
    if(attrs) {
        unsigned i=0;
        for(;i<128 && attrs[i]!=EGL_NONE;i+=2) {
            if(attrs[i]==EGL_WIDTH && attrs[i+1]>0)w=(unsigned)attrs[i+1];
            else if(attrs[i]==EGL_HEIGHT && attrs[i+1]>0)h=(unsigned)attrs[i+1];
            else {fail(EGL_BAD_ATTRIBUTE);return EGL_NO_SURFACE;}
        }
        if(i==128){fail(EGL_BAD_ATTRIBUTE);return EGL_NO_SURFACE;}
    }
    lock();EGLSurface s=create_surface(d,config,w,h,NULL);unlock();return s;
}
EGLSurface eglCreateWindowSurface(EGLDisplay d,EGLConfig config,EGLNativeWindowType native,const EGLint *attrs) {
    if(attrs && attrs[0]!=EGL_NONE){fail(EGL_BAD_ATTRIBUTE);return EGL_NO_SURFACE;}
    struct kilons_egl_window *w=native;
    if(!w || w->version!=KILONS_EGL_WINDOW_VERSION || !w->present) {
        fail(EGL_BAD_NATIVE_WINDOW);return EGL_NO_SURFACE;
    }
    lock();EGLSurface s=create_surface(d,config,w->width,w->height,w);unlock();return s;
}
EGLBoolean eglDestroySurface(EGLDisplay d,EGLSurface id) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    struct surf *s=surface(id);
    if(!s){unlock();return fail(EGL_BAD_SURFACE);}
    s->dead=1;collect();unlock();return EGL_TRUE;
}
EGLBoolean eglMakeCurrent(EGLDisplay d,EGLSurface draw,EGLSurface read,EGLContext id) {
    pthread_once(&once,init_key);
    if(!key_ok)return fail(EGL_BAD_ALLOC);
    lock();
    if(d==DISPLAY && !id && !draw && !read) {
        unbind();(void)pthread_setspecific(key,NULL);unlock();return EGL_TRUE;
    }
    if(!display(d)){unlock();return EGL_FALSE;}
    struct ctx *c=context(id);
    struct surf *a=surface(draw),*b=surface(read);
    if(!c){unlock();return fail(EGL_BAD_CONTEXT);}
    if(!a || !b){unlock();return fail(EGL_BAD_SURFACE);}
    /* The backend has one default framebuffer, so distinct read and draw
     * surfaces cannot be represented. */
    if(a!=b){unlock();return fail(EGL_BAD_MATCH);}
    if((c->owner && c->owner!=&local) || (a->refs && a!=local.draw)) {
        unlock();return fail(EGL_BAD_ACCESS);
    }
    if(pthread_setspecific(key,&local)){unlock();return fail(EGL_BAD_ALLOC);}
    unsigned w=a->window?a->window->width:a->w,h=a->window?a->window->height:a->h;
    if(!dimensions(w,h)){unlock();return fail(EGL_BAD_MATCH);}
    if(!c->gpu) {
        c->gpu=kilons_gles2_create(NULL,w,h);
        if(!c->gpu){unlock();return fail(EGL_BAD_ALLOC);}
    } else if(kilons_gles2_resize(c->gpu,w,h)<0) {
        unlock();return fail(EGL_BAD_ALLOC);
    }
    /* Protect the new selection while collecting a previously deleted one. */
    c->owner=&local;a->refs++;
    struct ctx *old=local.ctx;
    if(old && old!=c)old->owner=NULL;
    if(local.draw)local.draw->refs--;
    if(local.read && local.read!=local.draw)local.read->refs--;
    local.ctx=c;local.draw=a;local.read=b;a->w=w;a->h=h;
    kilons_gles2_make_current(c->gpu);
    collect();unlock();return EGL_TRUE;
}
EGLDisplay eglGetCurrentDisplay(void){return local.ctx?DISPLAY:EGL_NO_DISPLAY;}
EGLContext eglGetCurrentContext(void){return local.ctx?(EGLContext)local.ctx->id:EGL_NO_CONTEXT;}
EGLSurface eglGetCurrentSurface(EGLint which) {
    if(which!=EGL_DRAW && which!=EGL_READ){fail(EGL_BAD_PARAMETER);return EGL_NO_SURFACE;}
    struct surf *s=which==EGL_DRAW?local.draw:local.read;
    return s?(EGLSurface)s->id:EGL_NO_SURFACE;
}
EGLBoolean eglQuerySurface(EGLDisplay d,EGLSurface id,EGLint attr,EGLint *value) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    struct surf *s=surface(id);
    if(!s){unlock();return fail(EGL_BAD_SURFACE);}
    if(!value){unlock();return fail(EGL_BAD_PARAMETER);}
    if(attr==EGL_WIDTH)*value=(EGLint)s->w;
    else if(attr==EGL_HEIGHT)*value=(EGLint)s->h;
    else if(attr==EGL_SWAP_BEHAVIOR)*value=EGL_BUFFER_DESTROYED;
    else {unlock();return fail(EGL_BAD_ATTRIBUTE);}
    unlock();return EGL_TRUE;
}
EGLBoolean eglQueryContext(EGLDisplay d,EGLContext id,EGLint attr,EGLint *value) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    if(!context(id)){unlock();return fail(EGL_BAD_CONTEXT);}
    if(!value){unlock();return fail(EGL_BAD_PARAMETER);}
    if(attr!=EGL_CONTEXT_CLIENT_VERSION){unlock();return fail(EGL_BAD_ATTRIBUTE);}
    *value=2;unlock();return EGL_TRUE;
}
EGLBoolean eglSwapBuffers(EGLDisplay d,EGLSurface id) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    struct surf *s=surface(id);
    if(!s){unlock();return fail(EGL_BAD_SURFACE);}
    if(!local.ctx || local.draw!=s){unlock();return fail(EGL_BAD_CURRENT_SURFACE);}
    if(!s->window){unlock();return EGL_TRUE;}
    unsigned w=s->w,h=s->h;
    uint8_t *data=malloc((size_t)w*h*4);
    if(!data){unlock();return fail(EGL_BAD_ALLOC);}
    int read_ok=kilons_gles2_read_default(local.ctx->gpu,data,(size_t)w*h*4)==0;
    int (*present)(void *,const uint8_t *,unsigned,unsigned)=s->window->present;
    void *user=s->window->user;
    unlock();
    if(!read_ok){free(data);return fail(EGL_BAD_ACCESS);}
    size_t stride=(size_t)w*4;
    for(unsigned y=0;y<h/2;y++)for(size_t x=0;x<stride;x++) {
        uint8_t *a=data+(size_t)y*stride+x,*b=data+(size_t)(h-1-y)*stride+x;
        uint8_t tmp=*a;*a=*b;*b=tmp;
    }
    int rc=present(user,data,w,h);free(data);
    return rc?fail(EGL_BAD_ACCESS):EGL_TRUE;
}
EGLBoolean eglReleaseThread(void) {
    lock();unbind();if(key_ok)(void)pthread_setspecific(key,NULL);unlock();
    local.error=0;local.api=0;return EGL_TRUE;
}
EGLBoolean eglSwapInterval(EGLDisplay d,EGLint interval) {
    (void)interval;
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    if(!local.draw){unlock();return fail(EGL_BAD_SURFACE);}
    /* The software presentation path has no swap interval control. */
    unlock();return EGL_TRUE;
}
EGLBoolean eglSurfaceAttrib(EGLDisplay d,EGLSurface id,EGLint attr,EGLint value) {
    lock();
    if(!display(d)){unlock();return EGL_FALSE;}
    if(!surface(id)){unlock();return fail(EGL_BAD_SURFACE);}
    if(attr!=EGL_SWAP_BEHAVIOR){unlock();return fail(EGL_BAD_ATTRIBUTE);}
    if(value!=EGL_BUFFER_DESTROYED){unlock();return fail(EGL_BAD_MATCH);}
    unlock();return EGL_TRUE;
}
EGLBoolean eglWaitClient(void) {
    if(local.ctx)glFinish();
    return EGL_TRUE;
}
EGLBoolean eglWaitGL(void) {return eglWaitClient();}
EGLBoolean eglWaitNative(EGLint engine) {
    if(engine!=EGL_CORE_NATIVE_ENGINE)return fail(EGL_BAD_PARAMETER);
    return EGL_TRUE;
}
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name) {
    if(!name)return NULL;
#define EGL_PROC(fn) if(!strcmp(name,#fn))return (__eglMustCastToProperFunctionPointerType)fn
    EGL_PROC(eglGetDisplay);EGL_PROC(eglInitialize);EGL_PROC(eglTerminate);
    EGL_PROC(eglGetError);EGL_PROC(eglQueryString);EGL_PROC(eglGetConfigs);
    EGL_PROC(eglChooseConfig);EGL_PROC(eglGetConfigAttrib);EGL_PROC(eglBindAPI);
    EGL_PROC(eglQueryAPI);EGL_PROC(eglCreateContext);EGL_PROC(eglDestroyContext);
    EGL_PROC(eglCreatePbufferSurface);EGL_PROC(eglCreateWindowSurface);EGL_PROC(eglDestroySurface);
    EGL_PROC(eglMakeCurrent);EGL_PROC(eglGetCurrentDisplay);EGL_PROC(eglGetCurrentContext);
    EGL_PROC(eglGetCurrentSurface);EGL_PROC(eglQuerySurface);EGL_PROC(eglQueryContext);
    EGL_PROC(eglSwapBuffers);EGL_PROC(eglSwapInterval);EGL_PROC(eglSurfaceAttrib);
    EGL_PROC(eglWaitClient);EGL_PROC(eglWaitGL);EGL_PROC(eglWaitNative);
    EGL_PROC(eglReleaseThread);EGL_PROC(eglGetProcAddress);
#undef EGL_PROC
#define KILONS_GL_PROC(fn) if(!strcmp(name,#fn))return (__eglMustCastToProperFunctionPointerType)fn;
#include <GLES2/kilons_procs.inc>
#undef KILONS_GL_PROC
    return NULL;
}
