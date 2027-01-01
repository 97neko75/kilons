#include <GLES2/gl2kilons.h>
#include "glsl.h"
#include "virgl_client.h"
#include "virgl_pipeline.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum { ATTRS=8, UNIFORMS=16, BUFFERS=64, TEXTURES=32, UNITS=4, SHADERS=64, PROGRAMS=32,
       FRAMEBUFFERS=16, RENDERBUFFERS=16, USER_COLOR=201, USER_DEPTH=202,
       SOURCE_MAX=3500, NAME_MAX_LEN=48, COLOR=2, DEPTH=3,
       SURFACE_COLOR=1, SURFACE_DEPTH=2, BLEND=3, RASTER=4, DSA=5,
       LAYOUT=6, CLEAR_VS=7, CLEAR_FS=8, FIRST_SHADER=65536,
       INTERNAL_BYTES=(3+ATTRS)*4*(int)sizeof(float) };

struct buffer {
    GLuint name;
    int bound;
    uint32_t resource;
    size_t size;
    unsigned char *data;
};
struct texture {
    GLuint name;
    int bound, width, height, gpu_dirty;
    GLenum min_filter,mag_filter,wrap_s,wrap_t;
    uint32_t resource;
    unsigned char *data;
};
struct renderbuffer {
    GLuint name;
    int bound, width, height;
    GLenum format;
    uint32_t resource;
};
struct framebuffer {
    GLuint name;
    int bound;
    struct texture *texture;
    struct renderbuffer *color, *depth, *stencil;
};
struct shader {
    GLuint name;
    GLenum type;
    unsigned refs;
    int deleted, tgsi, compiled;
    unsigned inputs;
    char *source;
    struct kgsl_info *info;
    char log[160];
};
struct binding { char name[NAME_MAX_LEN]; unsigned index; };
struct program {
    GLuint name;
    int deleted, linked, uniforms;
    unsigned samplers, sampler_units[UNITS];
    struct shader *shaders[2];
    uint32_t vs, fs;
    unsigned inputs;
    struct binding bindings[ATTRS], linked_bindings[ATTRS];
    unsigned nbindings, nlinked;
    struct kgsl_info *layout;
    float values[UNIFORMS][4];
    char log[160];
};
struct attrib {
    int enabled, size, normalized, stride;
    GLenum type;
    uintptr_t offset;
    struct buffer *buffer;
    float value[4];
};
struct rect { GLint x,y; GLsizei w,h; };
struct stencil_face {
    GLenum func, fail, zfail, zpass;
    unsigned ref, mask, write;
};
struct kilons_gles2_context {
    virgl_client *client;
    unsigned width,height, resource_mask;
    unsigned target_width,target_height;
    uint32_t default_color,default_depth,default_color_surface,default_depth_surface;
    uint32_t target_color;
    int target_bgra, user_surfaces;
    GLenum error, depth_func, blend_src, blend_dst;
    int lost, depth_test, depth_write, stencil_test, blend, scissor, pack;
    unsigned clear_stencil;
    struct stencil_face stencil[2];
    int fixed_created, fixed_dirty, layout_created, clear_shaders;
    float clear_color[4], clear_depth, near_z, far_z;
    struct rect viewport, clip;
    struct buffer buffers[BUFFERS], *array, *elements;
    struct texture textures[TEXTURES], *bound_textures[UNITS];
    struct framebuffer framebuffers[FRAMEBUFFERS], *framebuffer;
    struct renderbuffer renderbuffers[RENDERBUFFERS], *renderbuffer;
    unsigned active_texture, sampler_mask;
    int unpack;
    struct shader shaders[SHADERS];
    struct program programs[PROGRAMS], *program;
    struct attrib attribs[ATTRS];
    GLuint next_name;
    uint32_t next_shader, internal;
};

/* Each context requires external serialization. */
static __thread kilons_gles2_context *current;

static kilons_gles2_context *context(void) {
    return current && !current->lost ? current : NULL;
}
static void error_at(kilons_gles2_context *c, GLenum e) {
    if(c && c->error==GL_NO_ERROR)c->error=e;
}
static void gpu_lost(kilons_gles2_context *c) {
    c->lost=1;
    c->error=GL_CONTEXT_LOST_KHR;
}
static int submit(kilons_gles2_context *c, struct kv3_encoder *e) {
    if(kv3_status(e)<0) {
        error_at(c,GL_OUT_OF_MEMORY);
        return 0;
    }
    if(e->stream->count &&
       virgl_client_submit(c->client,e->stream->words,e->stream->count,NULL)<0) {
        /* A failed submit can have executed part of its stream. */
        gpu_lost(c);
        return 0;
    }
    return 1;
}
static uint32_t resource_new(kilons_gles2_context *c, unsigned w, unsigned h,
                             uint32_t format) {
    for(uint32_t id=2;id<=9;id++) {
        if(c->resource_mask & (1U<<id))continue;
        if(virgl_client_resource_create(c->client,id,w,h,format)<0) {
            gpu_lost(c);
            return 0;
        }
        c->resource_mask|=1U<<id;
        return id;
    }
    error_at(c,GL_OUT_OF_MEMORY);
    return 0;
}
static int resource_drop(kilons_gles2_context *c,uint32_t id) {
    if(!id)return 1;
    /* The renderer caches bound resources by ID. Drop those references before
     * the client can reuse an ID for a different buffer. */
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    if(c->sampler_mask) {
        uint32_t empty[UNITS]={0};
        kv3_samplers(&e,KV3_FRAGMENT,0,empty,empty,UNITS);
        for(unsigned i=0;i<UNITS;i++)if(c->sampler_mask&(1U<<i)) {
            kv3_destroy(&e,KV3_SAMPLER_VIEW,100+2*i);
            kv3_destroy(&e,KV3_SAMPLER_STATE,101+2*i);
        }
    }
    kv3_vertex_buffers(&e,NULL,0);
    kv3_index_buffer(&e,0,0,0);
    if(!submit(c,&e))return 0;
    c->sampler_mask=0;
    if(virgl_client_resource_destroy(c->client,id)<0) {
        gpu_lost(c);
        return 0;
    }
    c->resource_mask&=~(1U<<id);
    return 1;
}
static int upload(kilons_gles2_context *c,uint32_t id,const void *data,size_t n,
                  size_t offset) {
    if(virgl_client_resource_write(c->client,id,offset,data,n)<0 ||
       virgl_client_resource_transfer(c->client,id,KGPU_TO_HOST)<0) {
        gpu_lost(c);
        return 0;
    }
    return 1;
}
static float clamp01(float x) {
    return !(x>0) ? 0 : x>=1 ? 1 : x;
}
static GLuint new_name(kilons_gles2_context *c) {
    if(!c->next_name || c->next_name==UINT_MAX) {
        error_at(c,GL_OUT_OF_MEMORY);
        return 0;
    }
    return c->next_name++;
}
static struct buffer *buffer_find(kilons_gles2_context *c,GLuint n) {
    if(n)for(unsigned i=0;i<BUFFERS;i++)if(c->buffers[i].name==n)return &c->buffers[i];
    return NULL;
}
static struct texture *texture_find(kilons_gles2_context *c,GLuint n) {
    if(n)for(unsigned i=0;i<TEXTURES;i++)if(c->textures[i].name==n)return &c->textures[i];
    return NULL;
}
static struct framebuffer *framebuffer_find(kilons_gles2_context *c,GLuint n) {
    if(n)for(unsigned i=0;i<FRAMEBUFFERS;i++)if(c->framebuffers[i].name==n)return &c->framebuffers[i];
    return NULL;
}
static struct renderbuffer *renderbuffer_find(kilons_gles2_context *c,GLuint n) {
    if(n)for(unsigned i=0;i<RENDERBUFFERS;i++)if(c->renderbuffers[i].name==n)return &c->renderbuffers[i];
    return NULL;
}
static GLenum framebuffer_status(const struct framebuffer *f) {
    if(!f)return GL_FRAMEBUFFER_COMPLETE;
    if(!f->texture && !f->color && !f->depth && !f->stencil)
        return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT;
    unsigned w=0,h=0;
    if(f->texture) {w=(unsigned)f->texture->width;h=(unsigned)f->texture->height;}
    else if(f->color) {w=(unsigned)f->color->width;h=(unsigned)f->color->height;}
    else if(f->depth) {w=(unsigned)f->depth->width;h=(unsigned)f->depth->height;}
    else {w=(unsigned)f->stencil->width;h=(unsigned)f->stencil->height;}
    if(!w || !h || (f->texture && !f->texture->resource) ||
       (f->color && (!f->color->resource || f->color->format!=GL_RGBA8)) ||
       (f->depth && (!f->depth->resource || f->depth->format==GL_RGBA8)) ||
       (f->stencil && (!f->stencil->resource || f->stencil->format!=GL_DEPTH24_STENCIL8)))
        return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
    if((f->color && ((unsigned)f->color->width!=w || (unsigned)f->color->height!=h)) ||
       (f->depth && ((unsigned)f->depth->width!=w || (unsigned)f->depth->height!=h)) ||
       (f->stencil && ((unsigned)f->stencil->width!=w || (unsigned)f->stencil->height!=h)))
        return GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS;
    /* The virgl target uses one packed depth/stencil surface. */
    if((!f->texture && !f->color) || (f->stencil && f->depth!=f->stencil))
        return GL_FRAMEBUFFER_UNSUPPORTED;
    return GL_FRAMEBUFFER_COMPLETE;
}
/* Detach old surfaces before their resources can be released or replaced. */
static int activate_framebuffer(kilons_gles2_context *c) {
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    kv3_framebuffer_depth(&e,c->default_color_surface,c->default_depth_surface);
    if(c->user_surfaces&1)kv3_destroy(&e,KV3_SURFACE,USER_COLOR);
    if(c->user_surfaces&2)kv3_destroy(&e,KV3_SURFACE,USER_DEPTH);
    if(!submit(c,&e))return 0;
    c->user_surfaces=0;c->target_color=c->default_color;c->target_bgra=1;
    c->target_width=c->width;c->target_height=c->height;c->fixed_dirty=1;
    struct framebuffer *f=c->framebuffer;
    if(!f || framebuffer_status(f)!=GL_FRAMEBUFFER_COMPLETE)return 1;
    uint32_t color=f->texture?f->texture->resource:f->color->resource;
    unsigned w=f->texture?(unsigned)f->texture->width:(unsigned)f->color->width;
    unsigned h=f->texture?(unsigned)f->texture->height:(unsigned)f->color->height;
    struct renderbuffer *depth=f->depth?f->depth:f->stencil;
    kv3_begin(&e,&s);
    kv3_surface(&e,USER_COLOR,color,KGPU_RGBA8);
    if(depth)kv3_surface(&e,USER_DEPTH,depth->resource,KGPU_Z24S8);
    kv3_framebuffer_depth(&e,USER_COLOR,depth?USER_DEPTH:0);
    if(!submit(c,&e))return 0;
    c->user_surfaces=depth?3:1;c->target_color=color;c->target_bgra=0;
    c->target_width=w;c->target_height=h;
    return 1;
}
static int framebuffer_ready(kilons_gles2_context *c) {
    if(framebuffer_status(c->framebuffer)!=GL_FRAMEBUFFER_COMPLETE) {
        error_at(c,GL_INVALID_FRAMEBUFFER_OPERATION);return 0;
    }
    return 1;
}
static void framebuffer_written(kilons_gles2_context *c) {
    if(c->framebuffer && c->framebuffer->texture)c->framebuffer->texture->gpu_dirty=1;
}
static struct shader *shader_find(kilons_gles2_context *c,GLuint n) {
    if(n)for(unsigned i=0;i<SHADERS;i++)if(c->shaders[i].name==n)return &c->shaders[i];
    return NULL;
}
static struct program *program_find(kilons_gles2_context *c,GLuint n) {
    if(n)for(unsigned i=0;i<PROGRAMS;i++)if(c->programs[i].name==n)return &c->programs[i];
    return NULL;
}
static struct buffer **buffer_target(kilons_gles2_context *c,GLenum target) {
    if(target==GL_ARRAY_BUFFER)return &c->array;
    if(target==GL_ELEMENT_ARRAY_BUFFER)return &c->elements;
    error_at(c,GL_INVALID_ENUM);
    return NULL;
}
static void log_set(char dest[160],const char *s) {
    size_t n=strlen(s);
    if(n>=160)n=159;
    memcpy(dest,s,n);dest[n]=0;
}
static void copy_text(const char *s,GLsizei size,GLsizei *length,GLchar *out) {
    if(length)*length=0;
    if(size<=0 || !out)return;
    size_t n=s?strlen(s):0;
    if(n>(size_t)size-1)n=(size_t)size-1;
    if(n)memcpy(out,s,n);
    out[n]=0;
    if(length)*length=(GLsizei)n;
}

kilons_gles2_context *kilons_gles2_create(const char *device,unsigned width,unsigned height) {
    if(!width || !height || width>VIRGL_CLIENT_MAX_TEXTURE_DIMENSION ||
       height>VIRGL_CLIENT_MAX_TEXTURE_DIMENSION || width>KGPU_MAX_PIXELS/height) {
        errno=EINVAL;
        return NULL;
    }
    kilons_gles2_context *c=calloc(1,sizeof *c);
    if(!c)return NULL;
    c->width=width;c->height=height;c->target_width=width;c->target_height=height;
    c->default_color=COLOR;c->default_depth=DEPTH;
    c->default_color_surface=SURFACE_COLOR;c->default_depth_surface=SURFACE_DEPTH;
    c->target_color=COLOR;c->target_bgra=1;c->next_name=1;c->next_shader=FIRST_SHADER;
    c->depth_func=GL_LESS;c->depth_write=1;c->blend_src=GL_ONE;c->blend_dst=GL_ZERO;
    for(unsigned i=0;i<2;i++)c->stencil[i]=(struct stencil_face){
        GL_ALWAYS,GL_KEEP,GL_KEEP,GL_KEEP,0,255,255};
    c->clear_depth=1;c->far_z=1;c->pack=4;c->unpack=4;c->fixed_dirty=1;
    c->viewport=(struct rect){0,0,(GLsizei)width,(GLsizei)height};
    c->clip=c->viewport;
    for(unsigned i=0;i<ATTRS;i++) {
        c->attribs[i].value[3]=1;
        c->attribs[i].size=4;
        c->attribs[i].type=GL_FLOAT;
    }
    c->client=virgl_client_open(device);
    if(!c->client)goto failed;
    if(!resource_new(c,width,height,KGPU_BGRA8) ||
       !resource_new(c,width,height,KGPU_Z24S8))goto failed;
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    kv3_surface(&e,SURFACE_COLOR,COLOR,KGPU_BGRA8);
    kv3_surface(&e,SURFACE_DEPTH,DEPTH,KGPU_Z24S8);
    kv3_framebuffer_depth(&e,SURFACE_COLOR,SURFACE_DEPTH);
    if(!submit(c,&e))goto failed;
    return c;
failed: {
        int saved=errno?errno:EIO;
        if(c->client)virgl_client_close(c->client);
        free(c);
        errno=saved;
        return NULL;
    }
}
/* Replace the default framebuffer without destroying GL objects. Allocate
 * both resources first; an exhausted resource table leaves the old target
 * usable. A failed GPU submission can have executed partially and loses the
 * context, as with other commands. */
int kilons_gles2_resize(kilons_gles2_context *c,unsigned width,unsigned height) {
    if(!c || !width || !height || width>VIRGL_CLIENT_MAX_TEXTURE_DIMENSION ||
       height>VIRGL_CLIENT_MAX_TEXTURE_DIMENSION || width>KGPU_MAX_PIXELS/height) {
        errno=EINVAL;return -1;
    }
    if(c->lost){errno=EIO;return -1;}
    if(c->width==width && c->height==height)return 0;
    uint32_t color=resource_new(c,width,height,KGPU_BGRA8);
    if(!color){errno=c->lost?EIO:ENOSPC;return -1;}
    uint32_t depth=resource_new(c,width,height,KGPU_Z24S8);
    if(!depth) {
        if(!c->lost)(void)resource_drop(c,color);
        errno=c->lost?EIO:ENOSPC;return -1;
    }
    uint32_t cs=c->default_color_surface==SURFACE_COLOR?9U:SURFACE_COLOR;
    uint32_t ds=c->default_depth_surface==SURFACE_DEPTH?10U:SURFACE_DEPTH;
    struct kgpu_submit stream;struct kv3_encoder e;
    kv3_begin(&e,&stream);
    kv3_surface(&e,cs,color,KGPU_BGRA8);
    kv3_surface(&e,ds,depth,KGPU_Z24S8);
    if(!c->framebuffer)kv3_framebuffer_depth(&e,cs,ds);
    kv3_destroy(&e,KV3_SURFACE,c->default_color_surface);
    kv3_destroy(&e,KV3_SURFACE,c->default_depth_surface);
    if(!submit(c,&e)){errno=EIO;return -1;}
    uint32_t old_color=c->default_color,old_depth=c->default_depth;
    c->default_color=color;c->default_depth=depth;
    c->default_color_surface=cs;c->default_depth_surface=ds;
    c->width=width;c->height=height;
    if(!c->framebuffer) {
        c->target_color=color;c->target_width=width;c->target_height=height;
    }
    c->fixed_dirty=1;
    if(!resource_drop(c,old_color) || !resource_drop(c,old_depth)) {
        errno=EIO;return -1;
    }
    return 0;
}
int kilons_gles2_read_default(kilons_gles2_context *c,void *pixels,size_t bytes) {
    if(!c || !pixels || bytes!=(size_t)c->width*c->height*4U) {errno=EINVAL;return -1;}
    if(c->lost){errno=EIO;return -1;}
    if(virgl_client_resource_transfer(c->client,c->default_color,KGPU_FROM_HOST)<0 ||
       virgl_client_resource_read(c->client,c->default_color,0,pixels,bytes)<0) {
        gpu_lost(c);errno=EIO;return -1;
    }
    unsigned char *p=pixels;
    for(size_t i=0;i<bytes;i+=4) {unsigned char b=p[i];p[i]=p[i+2];p[i+2]=b;}
    return 0;
}
void kilons_gles2_make_current(kilons_gles2_context *c) {current=c;}
int kilons_gles2_destroy(kilons_gles2_context *c) {
    if(!c)return 0;
    if(current==c)current=NULL;
    for(unsigned i=0;i<BUFFERS;i++)free(c->buffers[i].data);
    for(unsigned i=0;i<TEXTURES;i++)free(c->textures[i].data);
    for(unsigned i=0;i<SHADERS;i++) {free(c->shaders[i].source);free(c->shaders[i].info);}
    for(unsigned i=0;i<PROGRAMS;i++)free(c->programs[i].layout);
    int result=virgl_client_close(c->client);
    int saved=errno;
    free(c);
    if(result<0)errno=saved;
    return result;
}
GLenum glGetError(void) {
    if(!current)return GL_NO_ERROR;
    GLenum e=current->error;
    current->error=GL_NO_ERROR;
    return e;
}
const GLubyte *glGetString(GLenum name) {
    kilons_gles2_context *c=context();
    if(!c)return NULL;
    switch(name) {
    case GL_VENDOR:return (const GLubyte *)"kilons";
    case GL_RENDERER:return (const GLubyte *)"virgl";
    case GL_VERSION:return (const GLubyte *)"OpenGL ES 2.0 kilons subset";
    case GL_SHADING_LANGUAGE_VERSION:return (const GLubyte *)"OpenGL ES GLSL ES 1.00 kilons subset";
    case GL_EXTENSIONS:return (const GLubyte *)"GL_OES_packed_depth_stencil GL_KILONS_shader_tgsi";
    default:error_at(c,GL_INVALID_ENUM);return NULL;
    }
}
void glGetIntegerv(GLenum pname,GLint *v) {
    kilons_gles2_context *c=context();
    if(!c || !v)return;
    switch(pname) {
    case GL_MAX_VERTEX_ATTRIBS:*v=ATTRS;break;
    case GL_PACK_ALIGNMENT:*v=c->pack;break;
    case GL_DEPTH_FUNC:*v=(GLint)c->depth_func;break;
    case GL_DEPTH_WRITEMASK:*v=c->depth_write;break;
    case GL_STENCIL_CLEAR_VALUE:*v=(GLint)c->clear_stencil;break;
    case GL_STENCIL_FUNC:*v=(GLint)c->stencil[0].func;break;
    case GL_STENCIL_REF:*v=(GLint)c->stencil[0].ref;break;
    case GL_STENCIL_VALUE_MASK:*v=(GLint)c->stencil[0].mask;break;
    case GL_STENCIL_WRITEMASK:*v=(GLint)c->stencil[0].write;break;
    case GL_STENCIL_FAIL:*v=(GLint)c->stencil[0].fail;break;
    case GL_STENCIL_PASS_DEPTH_FAIL:*v=(GLint)c->stencil[0].zfail;break;
    case GL_STENCIL_PASS_DEPTH_PASS:*v=(GLint)c->stencil[0].zpass;break;
    case GL_ARRAY_BUFFER_BINDING:*v=c->array?(GLint)c->array->name:0;break;
    case GL_ELEMENT_ARRAY_BUFFER_BINDING:*v=c->elements?(GLint)c->elements->name:0;break;
    case GL_CURRENT_PROGRAM:*v=c->program?(GLint)c->program->name:0;break;
    case GL_ACTIVE_TEXTURE:*v=(GLint)(GL_TEXTURE0+c->active_texture);break;
    case GL_TEXTURE_BINDING_2D:*v=c->bound_textures[c->active_texture]?
        (GLint)c->bound_textures[c->active_texture]->name:0;break;
    case GL_MAX_TEXTURE_IMAGE_UNITS:*v=UNITS;break;
    case GL_FRAMEBUFFER_BINDING:*v=c->framebuffer?(GLint)c->framebuffer->name:0;break;
    case GL_RENDERBUFFER_BINDING:*v=c->renderbuffer?(GLint)c->renderbuffer->name:0;break;
    case GL_MAX_RENDERBUFFER_SIZE:*v=1024;break;
    case GL_VIEWPORT:
        v[0]=c->viewport.x;v[1]=c->viewport.y;v[2]=c->viewport.w;v[3]=c->viewport.h;break;
    case GL_SCISSOR_BOX:
        v[0]=c->clip.x;v[1]=c->clip.y;v[2]=c->clip.w;v[3]=c->clip.h;break;
    default:error_at(c,GL_INVALID_ENUM);break;
    }
}
void glGetFloatv(GLenum pname,GLfloat *v) {
    kilons_gles2_context *c=context();
    if(!c || !v)return;
    if(pname==GL_COLOR_CLEAR_VALUE)memcpy(v,c->clear_color,sizeof c->clear_color);
    else if(pname==GL_DEPTH_CLEAR_VALUE)*v=c->clear_depth;
    else error_at(c,GL_INVALID_ENUM);
}
static int *cap_flag(kilons_gles2_context *c,GLenum cap) {
    switch(cap) {
    case GL_DEPTH_TEST:return &c->depth_test;
    case GL_STENCIL_TEST:return &c->stencil_test;
    case GL_BLEND:return &c->blend;
    case GL_SCISSOR_TEST:return &c->scissor;
    default:error_at(c,GL_INVALID_ENUM);return NULL;
    }
}
static void set_cap(GLenum cap,int value) {
    kilons_gles2_context *c=context();
    if(!c)return;
    int *p=cap_flag(c,cap);
    if(p && *p!=value){*p=value;c->fixed_dirty=1;}
}
void glEnable(GLenum cap) {set_cap(cap,1);}
void glDisable(GLenum cap) {set_cap(cap,0);}
GLboolean glIsEnabled(GLenum cap) {
    kilons_gles2_context *c=context();
    if(!c)return GL_FALSE;
    int *p=cap_flag(c,cap);
    return p?(GLboolean)*p:GL_FALSE;
}
void glViewport(GLint x,GLint y,GLsizei w,GLsizei h) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(w<0 || h<0 || w>16384 || h>16384){error_at(c,GL_INVALID_VALUE);return;}
    c->viewport=(struct rect){x,y,w,h};c->fixed_dirty=1;
}
void glScissor(GLint x,GLint y,GLsizei w,GLsizei h) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(w<0 || h<0){error_at(c,GL_INVALID_VALUE);return;}
    c->clip=(struct rect){x,y,w,h};c->fixed_dirty=1;
}
void glBlendFunc(GLenum s,GLenum d) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(!((s==GL_ONE && d==GL_ZERO) ||
         (s==GL_SRC_ALPHA && d==GL_ONE_MINUS_SRC_ALPHA))) {
        error_at(c,GL_INVALID_ENUM);return;
    }
    c->blend_src=s;c->blend_dst=d;c->fixed_dirty=1;
}
void glDepthFunc(GLenum f) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(f<GL_NEVER || f>GL_ALWAYS){error_at(c,GL_INVALID_ENUM);return;}
    c->depth_func=f;c->fixed_dirty=1;
}
void glDepthMask(GLboolean flag) {
    kilons_gles2_context *c=context();
    if(c){c->depth_write=!!flag;c->fixed_dirty=1;}
}
void glDepthRangef(GLclampf n,GLclampf f) {
    kilons_gles2_context *c=context();
    if(c){c->near_z=clamp01(n);c->far_z=clamp01(f);c->fixed_dirty=1;}
}
void glClearColor(GLclampf r,GLclampf g,GLclampf b,GLclampf a) {
    kilons_gles2_context *c=context();
    if(c){c->clear_color[0]=clamp01(r);c->clear_color[1]=clamp01(g);
          c->clear_color[2]=clamp01(b);c->clear_color[3]=clamp01(a);}
}
void glClearDepthf(GLclampf d) {
    kilons_gles2_context *c=context();
    if(c)c->clear_depth=clamp01(d);
}
void glClearStencil(GLint value) {
    kilons_gles2_context *c=context();
    if(c)c->clear_stencil=(unsigned)value&255U;
}
static int stencil_faces(kilons_gles2_context *c,GLenum face) {
    if(face==GL_FRONT)return 1;
    if(face==GL_BACK)return 2;
    if(face==GL_FRONT_AND_BACK)return 3;
    error_at(c,GL_INVALID_ENUM);return 0;
}
static int stencil_operation(GLenum op) {
    return op==GL_KEEP || op==GL_ZERO || op==GL_REPLACE || op==GL_INCR ||
           op==GL_DECR || op==GL_INCR_WRAP || op==GL_DECR_WRAP || op==GL_INVERT;
}
void glStencilFuncSeparate(GLenum face,GLenum func,GLint ref,GLuint mask) {
    kilons_gles2_context *c=context();if(!c)return;
    int sides=stencil_faces(c,face);
    if(!sides)return;
    if(func<GL_NEVER || func>GL_ALWAYS){error_at(c,GL_INVALID_ENUM);return;}
    for(int i=0;i<2;i++)if(sides&(1<<i)) {
        c->stencil[i].func=func;c->stencil[i].ref=ref<0?0:ref>255?255:(unsigned)ref;
        c->stencil[i].mask=mask;
    }
    c->fixed_dirty=1;
}
void glStencilOpSeparate(GLenum face,GLenum fail,GLenum zfail,GLenum zpass) {
    kilons_gles2_context *c=context();if(!c)return;
    int sides=stencil_faces(c,face);
    if(!sides)return;
    if(!stencil_operation(fail) || !stencil_operation(zfail) || !stencil_operation(zpass)) {
        error_at(c,GL_INVALID_ENUM);return;
    }
    for(int i=0;i<2;i++)if(sides&(1<<i)) {
        c->stencil[i].fail=fail;c->stencil[i].zfail=zfail;c->stencil[i].zpass=zpass;
    }
    c->fixed_dirty=1;
}
void glStencilMaskSeparate(GLenum face,GLuint mask) {
    kilons_gles2_context *c=context();if(!c)return;
    int sides=stencil_faces(c,face);
    for(int i=0;i<2;i++)if(sides&(1<<i))c->stencil[i].write=mask;
    if(sides)c->fixed_dirty=1;
}
void glStencilFunc(GLenum func,GLint ref,GLuint mask) {
    glStencilFuncSeparate(GL_FRONT_AND_BACK,func,ref,mask);
}
void glStencilOp(GLenum fail,GLenum zfail,GLenum zpass) {
    glStencilOpSeparate(GL_FRONT_AND_BACK,fail,zfail,zpass);
}
void glStencilMask(GLuint mask) {glStencilMaskSeparate(GL_FRONT_AND_BACK,mask);}
void glPixelStorei(GLenum pname,GLint value) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(pname!=GL_PACK_ALIGNMENT && pname!=GL_UNPACK_ALIGNMENT){error_at(c,GL_INVALID_ENUM);return;}
    if(value!=1 && value!=2 && value!=4 && value!=8){error_at(c,GL_INVALID_VALUE);return;}
    if(pname==GL_PACK_ALIGNMENT)c->pack=value;else c->unpack=value;
}

void glGenFramebuffers(GLsizei n,GLuint *names) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(n<0 || (n && !names)){error_at(c,GL_INVALID_VALUE);return;}
    unsigned free_count=0;
    for(unsigned i=0;i<FRAMEBUFFERS;i++)if(!c->framebuffers[i].name)free_count++;
    if((unsigned)n>free_count || (unsigned)n>=UINT_MAX-c->next_name) {
        for(GLsizei i=0;i<n;i++)names[i]=0;
        error_at(c,GL_OUT_OF_MEMORY);return;
    }
    for(GLsizei j=0;j<n;j++)for(unsigned i=0;i<FRAMEBUFFERS;i++)if(!c->framebuffers[i].name) {
        names[j]=c->framebuffers[i].name=new_name(c);break;
    }
}
GLboolean glIsFramebuffer(GLuint name) {
    kilons_gles2_context *c=context();
    struct framebuffer *f=c?framebuffer_find(c,name):NULL;
    return f && f->bound?GL_TRUE:GL_FALSE;
}
void glBindFramebuffer(GLenum target,GLuint name) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(target!=GL_FRAMEBUFFER){error_at(c,GL_INVALID_ENUM);return;}
    struct framebuffer *f=framebuffer_find(c,name);
    if(name && !f){error_at(c,GL_INVALID_OPERATION);return;}
    if(c->framebuffer==f)return;
    c->framebuffer=f;
    if(f)f->bound=1;
    (void)activate_framebuffer(c);
}
void glDeleteFramebuffers(GLsizei n,const GLuint *names) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(n<0 || (n && !names)){error_at(c,GL_INVALID_VALUE);return;}
    for(GLsizei i=0;i<n;i++) {
        struct framebuffer *f=framebuffer_find(c,names[i]);
        if(!f)continue;
        if(c->framebuffer==f) {
            c->framebuffer=NULL;
            if(!activate_framebuffer(c))return;
        }
        *f=(struct framebuffer){0};
    }
}
GLenum glCheckFramebufferStatus(GLenum target) {
    kilons_gles2_context *c=context();
    if(!c)return 0;
    if(target!=GL_FRAMEBUFFER){error_at(c,GL_INVALID_ENUM);return 0;}
    return framebuffer_status(c->framebuffer);
}
static struct framebuffer *attachment_target(kilons_gles2_context *c,GLenum target,GLenum attachment) {
    if(target!=GL_FRAMEBUFFER || (attachment!=GL_COLOR_ATTACHMENT0 &&
       attachment!=GL_DEPTH_ATTACHMENT && attachment!=GL_STENCIL_ATTACHMENT &&
       attachment!=GL_DEPTH_STENCIL_ATTACHMENT)) {
        error_at(c,GL_INVALID_ENUM);return NULL;
    }
    if(!c->framebuffer){error_at(c,GL_INVALID_OPERATION);return NULL;}
    return c->framebuffer;
}
void glFramebufferTexture2D(GLenum target,GLenum attachment,GLenum textarget,
                            GLuint name,GLint level) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct framebuffer *f=attachment_target(c,target,attachment);
    if(!f)return;
    if(textarget!=GL_TEXTURE_2D){error_at(c,GL_INVALID_ENUM);return;}
    if(level!=0){error_at(c,GL_INVALID_VALUE);return;}
    if(attachment!=GL_COLOR_ATTACHMENT0){error_at(c,GL_INVALID_OPERATION);return;}
    struct texture *t=texture_find(c,name);
    if(name && (!t || !t->bound)){error_at(c,GL_INVALID_OPERATION);return;}
    f->texture=t;f->color=NULL;
    (void)activate_framebuffer(c);
}
void glGenRenderbuffers(GLsizei n,GLuint *names) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(n<0 || (n && !names)){error_at(c,GL_INVALID_VALUE);return;}
    unsigned free_count=0;
    for(unsigned i=0;i<RENDERBUFFERS;i++)if(!c->renderbuffers[i].name)free_count++;
    if((unsigned)n>free_count || (unsigned)n>=UINT_MAX-c->next_name) {
        for(GLsizei i=0;i<n;i++)names[i]=0;
        error_at(c,GL_OUT_OF_MEMORY);return;
    }
    for(GLsizei j=0;j<n;j++)for(unsigned i=0;i<RENDERBUFFERS;i++)if(!c->renderbuffers[i].name) {
        names[j]=c->renderbuffers[i].name=new_name(c);break;
    }
}
GLboolean glIsRenderbuffer(GLuint name) {
    kilons_gles2_context *c=context();
    struct renderbuffer *r=c?renderbuffer_find(c,name):NULL;
    return r && r->bound?GL_TRUE:GL_FALSE;
}
void glBindRenderbuffer(GLenum target,GLuint name) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(target!=GL_RENDERBUFFER){error_at(c,GL_INVALID_ENUM);return;}
    struct renderbuffer *r=renderbuffer_find(c,name);
    if(name && !r){error_at(c,GL_INVALID_OPERATION);return;}
    c->renderbuffer=r;
    if(r)r->bound=1;
}
void glDeleteRenderbuffers(GLsizei n,const GLuint *names) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(n<0 || (n && !names)){error_at(c,GL_INVALID_VALUE);return;}
    for(GLsizei i=0;i<n;i++) {
        struct renderbuffer *r=renderbuffer_find(c,names[i]);
        if(!r)continue;
        if(c->renderbuffer==r)c->renderbuffer=NULL;
        int active=0;
        for(unsigned j=0;j<FRAMEBUFFERS;j++) {
            struct framebuffer *f=&c->framebuffers[j];
            if(f->color==r){f->color=NULL;if(f==c->framebuffer)active=1;}
            if(f->depth==r){f->depth=NULL;if(f==c->framebuffer)active=1;}
            if(f->stencil==r){f->stencil=NULL;if(f==c->framebuffer)active=1;}
        }
        if(active && !activate_framebuffer(c))return;
        if(!resource_drop(c,r->resource))return;
        *r=(struct renderbuffer){0};
    }
}
void glRenderbufferStorage(GLenum target,GLenum format,GLsizei w,GLsizei h) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(target!=GL_RENDERBUFFER){error_at(c,GL_INVALID_ENUM);return;}
    if(format!=GL_RGBA8 && format!=GL_RGBA4 && format!=GL_DEPTH_COMPONENT16 &&
       format!=GL_DEPTH_COMPONENT24 && format!=GL_DEPTH24_STENCIL8) {
        error_at(c,GL_INVALID_ENUM);return;
    }
    if(w<0 || h<0 || w>1024 || h>1024 || (h && (unsigned)w>KGPU_MAX_PIXELS/(unsigned)h)) {
        error_at(c,GL_INVALID_VALUE);return;
    }
    struct renderbuffer *r=c->renderbuffer;
    if(!r){error_at(c,GL_INVALID_OPERATION);return;}
    int active=c->framebuffer && (c->framebuffer->color==r ||
        c->framebuffer->depth==r || c->framebuffer->stencil==r);
    if(active) {
        uint32_t saved=r->resource;r->resource=0;
        int ok=activate_framebuffer(c);r->resource=saved;
        if(!ok)return;
    }
    if(!resource_drop(c,r->resource))return;
    r->resource=0;r->width=r->height=0;r->format=0;
    int color=format==GL_RGBA8 || format==GL_RGBA4;
    if(w && h) {
        r->resource=resource_new(c,(unsigned)w,(unsigned)h,color?KGPU_RGBA8:KGPU_Z24S8);
        if(!r->resource)return;
    }
    r->width=w;r->height=h;
    /* Color storage is RGBA8 on this backend, including RGBA4 requests. */
    r->format=color?GL_RGBA8:format;
    if(active)(void)activate_framebuffer(c);
}
void glGetRenderbufferParameteriv(GLenum target,GLenum pname,GLint *value) {
    kilons_gles2_context *c=context();
    if(!c || !value)return;
    if(target!=GL_RENDERBUFFER){error_at(c,GL_INVALID_ENUM);return;}
    struct renderbuffer *r=c->renderbuffer;
    if(!r){error_at(c,GL_INVALID_OPERATION);return;}
    switch(pname) {
    case GL_RENDERBUFFER_WIDTH:*value=r->width;break;
    case GL_RENDERBUFFER_HEIGHT:*value=r->height;break;
    case GL_RENDERBUFFER_INTERNAL_FORMAT:*value=(GLint)r->format;break;
    default:error_at(c,GL_INVALID_ENUM);break;
    }
}
void glFramebufferRenderbuffer(GLenum target,GLenum attachment,GLenum rbtarget,GLuint name) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct framebuffer *f=attachment_target(c,target,attachment);
    if(!f)return;
    if(rbtarget!=GL_RENDERBUFFER){error_at(c,GL_INVALID_ENUM);return;}
    struct renderbuffer *r=renderbuffer_find(c,name);
    if(name && (!r || !r->bound)){error_at(c,GL_INVALID_OPERATION);return;}
    if(attachment==GL_COLOR_ATTACHMENT0){f->color=r;f->texture=NULL;}
    if(attachment==GL_DEPTH_ATTACHMENT || attachment==GL_DEPTH_STENCIL_ATTACHMENT)f->depth=r;
    if(attachment==GL_STENCIL_ATTACHMENT || attachment==GL_DEPTH_STENCIL_ATTACHMENT)f->stencil=r;
    (void)activate_framebuffer(c);
}
void glGetFramebufferAttachmentParameteriv(GLenum target,GLenum attachment,GLenum pname,GLint *value) {
    kilons_gles2_context *c=context();
    if(!c || !value)return;
    struct framebuffer *f=attachment_target(c,target,attachment);
    if(!f)return;
    struct texture *t=attachment==GL_COLOR_ATTACHMENT0?f->texture:NULL;
    struct renderbuffer *r=attachment==GL_COLOR_ATTACHMENT0?f->color:
        attachment==GL_DEPTH_ATTACHMENT?f->depth:
        attachment==GL_STENCIL_ATTACHMENT?f->stencil:
        f->depth==f->stencil?f->depth:NULL;
    switch(pname) {
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE:*value=t?GL_TEXTURE:r?GL_RENDERBUFFER:GL_NONE;break;
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME:
        if(!t && !r){error_at(c,GL_INVALID_OPERATION);return;}
        *value=(GLint)(t?t->name:r->name);break;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL:
        if(!t){error_at(c,GL_INVALID_OPERATION);return;}
        *value=0;break;
    default:error_at(c,GL_INVALID_ENUM);break;
    }
}

void glGenBuffers(GLsizei n,GLuint *names) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(n<0 || (n && !names)){error_at(c,GL_INVALID_VALUE);return;}
    unsigned available=0;
    for(unsigned i=0;i<BUFFERS;i++)if(!c->buffers[i].name)available++;
    if((unsigned)n>available || (unsigned)n>=UINT_MAX-c->next_name) {
        for(GLsizei i=0;i<n;i++)names[i]=0;
        error_at(c,GL_OUT_OF_MEMORY);return;
    }
    for(GLsizei k=0;k<n;k++) {
        for(unsigned i=0;i<BUFFERS;i++)if(!c->buffers[i].name) {
            names[k]=c->buffers[i].name=new_name(c);break;
        }
    }
}
void glDeleteBuffers(GLsizei n,const GLuint *names) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(n<0 || (n && !names)){error_at(c,GL_INVALID_VALUE);return;}
    for(GLsizei i=0;i<n;i++) {
        struct buffer *b=buffer_find(c,names[i]);
        if(!b)continue;
        if(c->array==b)c->array=NULL;
        if(c->elements==b)c->elements=NULL;
        for(unsigned j=0;j<ATTRS;j++)if(c->attribs[j].buffer==b) {
            c->attribs[j].buffer=NULL;c->attribs[j].offset=0;
        }
        if(!resource_drop(c,b->resource))return;
        free(b->data);memset(b,0,sizeof *b);
    }
}
GLboolean glIsBuffer(GLuint name) {
    kilons_gles2_context *c=context();
    struct buffer *b=c?buffer_find(c,name):NULL;
    return b && b->bound?GL_TRUE:GL_FALSE;
}
void glBindBuffer(GLenum target,GLuint name) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct buffer **slot=buffer_target(c,target);
    if(!slot)return;
    struct buffer *b=buffer_find(c,name);
    if(name && !b){error_at(c,GL_INVALID_OPERATION);return;}
    *slot=b;
    if(b)b->bound=1;
}
static unsigned char *buffer_alloc(kilons_gles2_context *c,size_t n,const void *data) {
    unsigned char *p=calloc(1,n);
    if(!p){error_at(c,GL_OUT_OF_MEMORY);return NULL;}
    if(data)memcpy(p,data,n);
    return p;
}
void glBufferData(GLenum target,GLsizeiptr size,const void *data,GLenum usage) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct buffer **slot=buffer_target(c,target);
    if(!slot)return;
    if(!*slot){error_at(c,GL_INVALID_OPERATION);return;}
    if(size<0){error_at(c,GL_INVALID_VALUE);return;}
    if(usage!=GL_STATIC_DRAW && usage!=GL_DYNAMIC_DRAW && usage!=GL_STREAM_DRAW) {
        error_at(c,GL_INVALID_ENUM);return;
    }
    if((size_t)size>VIRGL_CLIENT_MAX_BUFFER_BYTES){error_at(c,GL_OUT_OF_MEMORY);return;}
    struct buffer *b=*slot;
    size_t n=(size_t)size;
    unsigned char *p=n?buffer_alloc(c,n,data):NULL;
    if(n && !p)return;
    if(n!=b->size) {
        if(!resource_drop(c,b->resource)){free(p);return;}
        b->resource=0;
        free(b->data);b->data=NULL;b->size=0;
        if(n) {
            b->resource=resource_new(c,(unsigned)n,1,KGPU_BUFFER);
            if(!b->resource){free(p);return;}
        }
    } else free(b->data);
    b->data=p;b->size=n;
    if(n)upload(c,b->resource,p,n,0);
}
void glBufferSubData(GLenum target,GLintptr offset,GLsizeiptr size,const void *data) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct buffer **slot=buffer_target(c,target);
    if(!slot)return;
    if(!*slot){error_at(c,GL_INVALID_OPERATION);return;}
    struct buffer *b=*slot;
    if(offset<0 || size<0 || (size && !data) || (size_t)offset>b->size ||
       (size_t)size>b->size-(size_t)offset) {
        error_at(c,GL_INVALID_VALUE);return;
    }
    if(size && upload(c,b->resource,data,(size_t)size,(size_t)offset))
        memcpy(b->data+(size_t)offset,data,(size_t)size);
}
void glGetBufferParameteriv(GLenum target,GLenum pname,GLint *value) {
    kilons_gles2_context *c=context();
    if(!c || !value)return;
    struct buffer **slot=buffer_target(c,target);
    if(!slot)return;
    if(pname!=GL_BUFFER_SIZE){error_at(c,GL_INVALID_ENUM);return;}
    if(!*slot){error_at(c,GL_INVALID_OPERATION);return;}
    *value=(GLint)(*slot)->size;
}

/* Level-zero RGBA textures. GPU resource IDs are allocated lazily and shared
 * with vertex buffers. Sampler objects are bound for the duration of a draw. */
void glActiveTexture(GLenum texture) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(texture<GL_TEXTURE0 || texture>=GL_TEXTURE0+UNITS){error_at(c,GL_INVALID_ENUM);return;}
    c->active_texture=texture-GL_TEXTURE0;
}
void glGenTextures(GLsizei n,GLuint *names) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(n<0 || (n && !names)){error_at(c,GL_INVALID_VALUE);return;}
    unsigned available=0;
    for(unsigned i=0;i<TEXTURES;i++)if(!c->textures[i].name)available++;
    if((unsigned)n>available || (unsigned)n>=UINT_MAX-c->next_name) {
        for(GLsizei i=0;i<n;i++)names[i]=0;
        error_at(c,GL_OUT_OF_MEMORY);return;
    }
    for(GLsizei j=0;j<n;j++)for(unsigned i=0;i<TEXTURES;i++)if(!c->textures[i].name) {
        struct texture *t=&c->textures[i];
        *t=(struct texture){.name=new_name(c),.min_filter=GL_NEAREST,.mag_filter=GL_LINEAR,
                            .wrap_s=GL_REPEAT,.wrap_t=GL_REPEAT};
        names[j]=t->name;break;
    }
}
void glDeleteTextures(GLsizei n,const GLuint *names) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(n<0 || (n && !names)){error_at(c,GL_INVALID_VALUE);return;}
    for(GLsizei i=0;i<n;i++) {
        struct texture *t=texture_find(c,names[i]);
        if(!t)continue;
        for(unsigned j=0;j<UNITS;j++)if(c->bound_textures[j]==t)c->bound_textures[j]=NULL;
        int active=c->framebuffer && c->framebuffer->texture==t;
        for(unsigned j=0;j<FRAMEBUFFERS;j++)if(c->framebuffers[j].texture==t)
            c->framebuffers[j].texture=NULL;
        if(active && !activate_framebuffer(c))return;
        if(!resource_drop(c,t->resource))return;
        free(t->data);*t=(struct texture){0};
    }
}
GLboolean glIsTexture(GLuint name) {
    kilons_gles2_context *c=context();
    struct texture *t=c?texture_find(c,name):NULL;
    return t && t->bound?GL_TRUE:GL_FALSE;
}
void glBindTexture(GLenum target,GLuint name) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(target!=GL_TEXTURE_2D){error_at(c,GL_INVALID_ENUM);return;}
    struct texture *t=texture_find(c,name);
    if(name && !t){error_at(c,GL_INVALID_OPERATION);return;}
    c->bound_textures[c->active_texture]=t;
    if(t)t->bound=1;
}
static struct texture *bound_texture(kilons_gles2_context *c,GLenum target) {
    if(target!=GL_TEXTURE_2D){error_at(c,GL_INVALID_ENUM);return NULL;}
    struct texture *t=c->bound_textures[c->active_texture];
    if(!t)error_at(c,GL_INVALID_OPERATION);
    return t;
}
void glTexParameteri(GLenum target,GLenum pname,GLint param) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct texture *t=bound_texture(c,target);
    if(!t)return;
    GLenum value=(GLenum)param;
    if(pname==GL_TEXTURE_MIN_FILTER || pname==GL_TEXTURE_MAG_FILTER) {
        if(value!=GL_NEAREST && value!=GL_LINEAR){error_at(c,GL_INVALID_ENUM);return;}
        if(pname==GL_TEXTURE_MIN_FILTER)t->min_filter=value;else t->mag_filter=value;
    } else if(pname==GL_TEXTURE_WRAP_S || pname==GL_TEXTURE_WRAP_T) {
        if(value!=GL_REPEAT && value!=GL_CLAMP_TO_EDGE && value!=GL_MIRRORED_REPEAT) {
            error_at(c,GL_INVALID_ENUM);return;
        }
        if(pname==GL_TEXTURE_WRAP_S)t->wrap_s=value;else t->wrap_t=value;
    } else error_at(c,GL_INVALID_ENUM);
}
void glGetTexParameteriv(GLenum target,GLenum pname,GLint *value) {
    kilons_gles2_context *c=context();
    if(!c || !value)return;
    struct texture *t=bound_texture(c,target);
    if(!t)return;
    switch(pname) {
    case GL_TEXTURE_MIN_FILTER:*value=(GLint)t->min_filter;break;
    case GL_TEXTURE_MAG_FILTER:*value=(GLint)t->mag_filter;break;
    case GL_TEXTURE_WRAP_S:*value=(GLint)t->wrap_s;break;
    case GL_TEXTURE_WRAP_T:*value=(GLint)t->wrap_t;break;
    default:error_at(c,GL_INVALID_ENUM);break;
    }
}
void glTexImage2D(GLenum target,GLint level,GLint internalformat,GLsizei w,GLsizei h,
                  GLint border,GLenum format,GLenum type,const void *pixels) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct texture *t=bound_texture(c,target);
    if(!t)return;
    if(level || border || w<=0 || h<=0 || w>1024 || h>1024 ||
       (unsigned)w>KGPU_MAX_PIXELS/(unsigned)h){error_at(c,GL_INVALID_VALUE);return;}
    if(internalformat!=GL_RGBA || format!=GL_RGBA || type!=GL_UNSIGNED_BYTE) {
        error_at(c,GL_INVALID_ENUM);return;
    }
    size_t bytes=(size_t)w*(size_t)h*4;
    unsigned char *data=calloc(1,bytes);
    if(!data){error_at(c,GL_OUT_OF_MEMORY);return;}
    /* RGBA rows are naturally aligned to four bytes. Unpack alignment 8
     * introduces padding for odd widths. */
    size_t row=(size_t)w*4,stride=(row+(unsigned)c->unpack-1)&~((size_t)c->unpack-1);
    if(pixels)for(int y=0;y<h;y++)memcpy(data+(size_t)y*row,(const unsigned char *)pixels+(size_t)y*stride,row);
    int resized=t->width!=w || t->height!=h;
    int active=resized && c->framebuffer && c->framebuffer->texture==t;
    if(active) {
        uint32_t saved=t->resource;t->resource=0;
        int ok=activate_framebuffer(c);t->resource=saved;
        if(!ok){free(data);return;}
    }
    if(resized) {
        if(!resource_drop(c,t->resource)){free(data);return;}
        t->resource=0;
        t->resource=resource_new(c,(unsigned)w,(unsigned)h,KGPU_RGBA8);
        if(!t->resource){free(data);free(t->data);t->data=NULL;t->width=t->height=0;return;}
    }
    free(t->data);t->data=data;t->width=w;t->height=h;t->gpu_dirty=0;
    if(upload(c,t->resource,data,bytes,0) && active)(void)activate_framebuffer(c);
}
void glTexSubImage2D(GLenum target,GLint level,GLint x,GLint y,GLsizei w,GLsizei h,
                     GLenum format,GLenum type,const void *pixels) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct texture *t=bound_texture(c,target);
    if(!t)return;
    if(level || x<0 || y<0 || w<0 || h<0 || x>t->width || y>t->height ||
       w>t->width-x || h>t->height-y || (w && h && !pixels)){error_at(c,GL_INVALID_VALUE);return;}
    if(format!=GL_RGBA || type!=GL_UNSIGNED_BYTE){error_at(c,GL_INVALID_ENUM);return;}
    if(!w || !h)return;
    if(t->gpu_dirty) {
        size_t bytes=(size_t)t->width*t->height*4;
        if(virgl_client_resource_transfer(c->client,t->resource,KGPU_FROM_HOST)<0 ||
           virgl_client_resource_read(c->client,t->resource,0,t->data,bytes)<0) {
            gpu_lost(c);return;
        }
        t->gpu_dirty=0;
    }
    size_t row=(size_t)w*4,stride=(row+(unsigned)c->unpack-1)&~((size_t)c->unpack-1);
    for(int j=0;j<h;j++)memcpy(t->data+((size_t)(y+j)*t->width+x)*4,
                               (const unsigned char *)pixels+(size_t)j*stride,row);
    (void)upload(c,t->resource,t->data,(size_t)t->width*t->height*4,0);
}
void glEnableVertexAttribArray(GLuint i) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(i>=ATTRS){error_at(c,GL_INVALID_VALUE);return;}
    c->attribs[i].enabled=1;
}
void glDisableVertexAttribArray(GLuint i) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(i>=ATTRS){error_at(c,GL_INVALID_VALUE);return;}
    c->attribs[i].enabled=0;
}
static unsigned component_bytes(GLenum type) {
    switch(type) {
    case GL_BYTE:case GL_UNSIGNED_BYTE:return 1;
    case GL_SHORT:case GL_UNSIGNED_SHORT:return 2;
    case GL_FLOAT:return 4;
    default:return 0;
    }
}
void glVertexAttribPointer(GLuint i,GLint size,GLenum type,GLboolean normalized,
                           GLsizei stride,const void *pointer) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(i>=ATTRS || size<1 || size>4 || stride<0){error_at(c,GL_INVALID_VALUE);return;}
    unsigned bytes=component_bytes(type);
    if(!bytes){error_at(c,GL_INVALID_ENUM);return;}
    uintptr_t offset=(uintptr_t)pointer;
    if(offset>UINT32_MAX || offset%bytes || (unsigned)stride%bytes) {
        error_at(c,GL_INVALID_VALUE);return;
    }
    if(!c->array){error_at(c,GL_INVALID_OPERATION);return;}
    struct attrib *a=&c->attribs[i];
    a->size=size;a->type=type;a->normalized=!!normalized;a->stride=stride;
    a->offset=offset;a->buffer=c->array;
}
void glVertexAttrib4f(GLuint i,GLfloat x,GLfloat y,GLfloat z,GLfloat w) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(i>=ATTRS){error_at(c,GL_INVALID_VALUE);return;}
    c->attribs[i].value[0]=x;c->attribs[i].value[1]=y;
    c->attribs[i].value[2]=z;c->attribs[i].value[3]=w;
}
void glVertexAttrib1f(GLuint i,GLfloat x) {glVertexAttrib4f(i,x,0,0,1);}
void glVertexAttrib2f(GLuint i,GLfloat x,GLfloat y) {glVertexAttrib4f(i,x,y,0,1);}
void glVertexAttrib3f(GLuint i,GLfloat x,GLfloat y,GLfloat z) {glVertexAttrib4f(i,x,y,z,1);}
void glGetVertexAttribiv(GLuint i,GLenum pname,GLint *out) {
    kilons_gles2_context *c=context();
    if(!c || !out)return;
    if(i>=ATTRS){error_at(c,GL_INVALID_VALUE);return;}
    struct attrib *a=&c->attribs[i];
    switch(pname) {
    case GL_VERTEX_ATTRIB_ARRAY_ENABLED:*out=a->enabled;break;
    case GL_VERTEX_ATTRIB_ARRAY_SIZE:*out=a->size;break;
    case GL_VERTEX_ATTRIB_ARRAY_STRIDE:*out=a->stride;break;
    case GL_VERTEX_ATTRIB_ARRAY_TYPE:*out=(GLint)a->type;break;
    case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED:*out=a->normalized;break;
    case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING:*out=a->buffer?(GLint)a->buffer->name:0;break;
    default:error_at(c,GL_INVALID_ENUM);break;
    }
}
void glGetVertexAttribfv(GLuint i,GLenum pname,GLfloat *out) {
    kilons_gles2_context *c=context();
    if(!c || !out)return;
    if(i>=ATTRS){error_at(c,GL_INVALID_VALUE);return;}
    if(pname!=GL_CURRENT_VERTEX_ATTRIB){error_at(c,GL_INVALID_ENUM);return;}
    memcpy(out,c->attribs[i].value,4*sizeof(float));
}
void glGetVertexAttribPointerv(GLuint i,GLenum pname,void **out) {
    kilons_gles2_context *c=context();
    if(!c || !out)return;
    if(i>=ATTRS){error_at(c,GL_INVALID_VALUE);return;}
    if(pname!=GL_VERTEX_ATTRIB_ARRAY_POINTER){error_at(c,GL_INVALID_ENUM);return;}
    *out=(void *)c->attribs[i].offset;
}

static void shader_release(struct shader *s) {
    if(!s || !s->deleted || s->refs)return;
    free(s->source);free(s->info);memset(s,0,sizeof *s);
}
GLuint glCreateShader(GLenum type) {
    kilons_gles2_context *c=context();
    if(!c)return 0;
    if(type!=GL_VERTEX_SHADER && type!=GL_FRAGMENT_SHADER) {
        error_at(c,GL_INVALID_ENUM);return 0;
    }
    for(unsigned i=0;i<SHADERS;i++)if(!c->shaders[i].name) {
        struct shader *s=&c->shaders[i];
        s->name=new_name(c);s->type=type;return s->name;
    }
    error_at(c,GL_OUT_OF_MEMORY);return 0;
}
void glDeleteShader(GLuint name) {
    kilons_gles2_context *c=context();
    if(!c || !name)return;
    struct shader *s=shader_find(c,name);
    if(!s){error_at(c,GL_INVALID_VALUE);return;}
    s->deleted=1;shader_release(s);
}
GLboolean glIsShader(GLuint name) {
    kilons_gles2_context *c=context();
    return c && shader_find(c,name)?GL_TRUE:GL_FALSE;
}
static void shader_source(GLuint name,GLsizei count,const GLchar *const *strings,
                          const GLint *lengths,int tgsi) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct shader *s=shader_find(c,name);
    if(!s){error_at(c,GL_INVALID_VALUE);return;}
    if(count<0 || (count && !strings)){error_at(c,GL_INVALID_VALUE);return;}
    size_t total=0;
    for(GLsizei i=0;i<count;i++) {
        if(!strings[i]){error_at(c,GL_INVALID_VALUE);return;}
        size_t n=lengths && lengths[i]>=0?(size_t)lengths[i]:strlen(strings[i]);
        if(n>SOURCE_MAX-total || memchr(strings[i],0,n)) {
            error_at(c,GL_INVALID_VALUE);return;
        }
        total+=n;
    }
    char *p=malloc(total+1);
    if(!p){error_at(c,GL_OUT_OF_MEMORY);return;}
    size_t pos=0;
    for(GLsizei i=0;i<count;i++) {
        size_t n=lengths && lengths[i]>=0?(size_t)lengths[i]:strlen(strings[i]);
        memcpy(p+pos,strings[i],n);pos+=n;
    }
    p[pos]=0;free(s->source);free(s->info);s->info=NULL;s->source=p;s->tgsi=tgsi;
    s->compiled=0;s->inputs=0;s->log[0]=0;
}
void glShaderSource(GLuint s,GLsizei n,const GLchar *const *v,const GLint *l) {
    shader_source(s,n,v,l,0);
}
void glShaderSourceTGSIKILONS(GLuint s,GLsizei n,const GLchar *const *v,const GLint *l) {
    shader_source(s,n,v,l,1);
}
static int decimal(const char **p,unsigned *value) {
    const char *s=*p;
    if(*s<'0' || *s>'9')return 0;
    unsigned v=0;
    while(*s>='0' && *s<='9') {
        if(v>1000)return 0;
        v=v*10U+(unsigned)(*s++-'0');
    }
    *p=s;*value=v;return 1;
}
static const char *skip_space(const char *p) {
    while(*p==' ' || *p=='\t' || *p=='\r' || *p=='\n')p++;
    return p;
}
static int has_end(const char *p) {
    while(*p) {
        const char *end=strchr(p,'\n');
        const char *q=p;
        while(*q && *q!='\n' && *q!=':')q++;
        if(*q==':')q++;
        else q=p;
        while(*q==' ' || *q=='\t')q++;
        if(!strncmp(q,"END",3) && (!q[3] || q[3]=='\n' || q[3]=='\r' || q[3]==' ' || q[3]=='\t'))
            return 1;
        if(!end)break;
        p=end+1;
    }
    return 0;
}
static int vertex_inputs(const char *p,unsigned *mask) {
    *mask=0;
    while((p=strstr(p,"DCL IN["))!=NULL) {
        p+=7;
        unsigned a,b;
        if(!decimal(&p,&a))return 0;
        b=a;
        if(p[0]=='.' && p[1]=='.') {
            p+=2;
            if(!decimal(&p,&b))return 0;
        }
        if(*p!=']' || a>b || b>=ATTRS)return 0;
        for(unsigned i=a;i<=b;i++)*mask|=1U<<i;
        p++;
    }
    return 1;
}
static int fragment_samplers(const char *p,unsigned *mask) {
    *mask=0;
    while((p=strstr(p,"SAMP["))!=NULL) {
        p+=5;
        unsigned a,b;
        if(!decimal(&p,&a))return 0;
        b=a;
        if(p[0]=='.' && p[1]=='.') {
            p+=2;
            if(!decimal(&p,&b))return 0;
        }
        if(*p!=']' || a>b || b>=UNITS)return 0;
        for(unsigned i=a;i<=b;i++)*mask|=1U<<i;
        p++;
    }
    return 1;
}
void glCompileShader(GLuint name) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct shader *s=shader_find(c,name);
    if(!s){error_at(c,GL_INVALID_VALUE);return;}
    s->compiled=0;s->inputs=0;s->log[0]=0;
    if(!s->source){log_set(s->log,"No TGSI source.");return;}
    if(!s->tgsi) {
        struct kgsl_info *info=malloc(sizeof *info);
        char *translated=malloc(KGSL_SOURCE);
        if(!info || !translated) {
            free(info);free(translated);error_at(c,GL_OUT_OF_MEMORY);return;
        }
        int ok=kgsl_translate(s->source,s->type==GL_VERTEX_SHADER,NULL,info,
                              translated,KGSL_SOURCE,s->log,sizeof s->log);
        free(translated);free(s->info);s->info=NULL;
        if(!ok){free(info);return;}
        s->info=info;s->compiled=1;
        for(unsigned i=0;i<info->count;i++)if(info->vars[i].kind==KGSL_ATTR)
            s->inputs|=1U<<info->vars[i].slot;
        return;
    }
    const char *p=skip_space(s->source);
    const char *stage=s->type==GL_VERTEX_SHADER?"VERT":"FRAG";
    if(strncmp(p,stage,4) || (p[4]!='\n' && p[4]!='\r' && p[4]!=' ' && p[4]!='\t') ||
       !has_end(p)) {
        log_set(s->log,"TGSI must begin with the matching stage and contain END.");return;
    }
    if(s->type==GL_VERTEX_SHADER && !vertex_inputs(p,&s->inputs)) {
        log_set(s->log,"Vertex inputs must be declared in the range IN[0] through IN[7].");return;
    }
    /* The renderer parses and compiles the full TGSI at link time. */
    s->compiled=1;
}
void glGetShaderiv(GLuint name,GLenum pname,GLint *v) {
    kilons_gles2_context *c=context();
    if(!c || !v)return;
    struct shader *s=shader_find(c,name);
    if(!s){error_at(c,GL_INVALID_VALUE);return;}
    switch(pname) {
    case GL_SHADER_TYPE:*v=(GLint)s->type;break;
    case GL_COMPILE_STATUS:*v=s->compiled;break;
    case GL_DELETE_STATUS:*v=s->deleted;break;
    case GL_INFO_LOG_LENGTH:*v=s->log[0]?(GLint)strlen(s->log)+1:0;break;
    case GL_SHADER_SOURCE_LENGTH:*v=s->source?(GLint)strlen(s->source)+1:0;break;
    default:error_at(c,GL_INVALID_ENUM);break;
    }
}
void glGetShaderInfoLog(GLuint name,GLsizei n,GLsizei *len,GLchar *out) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct shader *s=shader_find(c,name);
    if(!s){error_at(c,GL_INVALID_VALUE);return;}
    if(n<0 || (n && !out)){error_at(c,GL_INVALID_VALUE);return;}
    copy_text(s->log,n,len,out);
}
void glGetShaderSource(GLuint name,GLsizei n,GLsizei *len,GLchar *out) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct shader *s=shader_find(c,name);
    if(!s){error_at(c,GL_INVALID_VALUE);return;}
    if(n<0 || (n && !out)){error_at(c,GL_INVALID_VALUE);return;}
    copy_text(s->source,n,len,out);
}

GLuint glCreateProgram(void) {
    kilons_gles2_context *c=context();
    if(!c)return 0;
    for(unsigned i=0;i<PROGRAMS;i++)if(!c->programs[i].name) {
        struct program *p=&c->programs[i];
        p->name=new_name(c);return p->name;
    }
    error_at(c,GL_OUT_OF_MEMORY);return 0;
}
static int destroy_executable(kilons_gles2_context *c,uint32_t vs,uint32_t fs) {
    if(!vs && !fs)return 1;
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    if(vs)kv3_destroy(&e,KV3_SHADER,vs);
    if(fs)kv3_destroy(&e,KV3_SHADER,fs);
    return submit(c,&e);
}
static void program_release(kilons_gles2_context *c,struct program *p) {
    if(!p || !p->deleted || c->program==p)return;
    destroy_executable(c,p->vs,p->fs);
    for(unsigned i=0;i<2;i++)if(p->shaders[i]) {
        p->shaders[i]->refs--;shader_release(p->shaders[i]);
    }
    free(p->layout);
    memset(p,0,sizeof *p);
}
void glDeleteProgram(GLuint name) {
    kilons_gles2_context *c=context();
    if(!c || !name)return;
    struct program *p=program_find(c,name);
    if(!p){error_at(c,GL_INVALID_VALUE);return;}
    p->deleted=1;program_release(c,p);
}
GLboolean glIsProgram(GLuint name) {
    kilons_gles2_context *c=context();
    return c && program_find(c,name)?GL_TRUE:GL_FALSE;
}
void glAttachShader(GLuint program,GLuint shader) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct program *p=program_find(c,program);
    struct shader *s=shader_find(c,shader);
    if(!p || !s){error_at(c,GL_INVALID_VALUE);return;}
    unsigned stage=s->type==GL_VERTEX_SHADER?0:1;
    if(p->shaders[stage]){error_at(c,GL_INVALID_OPERATION);return;}
    p->shaders[stage]=s;s->refs++;
}
void glDetachShader(GLuint program,GLuint shader) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct program *p=program_find(c,program);
    struct shader *s=shader_find(c,shader);
    if(!p || !s){error_at(c,GL_INVALID_VALUE);return;}
    unsigned stage=s->type==GL_VERTEX_SHADER?0:1;
    if(p->shaders[stage]!=s){error_at(c,GL_INVALID_OPERATION);return;}
    p->shaders[stage]=NULL;s->refs--;shader_release(s);
}
void glBindAttribLocation(GLuint name,GLuint index,const GLchar *attr) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct program *p=program_find(c,name);
    if(!p){error_at(c,GL_INVALID_VALUE);return;}
    if(index>=ATTRS || !attr || !*attr || strlen(attr)>=NAME_MAX_LEN) {
        error_at(c,GL_INVALID_VALUE);return;
    }
    if(!strncmp(attr,"gl_",3)){error_at(c,GL_INVALID_OPERATION);return;}
    for(unsigned i=0;i<p->nbindings;i++)if(!strcmp(p->bindings[i].name,attr)) {
        p->bindings[i].index=index;return;
    }
    if(p->nbindings==ATTRS){error_at(c,GL_OUT_OF_MEMORY);return;}
    struct binding *b=&p->bindings[p->nbindings++];
    memcpy(b->name,attr,strlen(attr)+1);b->index=index;
}
static int create_shader_object(kilons_gles2_context *c,uint32_t handle,
                                enum kv3_stage stage,const char *source) {
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    kv3_shader(&e,handle,stage,source,1024);
    return submit(c,&e);
}
void glLinkProgram(GLuint name) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct program *p=program_find(c,name);
    if(!p){error_at(c,GL_INVALID_VALUE);return;}
    p->linked=0;p->log[0]=0;
    if(!p->shaders[0] || !p->shaders[1] ||
       !p->shaders[0]->compiled || !p->shaders[1]->compiled) {
        log_set(p->log,"One compiled vertex shader and one compiled fragment shader are required.");return;
    }
    unsigned samplers;
    if(!p->shaders[0]->tgsi != !p->shaders[1]->tgsi) {
        log_set(p->log,"Both stages must use GLSL or both must use TGSI.");return;
    }
    struct kgsl_info *layout=NULL;
    char *translated=NULL;
    const char *vsource=p->shaders[0]->source,*fsource=p->shaders[1]->source;
    unsigned mask=p->shaders[0]->inputs,used=0;
    if(!p->shaders[0]->tgsi) {
        struct kgsl_binding bindings[ATTRS];
        struct kgsl_info *stage=malloc(sizeof *stage);
        layout=malloc(sizeof *layout);
        translated=malloc(2*KGSL_SOURCE);
        if(!stage || !layout || !translated) {
            free(stage);free(layout);free(translated);
            error_at(c,GL_OUT_OF_MEMORY);return;
        }
        for(unsigned i=0;i<p->nbindings;i++)
            bindings[i]=(struct kgsl_binding){p->bindings[i].name,p->bindings[i].index};
        int ok=kgsl_link(p->shaders[0]->info,p->shaders[1]->info,bindings,p->nbindings,
                         layout,p->log,sizeof p->log) &&
            kgsl_translate(vsource,1,layout,stage,translated,KGSL_SOURCE,p->log,sizeof p->log) &&
            kgsl_translate(fsource,0,layout,stage,translated+KGSL_SOURCE,KGSL_SOURCE,p->log,sizeof p->log);
        free(stage);
        if(!ok){free(layout);free(translated);return;}
        vsource=translated;fsource=translated+KGSL_SOURCE;
        mask=0;
        for(unsigned i=0;i<layout->count;i++)if(layout->vars[i].kind==KGSL_ATTR)
            mask|=1U<<layout->vars[i].slot;
    }
    if(!fragment_samplers(fsource,&samplers)) {
        free(layout);free(translated);
        log_set(p->log,"Fragment sampler indices must be in the range 0..3.");return;
    }
    for(unsigned i=0;!layout && i<p->nbindings;i++) {
        unsigned bit=1U<<p->bindings[i].index;
        if((mask&bit) && (used&bit)) {
            log_set(p->log,"Active attribute names share a location.");return;
        }
        if(mask&bit)used|=bit;
    }
    if(c->next_shader>UINT32_MAX-2U) {
        free(layout);free(translated);
        log_set(p->log,"Shader handles exhausted.");error_at(c,GL_OUT_OF_MEMORY);return;
    }
    uint32_t vs=c->next_shader++,fs=c->next_shader++;
    int created_vs=create_shader_object(c,vs,KV3_VERTEX,vsource);
    int created_fs=created_vs && create_shader_object(c,fs,KV3_FRAGMENT,fsource);
    free(translated);
    if(!created_fs) {
        if(created_vs && !c->lost)destroy_executable(c,vs,0);
        free(layout);
        log_set(p->log,"The virgl renderer rejected the shader or the device failed.");return;
    }
    if(c->program==p) {
        struct kgpu_submit s;
        struct kv3_encoder e;
        kv3_begin(&e,&s);
        kv3_bind_shader(&e,KV3_VERTEX,vs);
        kv3_bind_shader(&e,KV3_FRAGMENT,fs);
        if(!submit(c,&e)){free(layout);return;}
    }
    if(!destroy_executable(c,p->vs,p->fs)){free(layout);return;}
    free(p->layout);p->layout=layout;
    p->vs=vs;p->fs=fs;p->inputs=mask;p->linked=1;
    p->samplers=samplers;
    memset(p->sampler_units,0,sizeof p->sampler_units);
    for(unsigned i=0;i<UNITS;i++)p->sampler_units[i]=i;
    p->uniforms=layout?1:!!(strstr(p->shaders[0]->source,"CONST[") ||
                    strstr(p->shaders[1]->source,"CONST["));
    p->nlinked=p->nbindings;
    memcpy(p->linked_bindings,p->bindings,sizeof p->bindings);
    memset(p->values,0,sizeof p->values);
}
void glUseProgram(GLuint name) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct program *p=program_find(c,name);
    if(name && (!p || !p->linked)){error_at(c,GL_INVALID_OPERATION);return;}
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    kv3_bind_shader(&e,KV3_VERTEX,p?p->vs:0);
    kv3_bind_shader(&e,KV3_FRAGMENT,p?p->fs:0);
    if(!submit(c,&e))return;
    struct program *old=c->program;
    c->program=p;
    program_release(c,old);
}
void glGetProgramiv(GLuint name,GLenum pname,GLint *v) {
    kilons_gles2_context *c=context();
    if(!c || !v)return;
    struct program *p=program_find(c,name);
    if(!p){error_at(c,GL_INVALID_VALUE);return;}
    switch(pname) {
    case GL_LINK_STATUS:*v=p->linked;break;
    case GL_DELETE_STATUS:*v=p->deleted;break;
    case GL_ATTACHED_SHADERS:*v=!!p->shaders[0]+!!p->shaders[1];break;
    case GL_INFO_LOG_LENGTH:*v=p->log[0]?(GLint)strlen(p->log)+1:0;break;
    default:error_at(c,GL_INVALID_ENUM);break;
    }
}
void glGetProgramInfoLog(GLuint name,GLsizei n,GLsizei *len,GLchar *out) {
    kilons_gles2_context *c=context();
    if(!c)return;
    struct program *p=program_find(c,name);
    if(!p){error_at(c,GL_INVALID_VALUE);return;}
    if(n<0 || (n && !out)){error_at(c,GL_INVALID_VALUE);return;}
    copy_text(p->log,n,len,out);
}
GLint glGetAttribLocation(GLuint name,const GLchar *attr) {
    kilons_gles2_context *c=context();
    if(!c)return -1;
    struct program *p=program_find(c,name);
    if(!p || !p->linked){error_at(c,GL_INVALID_OPERATION);return -1;}
    if(!attr){error_at(c,GL_INVALID_VALUE);return -1;}
    if(p->layout) {
        const struct kgsl_var *v=kgsl_find(p->layout,KGSL_ATTR,attr);
        return v?v->slot:-1;
    }
    for(unsigned i=0;i<p->nlinked;i++) {
        struct binding *b=&p->linked_bindings[i];
        if(!strcmp(b->name,attr) && (p->inputs&(1U<<b->index)))return (GLint)b->index;
    }
    return -1;
}
GLint glGetUniformLocation(GLuint name,const GLchar *uniform) {
    kilons_gles2_context *c=context();
    if(!c)return -1;
    struct program *p=program_find(c,name);
    if(!p || !p->linked){error_at(c,GL_INVALID_OPERATION);return -1;}
    if(!uniform){error_at(c,GL_INVALID_VALUE);return -1;}
    if(p->layout) {
        const struct kgsl_var *v=kgsl_find(p->layout,KGSL_UNIFORM,uniform);
        if(v)return v->slot;
        v=kgsl_find(p->layout,KGSL_SAMPLER,uniform);
        return v?UNIFORMS+v->slot:-1;
    }
    char kind=*uniform++;
    if((kind!='u' || !p->uniforms) && (kind!='s' || !p->samplers))return -1;
    unsigned n;
    if(!decimal(&uniform,&n) || *uniform || n>=(kind=='s'?UNITS:UNIFORMS))return -1;
    if(kind=='s' && !(p->samplers&(1U<<n)))return -1;
    return (GLint)(n+(kind=='s'?UNIFORMS:0));
}

static void uniform_values(GLint location,GLsizei count,const GLfloat *v,unsigned size) {
    kilons_gles2_context *c=context();
    if(!c || location==-1)return;
    if(!c->program){error_at(c,GL_INVALID_OPERATION);return;}
    if(location<0 || location>=UNIFORMS || count<0 ||
       (unsigned)count>UNIFORMS-(unsigned)location || (count && !v)) {
        error_at(c,GL_INVALID_VALUE);return;
    }
    for(GLsizei i=0;i<count;i++) {
        float *dst=c->program->values[location+i];
        for(unsigned j=0;j<4;j++)dst[j]=j<size?v[(size_t)i*size+j]:0;
    }
}
void glUniform1fv(GLint l,GLsizei n,const GLfloat *v) {uniform_values(l,n,v,1);}
void glUniform2fv(GLint l,GLsizei n,const GLfloat *v) {uniform_values(l,n,v,2);}
void glUniform3fv(GLint l,GLsizei n,const GLfloat *v) {uniform_values(l,n,v,3);}
void glUniform4fv(GLint l,GLsizei n,const GLfloat *v) {uniform_values(l,n,v,4);}
void glUniform1f(GLint l,GLfloat x) {glUniform1fv(l,1,&x);}
void glUniform1i(GLint l,GLint x) {
    kilons_gles2_context *c=context();
    if(!c || l==-1)return;
    if(l>=UNIFORMS && l<UNIFORMS+UNITS) {
        if(!c->program || !(c->program->samplers&(1U<<(l-UNIFORMS)))) {
            error_at(c,GL_INVALID_OPERATION);return;
        }
        if(x<0 || x>=UNITS){error_at(c,GL_INVALID_VALUE);return;}
        c->program->sampler_units[l-UNIFORMS]=(unsigned)x;
    } else if(!c->program)error_at(c,GL_INVALID_OPERATION);
    else if(l<0 || l>=UNIFORMS)error_at(c,GL_INVALID_VALUE);
    else {memset(c->program->values[l],0,4*sizeof(float));memcpy(&c->program->values[l][0],&x,sizeof x);}
}
void glUniform2f(GLint l,GLfloat x,GLfloat y) {float v[]={x,y};glUniform2fv(l,1,v);}
void glUniform3f(GLint l,GLfloat x,GLfloat y,GLfloat z) {
    float v[]={x,y,z};glUniform3fv(l,1,v);
}
void glUniform4f(GLint l,GLfloat x,GLfloat y,GLfloat z,GLfloat w) {
    float v[]={x,y,z,w};glUniform4fv(l,1,v);
}
void glUniformMatrix4fv(GLint location,GLsizei count,GLboolean transpose,const GLfloat *v) {
    kilons_gles2_context *c=context();
    if(!c || location==-1)return;
    if(!c->program){error_at(c,GL_INVALID_OPERATION);return;}
    if(transpose || location<0 || location>=UNIFORMS || count<0 ||
       (unsigned)count>(UNIFORMS-(unsigned)location)/4U || (count && !v)) {
        error_at(c,GL_INVALID_VALUE);return;
    }
    if(count)memcpy(&c->program->values[location][0],v,(size_t)count*16*sizeof(float));
}

struct bounds { unsigned x0,y0,x1,y1; };
static unsigned clamp_coord(int64_t n,unsigned max) {
    return n<0?0:n>(int64_t)max?max:(unsigned)n;
}
static struct bounds clip_bounds(kilons_gles2_context *c) {
    struct bounds b={0,0,c->target_width,c->target_height};
    if(c->scissor) {
        b.x0=clamp_coord(c->clip.x,c->target_width);
        b.y0=clamp_coord(c->clip.y,c->target_height);
        b.x1=clamp_coord((int64_t)c->clip.x+c->clip.w,c->target_width);
        b.y1=clamp_coord((int64_t)c->clip.y+c->clip.h,c->target_height);
    }
    return b;
}
static int empty_bounds(struct bounds b) {return b.x0==b.x1 || b.y0==b.y1;}
static int full_bounds(kilons_gles2_context *c,struct bounds b) {
    return !b.x0 && !b.y0 && b.x1==c->target_width && b.y1==c->target_height;
}
static unsigned stencil_op_code(GLenum op) {
    switch(op) {
    case GL_ZERO:return 1;
    case GL_REPLACE:return 2;
    case GL_INCR:return 3;
    case GL_DECR:return 4;
    case GL_INCR_WRAP:return 5;
    case GL_DECR_WRAP:return 6;
    case GL_INVERT:return 7;
    default:return 0;
    }
}
static uint32_t stencil_word(const struct stencil_face *s) {
    return 1U|((unsigned)(s->func-GL_NEVER)<<1)|(stencil_op_code(s->fail)<<4)|
           (stencil_op_code(s->zpass)<<7)|(stencil_op_code(s->zfail)<<10)|
           ((s->mask&255U)<<13)|((s->write&255U)<<21);
}
/* Clear commands in virgl ignore scissor. A scissored clear is a triangle draw
 * with its own shaders and fixed state. */
static int fixed_state(kilons_gles2_context *c,int clearing,GLbitfield mask) {
    if(!clearing && !c->fixed_dirty)return 1;
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    if(c->fixed_created) {
        kv3_destroy(&e,KV3_BLEND,BLEND);
        kv3_destroy(&e,KV3_RASTERIZER,RASTER);
        kv3_destroy(&e,KV3_DEPTH_STENCIL,DSA);
    }
    int blend=clearing?!(mask&GL_COLOR_BUFFER_BIT):
              c->blend && c->blend_src==GL_SRC_ALPHA;
    int has_depth=!c->framebuffer || c->framebuffer->depth;
    int depth_test=has_depth && (clearing?!!(mask&GL_DEPTH_BUFFER_BIT):c->depth_test);
    int depth_write=has_depth && (clearing?!!(mask&GL_DEPTH_BUFFER_BIT):c->depth_write);
    unsigned compare=clearing?7U:(unsigned)(c->depth_func-GL_NEVER);
    kv3_blend(&e,BLEND,blend);
    kv3_rasterizer(&e,RASTER,c->scissor);
    int has_stencil=!c->framebuffer || c->framebuffer->stencil;
    uint32_t front=0,back=0;
    unsigned ref0=0,ref1=0;
    if(has_stencil && clearing && (mask&GL_STENCIL_BUFFER_BIT)) {
        struct stencil_face replace={GL_ALWAYS,GL_KEEP,GL_KEEP,GL_REPLACE,
                                     c->clear_stencil,255,c->stencil[0].write};
        front=back=stencil_word(&replace);ref0=ref1=c->clear_stencil;
    } else if(has_stencil && !clearing && c->stencil_test) {
        front=stencil_word(&c->stencil[0]);back=stencil_word(&c->stencil[1]);
        ref0=c->stencil[0].ref;ref1=c->stencil[1].ref;
    }
    kv3_depth_stencil_faces(&e,DSA,depth_test,depth_write,compare,front,back);
    kv3_stencil_ref(&e,ref0,ref1);
    struct bounds b=clip_bounds(c);
    kv3_scissor(&e,(uint16_t)b.x0,(uint16_t)b.y0,(uint16_t)b.x1,(uint16_t)b.y1);
    if(clearing)kv3_viewport(&e,0,0,(float)c->target_width,(float)c->target_height,0,1);
    else if(c->viewport.w && c->viewport.h)
        kv3_viewport(&e,(float)c->viewport.x,(float)c->viewport.y,
                     (float)c->viewport.w,(float)c->viewport.h,c->near_z,c->far_z);
    if(!submit(c,&e))return 0;
    c->fixed_created=1;c->fixed_dirty=!!clearing;
    return 1;
}
static int internal_upload(kilons_gles2_context *c) {
    if(!c->internal)c->internal=resource_new(c,INTERNAL_BYTES,1,KGPU_BUFFER);
    if(!c->internal)return 0;
    float v[3+ATTRS][4]={
        {-1,-1,0,1},{3,-1,0,1},{-1,3,0,1}
    };
    for(unsigned i=0;i<3;i++)v[i][2]=2*c->clear_depth-1;
    for(unsigned i=0;i<ATTRS;i++)memcpy(v[3+i],c->attribs[i].value,4*sizeof(float));
    return upload(c,c->internal,v,sizeof v,0);
}
static int set_layout(kilons_gles2_context *c,struct kv3_encoder *e,
                      const struct kv3_attribute *a,const struct kv3_vertex_buffer *b,
                      size_t n,size_t buffers) {
    if(c->layout_created)kv3_destroy(e,KV3_VERTEX_ELEMENTS,LAYOUT);
    if(n) {
        kv3_vertex_elements(e,LAYOUT,a,n);
        kv3_bind(e,KV3_VERTEX_ELEMENTS,LAYOUT);
    } else kv3_bind(e,KV3_VERTEX_ELEMENTS,0);
    kv3_vertex_buffers(e,b,buffers);
    /* The caller commits layout_created after submitting the stream. */
    return 1;
}
static unsigned wrap_mode(GLenum mode) {
    return mode==GL_REPEAT?0U:mode==GL_MIRRORED_REPEAT?4U:2U;
}
static int bind_textures(kilons_gles2_context *c) {
    unsigned mask=c->program->samplers;
    if(!mask && !c->sampler_mask)return 1;
    for(unsigned i=0;i<UNITS;i++)if(mask&(1U<<i)) {
        struct texture *t=c->bound_textures[c->program->sampler_units[i]];
        if(!t || !t->resource || !t->width){error_at(c,GL_INVALID_OPERATION);return 0;}
    }
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    uint32_t views[UNITS]={0},states[UNITS]={0};
    kv3_samplers(&e,KV3_FRAGMENT,0,views,states,UNITS);
    for(unsigned i=0;i<UNITS;i++)if(c->sampler_mask&(1U<<i)) {
        kv3_destroy(&e,KV3_SAMPLER_VIEW,100+2*i);
        kv3_destroy(&e,KV3_SAMPLER_STATE,101+2*i);
    }
    for(unsigned i=0;i<UNITS;i++)if(mask&(1U<<i)) {
        struct texture *t=c->bound_textures[c->program->sampler_units[i]];
        views[i]=100+2*i;states[i]=101+2*i;
        kv3_sampler_view(&e,views[i],t->resource,KGPU_RGBA8);
        kv3_sampler_filters(&e,states[i],t->min_filter==GL_LINEAR,t->mag_filter==GL_LINEAR,
                            wrap_mode(t->wrap_s),wrap_mode(t->wrap_t));
    }
    kv3_samplers(&e,KV3_FRAGMENT,0,views,states,UNITS);
    if(!submit(c,&e))return 0;
    c->sampler_mask=mask;
    return 1;
}
static int clear_shaders(kilons_gles2_context *c) {
    if(c->clear_shaders)return 1;
    const char *vs="VERT\nDCL IN[0]\nDCL OUT[0], POSITION\n"
                   "0: MOV OUT[0], IN[0]\n1: END\n";
    const char *fs="FRAG\nDCL CONST[0]\nDCL OUT[0], COLOR\n"
                   "0: MOV OUT[0], CONST[0]\n1: END\n";
    if(!create_shader_object(c,CLEAR_VS,KV3_VERTEX,vs) ||
       !create_shader_object(c,CLEAR_FS,KV3_FRAGMENT,fs))return 0;
    c->clear_shaders=1;return 1;
}
static void scissored_clear(kilons_gles2_context *c,GLbitfield mask) {
    if(!internal_upload(c) || !clear_shaders(c) || !fixed_state(c,1,mask))return;
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    const struct kv3_attribute a={0,0,0,31};
    const struct kv3_vertex_buffer b={4*sizeof(float),0,c->internal};
    set_layout(c,&e,&a,&b,1,1);
    kv3_bind_shader(&e,KV3_VERTEX,CLEAR_VS);
    kv3_bind_shader(&e,KV3_FRAGMENT,CLEAR_FS);
    float color[4]={0,0,0,0};
    uint32_t words[4];
    if(mask&GL_COLOR_BUFFER_BIT)memcpy(color,c->clear_color,sizeof color);
    memcpy(words,color,sizeof words);
    kv3_constants(&e,KV3_FRAGMENT,words,4);
    kv3_draw(&e,KV3_TRIANGLES,0,3,1,0,0);
    if(submit(c,&e)) {
        c->layout_created=1;
        if(mask&GL_COLOR_BUFFER_BIT)framebuffer_written(c);
    }
}
void glClear(GLbitfield mask) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(mask&~(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT)) {
        error_at(c,GL_INVALID_VALUE);return;
    }
    if(!framebuffer_ready(c))return;
    if(c->framebuffer && !c->framebuffer->depth)mask&=~GL_DEPTH_BUFFER_BIT;
    if((c->framebuffer && !c->framebuffer->stencil) || !(c->stencil[0].write&255U))
        mask&=~GL_STENCIL_BUFFER_BIT;
    if(!c->depth_write)mask&=~GL_DEPTH_BUFFER_BIT;
    struct bounds b=clip_bounds(c);
    if(!mask || empty_bounds(b))return;
    if(!full_bounds(c,b) || ((mask&GL_STENCIL_BUFFER_BIT) &&
                            (c->stencil[0].write&255U)!=255U)) {
        scissored_clear(c,mask);return;
    }
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    if(mask&GL_COLOR_BUFFER_BIT)
        kv3_clear(&e,c->clear_color[0],c->clear_color[1],c->clear_color[2],c->clear_color[3]);
    if(mask&GL_DEPTH_BUFFER_BIT)kv3_clear_depth(&e,c->clear_depth,0,1,0);
    if(mask&GL_STENCIL_BUFFER_BIT)kv3_clear_depth(&e,0,c->clear_stencil,0,1);
    if(submit(c,&e) && (mask&GL_COLOR_BUFFER_BIT))framebuffer_written(c);
}
void glReadPixels(GLint x,GLint y,GLsizei w,GLsizei h,GLenum format,GLenum type,void *pixels) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(format!=GL_RGBA || type!=GL_UNSIGNED_BYTE){error_at(c,GL_INVALID_ENUM);return;}
    if(w<0 || h<0 || (w && h && !pixels)){error_at(c,GL_INVALID_VALUE);return;}
    if(!framebuffer_ready(c))return;
    if(!w || !h)return;
    size_t row=(size_t)w*4U;
    if(row/4U!=(size_t)w || row>SIZE_MAX-(unsigned)(c->pack-1)) {
        error_at(c,GL_INVALID_VALUE);return;
    }
    size_t stride=(row+(unsigned)c->pack-1)&~((size_t)c->pack-1);
    if((size_t)(h-1)>(SIZE_MAX-row)/stride){error_at(c,GL_INVALID_VALUE);return;}
    if(virgl_client_resource_transfer(c->client,c->target_color,KGPU_FROM_HOST)<0) {
        gpu_lost(c);return;
    }
    /* A tightly packed full-target read can use the client's chunked transfer
     * directly. Convert the device's BGRA order in place. */
    if(x==0 && y==0 && (unsigned)w==c->target_width && (unsigned)h==c->target_height && stride==row) {
        size_t bytes=(size_t)c->target_width*c->target_height*4U;
        unsigned char *out=pixels;
        if(virgl_client_resource_read(c->client,c->target_color,0,out,bytes)<0) {
            gpu_lost(c);return;
        }
        for(size_t i=0;c->target_bgra && i<bytes;i+=4) {
            unsigned char b=out[i];out[i]=out[i+2];out[i+2]=b;
        }
        return;
    }
    unsigned x0=clamp_coord(x,c->target_width),x1=clamp_coord((int64_t)x+w,c->target_width);
    unsigned char tmp[VIRGL_CLIENT_MAX_TEXTURE_DIMENSION*4U];
    for(GLsizei j=0;j<h;j++) {
        unsigned char *out=(unsigned char *)pixels+(size_t)j*stride;
        memset(out,0,row);
        int64_t sy=(int64_t)y+j;
        if(sy<0 || sy>=c->target_height || x0==x1)continue;
        size_t n=(size_t)(x1-x0)*4U;
        size_t offset=((size_t)sy*c->target_width+x0)*4U;
        if(virgl_client_resource_read(c->client,c->target_color,offset,tmp,n)<0) {
            gpu_lost(c);return;
        }
        out+=(size_t)((int64_t)x0-x)*4U;
        if(!c->target_bgra)memcpy(out,tmp,n);
        for(size_t i=0;c->target_bgra && i<n;i+=4) {
            out[i]=tmp[i+2];out[i+1]=tmp[i+1];out[i+2]=tmp[i];out[i+3]=tmp[i+3];
        }
    }
}
void glFlush(void) {
    /* Commands are submitted immediately. */
}
void glFinish(void) {
    kilons_gles2_context *c=context();
    if(c && framebuffer_ready(c) &&
       virgl_client_resource_transfer(c->client,c->target_color,KGPU_FROM_HOST)<0)gpu_lost(c);
}

static int primitive(GLenum mode) {
    return mode==GL_POINTS || mode==GL_LINES || mode==GL_LINE_STRIP ||
           mode==GL_TRIANGLES || mode==GL_TRIANGLE_STRIP || mode==GL_TRIANGLE_FAN;
}
/* virgl's public format numbers, from virgl_hw.h. */
static uint32_t attrib_format(const struct attrib *a) {
    unsigned i=(unsigned)a->size-1U;
    switch(a->type) {
    case GL_FLOAT:return 28U+i;
    case GL_UNSIGNED_BYTE:return (a->normalized?64U:69U)+i;
    case GL_BYTE:return (a->normalized?74U:82U)+i;
    case GL_UNSIGNED_SHORT:return (a->normalized?48U:52U)+i;
    case GL_SHORT:return (a->normalized?56U:60U)+i;
    default:return 0;
    }
}
static int draw_layout(kilons_gles2_context *c,uint32_t last,
                       struct kv3_attribute a[ATTRS],
                       struct kv3_vertex_buffer b[ATTRS],unsigned *count,
                       unsigned *buffers) {
    unsigned mask=c->program->inputs,n=0;
    int need_internal=0;
    for(unsigned i=0;i<ATTRS;i++)if(mask&(1U<<i))n=i+1;
    for(unsigned i=0;i<n;i++) {
        struct attrib *v=&c->attribs[i];
        if(!(mask&(1U<<i)) || !v->enabled) {need_internal=1;continue;}
        unsigned bytes=component_bytes(v->type)*(unsigned)v->size;
        unsigned stride=v->stride?(unsigned)v->stride:bytes;
        struct buffer *buf=v->buffer;
        if(!buf || !buf->resource || v->offset>buf->size ||
           bytes>buf->size-v->offset || last>(buf->size-v->offset-bytes)/stride) {
            error_at(c,GL_INVALID_OPERATION);return 0;
        }
    }
    if(need_internal && !internal_upload(c))return 0;
    unsigned nb=0;
    for(unsigned i=0;i<n;i++) {
        struct attrib *v=&c->attribs[i];
        a[i]=(struct kv3_attribute){0,0,nb,31};
        if(!(mask&(1U<<i)) || !v->enabled) {
            b[nb++]=(struct kv3_vertex_buffer){0,(3U+i)*4U*sizeof(float),c->internal};
        } else {
            unsigned bytes=component_bytes(v->type)*(unsigned)v->size;
            uint32_t stride=v->stride?(uint32_t)v->stride:bytes;
            a[i].format=attrib_format(v);
            /* Interleaved attributes share one binding when their offsets fit
             * the renderer's relative attribute offset range. */
            unsigned j=0;
            for(;j<nb;j++)if(b[j].resource==v->buffer->resource &&
                b[j].stride==stride && v->offset>=b[j].offset &&
                v->offset-b[j].offset<=2047U)break;
            if(j==nb)b[nb++]=(struct kv3_vertex_buffer){stride,(uint32_t)v->offset,v->buffer->resource};
            a[i].buffer_index=j;
            a[i].offset=(uint32_t)v->offset-b[j].offset;
        }
    }
    *count=n;*buffers=nb;return 1;
}
static void draw(kilons_gles2_context *c,GLenum mode,uint32_t first,uint32_t count,
                 uint32_t last,struct buffer *indices,unsigned index_size,
                 uint32_t index_offset) {
    if(!framebuffer_ready(c))return;
    if(!c->program || !c->program->vs){error_at(c,GL_INVALID_OPERATION);return;}
    if(!c->viewport.w || !c->viewport.h || empty_bounds(clip_bounds(c)))return;
    struct kv3_attribute a[ATTRS];
    struct kv3_vertex_buffer b[ATTRS];
    unsigned n=0,nb=0;
    if(!draw_layout(c,last,a,b,&n,&nb) || !fixed_state(c,0,0) || !bind_textures(c))return;
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    set_layout(c,&e,a,b,n,nb);
    kv3_bind_shader(&e,KV3_VERTEX,c->program->vs);
    kv3_bind_shader(&e,KV3_FRAGMENT,c->program->fs);
    if(c->program->uniforms) {
        uint32_t words[UNIFORMS*4];
        memcpy(words,c->program->values,sizeof words);
        kv3_constants(&e,KV3_VERTEX,words,UNIFORMS*4);
        kv3_constants(&e,KV3_FRAGMENT,words,UNIFORMS*4);
    }
    kv3_index_buffer(&e,indices?indices->resource:0,index_size,index_offset);
    kv3_draw(&e,(enum kv3_primitive)mode,first,count,1,!!indices,0);
    if(submit(c,&e)) {c->layout_created=!!n;framebuffer_written(c);}
}
void glDrawArrays(GLenum mode,GLint first,GLsizei count) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(!primitive(mode)){error_at(c,GL_INVALID_ENUM);return;}
    if(first<0 || count<0){error_at(c,GL_INVALID_VALUE);return;}
    if(!count)return;
    uint32_t last=(uint32_t)first+(uint32_t)count-1U;
    draw(c,mode,(uint32_t)first,(uint32_t)count,last,NULL,0,0);
}
void glDrawElements(GLenum mode,GLsizei count,GLenum type,const void *indices) {
    kilons_gles2_context *c=context();
    if(!c)return;
    if(!primitive(mode)){error_at(c,GL_INVALID_ENUM);return;}
    if(type!=GL_UNSIGNED_BYTE && type!=GL_UNSIGNED_SHORT){error_at(c,GL_INVALID_ENUM);return;}
    if(count<0){error_at(c,GL_INVALID_VALUE);return;}
    if(!count)return;
    struct buffer *b=c->elements;
    unsigned size=type==GL_UNSIGNED_BYTE?1U:2U;
    uintptr_t offset=(uintptr_t)indices;
    if(!b || !b->resource || offset%size || offset>b->size ||
       (size_t)count>(b->size-offset)/size) {
        error_at(c,GL_INVALID_OPERATION);return;
    }
    uint32_t last=0;
    for(GLsizei i=0;i<count;i++) {
        uint16_t v=0;
        if(size==1)v=b->data[offset+(size_t)i];
        else memcpy(&v,b->data+offset+(size_t)i*2U,2);
        if(v>last)last=v;
    }
    draw(c,mode,0,(uint32_t)count,last,b,size,(uint32_t)offset);
}
