/* Build twice as described in ports/gles2/README.md. With GLES2_TEST_REAL,
 * the device model forwards commands to virglrenderer and reads real pixels. */
#include <GLES2/gl2kilons.h>
#include <sys/virtio_gpu.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/uio.h>

#ifdef GLES2_TEST_REAL
#include <virglrenderer.h>
struct virgl_box { uint32_t x,y,z,w,h,d; };
static int renderer_cookie;
static void fence(void *cookie,uint32_t id) {(void)cookie;(void)id;}
#endif

enum { DEVICE_FD=73 };
struct resource {
    uint32_t width,height,format;
    size_t size;
    unsigned char *data;
    struct iovec iov;
};
static struct resource res[10];
static int opened;
static unsigned submits, transfers;
#ifndef GLES2_TEST_REAL
static unsigned fail_submit;
#endif

int __wrap_open(const char *path,int flags,...) {
    assert(!opened && !strcmp(path,"/dev/gpu0"));
    assert((flags&O_ACCMODE)==O_RDWR);
#ifdef GLES2_TEST_REAL
    if(virgl_renderer_context_create(1,6,"kilons")) {errno=EIO;return -1;}
#endif
    opened=1;return DEVICE_FD;
}
static void drop(unsigned id) {
    assert(id>=2 && id<=9 && res[id].data);
#ifdef GLES2_TEST_REAL
    virgl_renderer_ctx_detach_resource(1,id);
    virgl_renderer_resource_unref(id);
#endif
    free(res[id].data);memset(&res[id],0,sizeof res[id]);
}
int __wrap_close(int fd) {
    assert(fd==DEVICE_FD && opened);
    for(unsigned id=2;id<=9;id++)if(res[id].data)drop(id);
#ifdef GLES2_TEST_REAL
    virgl_renderer_context_destroy(1);
#endif
    opened=0;return 0;
}
int __wrap_ioctl(int fd,unsigned long op,...) {
    assert(fd==DEVICE_FD && opened);
    va_list ap;va_start(ap,op);void *arg=va_arg(ap,void *);va_end(ap);
    if(op==KGPU_GET_CAPS) {
        struct kgpu_caps *c=arg;
        memset(c,0,sizeof *c);c->id=1;c->version=1;c->size=4;
    } else if(op==KGPU_CREATE_TEXTURE) {
        struct kgpu_texture *r=arg;
        assert(r->id>=2 && r->id<=9 && !res[r->id].data);
        struct resource *b=&res[r->id];
        b->width=r->width;b->height=r->height;b->format=r->format;
        b->size=r->format==KGPU_BUFFER?r->width:(size_t)r->width*r->height*4;
        b->data=calloc(1,b->size);assert(b->data);
        b->iov=(struct iovec){b->data,b->size};
#ifdef GLES2_TEST_REAL
        int isbuf=r->format==KGPU_BUFFER;
        struct virgl_renderer_resource_create_args a={
            r->id,isbuf?0:2,isbuf?64:r->format,
            isbuf?(1U<<4):r->format==KGPU_Z24S8?1U:10U,
            r->width,r->height,1,1,0,0,0
        };
        assert(!virgl_renderer_resource_create(&a,NULL,0));
        assert(!virgl_renderer_resource_attach_iov(r->id,&b->iov,1));
        virgl_renderer_ctx_attach_resource(1,r->id);
#endif
    } else if(op==KGPU_DESTROY) {
        drop(((struct kgpu_destroy *)arg)->id);
    } else if(op==KGPU_WRITE || op==KGPU_READ) {
        struct kgpu_chunk *r=arg;
        assert(r->id>=2 && r->id<=9 && res[r->id].data);
        struct resource *b=&res[r->id];
        assert(r->offset<=b->size && r->size<=b->size-r->offset && r->size<=KGPU_CHUNK);
        if(op==KGPU_WRITE)memcpy(b->data+r->offset,r->data,r->size);
        else memcpy(r->data,b->data+r->offset,r->size);
    } else if(op==KGPU_TRANSFER) {
        struct kgpu_transfer *r=arg;
        assert(r->id>=2 && r->id<=9 && res[r->id].data);
        struct resource *b=&res[r->id];transfers++;
#ifdef GLES2_TEST_REAL
        struct virgl_box box={0,0,0,b->width,b->height,1};
        unsigned stride=b->format==KGPU_BUFFER?0:b->width*4;
        int rc=r->direction==KGPU_TO_HOST?
            virgl_renderer_transfer_write_iov(r->id,1,0,stride,b->size,&box,0,NULL,0):
            virgl_renderer_transfer_read_iov(r->id,1,0,stride,b->size,&box,0,NULL,0);
        if(rc){fprintf(stderr,"transfer failed %d\n",rc);errno=EIO;return -1;}
#else
        (void)b;
#endif
    } else if(op==KGPU_SUBMIT) {
        struct kgpu_submit *s=arg;
        assert(s->count && s->count<=KGPU_MAX_WORDS);
        for(size_t i=0;i<s->count;) {
            size_t n=(s->words[i]>>16)+1U;
            assert(n<=s->count-i);i+=n;
        }
        submits++;
#ifndef GLES2_TEST_REAL
        if(fail_submit && submits==fail_submit){errno=EIO;return -1;}
#else
        int rc=virgl_renderer_submit_cmd(s->words,1,s->count);
        if(rc){fprintf(stderr,"submit failed %d\n",rc);errno=EIO;return -1;}
#endif
    } else assert(0);
    return 0;
}

static void no_error(void) {
    GLenum e=glGetError();
    if(e)fprintf(stderr,"GL error 0x%x\n",e);
    assert(e==GL_NO_ERROR);
}
static GLuint shader(GLenum type,const char *source) {
    GLuint s=glCreateShader(type);
    assert(s);
    glShaderSourceTGSIKILONS(s,1,&source,NULL);
    glCompileShader(s);
    GLint ok=0;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok) {char log[256];glGetShaderInfoLog(s,sizeof log,NULL,log);fprintf(stderr,"%s\n",log);}
    assert(ok);return s;
}
static const char *vertex=
    "VERT\nDCL IN[0]\nDCL IN[1]\nDCL OUT[0], POSITION\nDCL OUT[1], COLOR\n"
    "0: MOV OUT[0], IN[0]\n1: MOV OUT[1], IN[1]\n2: END\n";
static const char *fragment=
    "FRAG\nDCL IN[0], COLOR, LINEAR\nDCL OUT[0], COLOR\n"
    "0: MOV OUT[0], IN[0]\n1: END\n";
static const char *uniform_fragment=
    "FRAG\nDCL CONST[0]\nDCL OUT[0], COLOR\n"
    "0: MOV OUT[0], CONST[0]\n1: END\n";
static GLuint program(const char *fs) {
    GLuint vs=shader(GL_VERTEX_SHADER,vertex),ps=shader(GL_FRAGMENT_SHADER,fs);
    GLuint p=glCreateProgram();assert(p);
    glAttachShader(p,vs);glAttachShader(p,ps);
    glBindAttribLocation(p,0,"position");glBindAttribLocation(p,1,"color");
    glDeleteShader(vs);glDeleteShader(ps);
    glLinkProgram(p);
    GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if(!ok) {char log[256];glGetProgramInfoLog(p,sizeof log,NULL,log);fprintf(stderr,"%s\n",log);}
    assert(ok);
    assert(glGetAttribLocation(p,"position")==0);
    assert(glGetAttribLocation(p,"color")==1);
    return p;
}
static void pixel(int x,int y,int r,int g,int b,int a) {
    unsigned char p[4]={0};
    glReadPixels(x,y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,p);no_error();
#ifdef GLES2_TEST_REAL
    if(abs((int)p[0]-r)>2 || abs((int)p[1]-g)>2 ||
       abs((int)p[2]-b)>2 || abs((int)p[3]-a)>2)
        fprintf(stderr,"pixel %d,%d = %u,%u,%u,%u expected %d,%d,%d,%d\n",
                x,y,p[0],p[1],p[2],p[3],r,g,b,a);
    assert(abs((int)p[0]-r)<=2 && abs((int)p[1]-g)<=2 &&
           abs((int)p[2]-b)<=2 && abs((int)p[3]-a)<=2);
#else
    (void)r;(void)g;(void)b;(void)a;
#endif
}
static void test_api(void) {
    GLint v[4]={0};
    glGetIntegerv(GL_MAX_VERTEX_ATTRIBS,v);assert(v[0]==8);
    glGetIntegerv(GL_VIEWPORT,v);assert(v[0]==0 && v[1]==0 && v[2]==64 && v[3]==64);
    glEnable(0xffffffffU);assert(glGetError()==GL_INVALID_ENUM);
    glViewport(0,0,-1,2);assert(glGetError()==GL_INVALID_VALUE);
    glPixelStorei(GL_PACK_ALIGNMENT,3);assert(glGetError()==GL_INVALID_VALUE);
    glDrawArrays(GL_TRIANGLES,-1,3);assert(glGetError()==GL_INVALID_VALUE);
    glDrawArrays(GL_TRIANGLES,0,3);assert(glGetError()==GL_INVALID_OPERATION);
    GLuint s=glCreateShader(GL_VERTEX_SHADER);
    const char *glsl="void main() {}";
    glShaderSource(s,1,&glsl,NULL);glCompileShader(s);
    glGetShaderiv(s,GL_COMPILE_STATUS,v);assert(!v[0]);
    char log[128];glGetShaderInfoLog(s,sizeof log,NULL,log);assert(strstr(log,"gl_Position"));
    const char *bad="FRAG\n0: END\n";
    glShaderSourceTGSIKILONS(s,1,&bad,NULL);glCompileShader(s);
    glGetShaderiv(s,GL_COMPILE_STATUS,v);assert(!v[0]);
    glDeleteShader(s);assert(!glIsShader(s));
    GLuint p=glCreateProgram();glLinkProgram(p);
    glGetProgramiv(p,GL_LINK_STATUS,v);assert(!v[0]);
    glDeleteProgram(p);
    GLuint buf[2];glGenBuffers(2,buf);assert(buf[0] && buf[1] && !glIsBuffer(buf[0]));
    glBindBuffer(GL_ARRAY_BUFFER,buf[0]);assert(glIsBuffer(buf[0]));
    glBufferData(GL_ARRAY_BUFFER,16,NULL,GL_STATIC_DRAW);
    glGetBufferParameteriv(GL_ARRAY_BUFFER,GL_BUFFER_SIZE,v);assert(v[0]==16);
    glBufferSubData(GL_ARRAY_BUFFER,15,2,log);assert(glGetError()==GL_INVALID_VALUE);
    glVertexAttribPointer(0,3,GL_FLOAT,0,0,(void *)(uintptr_t)1);
    assert(glGetError()==GL_INVALID_VALUE);
    glVertexAttribPointer(0,2,GL_FLOAT,0,8,0);
    glEnableVertexAttribArray(0);
    glGetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING,v);assert(v[0]==(GLint)buf[0]);
    glGetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_STRIDE,v);assert(v[0]==8);
    glGetVertexAttribiv(0,GL_VERTEX_ATTRIB_ARRAY_ENABLED,v);assert(v[0]==1);
    void *ptr=(void *)1;
    glGetVertexAttribPointerv(0,GL_VERTEX_ATTRIB_ARRAY_POINTER,&ptr);assert(!ptr);
    glVertexAttrib4f(1,.25f,.5f,.75f,1);
    GLfloat value[4];glGetVertexAttribfv(1,GL_CURRENT_VERTEX_ATTRIB,value);
    assert(value[0]==.25f && value[2]==.75f && value[3]==1);
    glDisableVertexAttribArray(0);
    glDeleteBuffers(2,buf);no_error();
}
static GLuint glsl_shader(GLenum stage,const char *source) {
    GLuint s=glCreateShader(stage);
    glShaderSource(s,1,&source,NULL);glCompileShader(s);
    GLint ok=0;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok){char log[160];glGetShaderInfoLog(s,sizeof log,NULL,log);fprintf(stderr,"%s\n",log);}
    assert(ok);return s;
}
static void test_glsl(void) {
    const char *vs=
        "#version 100\nattribute vec4 position; attribute vec4 shade;\n"
        "uniform mat4 transform; varying vec4 tint;\n"
        "void main() { gl_Position = transform * position; tint = shade; }";
    const char *fs=
        "#version 100\nprecision mediump float; varying vec4 tint; uniform vec4 scale;\n"
        "void main() { vec4 value = tint * scale; gl_FragColor = value; }";
    GLuint v=glsl_shader(GL_VERTEX_SHADER,vs),f=glsl_shader(GL_FRAGMENT_SHADER,fs);
    GLuint p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);
    glBindAttribLocation(p,3,"position");glBindAttribLocation(p,1,"shade");
    glLinkProgram(p);GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if(!ok){char log[160];glGetProgramInfoLog(p,sizeof log,NULL,log);fprintf(stderr,"%s\n",log);}
    assert(ok && glGetAttribLocation(p,"position")==3 && glGetAttribLocation(p,"shade")==1);
    GLint matrix=glGetUniformLocation(p,"transform"),scale=glGetUniformLocation(p,"scale");
    assert(matrix>=0 && scale>=0 && matrix!=scale);
    glUseProgram(p);
    const float identity[]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    glUniformMatrix4fv(matrix,1,GL_FALSE,identity);glUniform4f(scale,1,1,1,1);
    const float vertices[]={-.8f,-.8f,0,1,.8f,-.8f,0,1,0,.8f,0,1};
    GLuint buf;glGenBuffers(1,&buf);glBindBuffer(GL_ARRAY_BUFFER,buf);
    glBufferData(GL_ARRAY_BUFFER,sizeof vertices,vertices,GL_STATIC_DRAW);
    glVertexAttribPointer(3,4,GL_FLOAT,GL_FALSE,0,0);glEnableVertexAttribArray(3);
    glDisableVertexAttribArray(1);glVertexAttrib4f(1,0,1,0,1);
    glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();pixel(32,32,0,255,0,255);
    glDisableVertexAttribArray(3);
    glDeleteBuffers(1,&buf);glUseProgram(0);glDeleteProgram(p);
    glDeleteShader(v);glDeleteShader(f);no_error();
    v=glsl_shader(GL_VERTEX_SHADER,"attribute vec4 p; varying vec3 x; void main(){gl_Position=p; x=p.xyz;}");
    f=glsl_shader(GL_FRAGMENT_SHADER,"varying vec4 x; void main(){gl_FragColor=x;}");
    p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);
    glLinkProgram(p);glGetProgramiv(p,GL_LINK_STATUS,&ok);assert(!ok);
    glDeleteProgram(p);glDeleteShader(v);glDeleteShader(f);no_error();
}
static void test_render(void) {
    glClearColor(.25f,.5f,.75f,1);
    glClearDepthf(1);
    glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);no_error();
    pixel(0,0,64,128,191,255);
    glEnable(GL_SCISSOR_TEST);glScissor(0,0,16,16);
    glClearColor(1,0,0,1);glClear(GL_COLOR_BUFFER_BIT);no_error();
    pixel(4,4,255,0,0,255);pixel(4,60,64,128,191,255);pixel(30,4,64,128,191,255);
    glDisable(GL_SCISSOR_TEST);

    GLuint p=program(fragment);
    glUseProgram(p);
    /* Each vertex is xyz followed by rgba. */
    float vertices[]={
        -.8f,-.8f,0, 0,1,0,1,
         .8f,-.8f,0, 0,1,0,1,
          0,.8f,0, 0,1,0,1
    };
    GLuint bufs[2];glGenBuffers(2,bufs);
    glBindBuffer(GL_ARRAY_BUFFER,bufs[0]);
    glBufferData(GL_ARRAY_BUFFER,sizeof vertices,vertices,GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0,3,GL_FLOAT,0,7*sizeof(float),0);
    glVertexAttribPointer(1,4,GL_FLOAT,0,7*sizeof(float),(void *)(uintptr_t)(3*sizeof(float)));
    glEnableVertexAttribArray(0);glEnableVertexAttribArray(1);
    glEnable(GL_DEPTH_TEST);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();
    pixel(32,32,0,255,0,255);
    pixel(0,63,64,128,191,255);
    /* A farther red triangle must fail the depth test. */
    for(int i=0;i<3;i++){vertices[i*7+2]=.6f;vertices[i*7+3]=1;vertices[i*7+4]=0;}
    glBufferSubData(GL_ARRAY_BUFFER,0,sizeof vertices,vertices);
    unsigned short idx[]={2,1,0};
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,bufs[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof idx,idx,GL_STATIC_DRAW);
    glDrawElements(GL_TRIANGLES,3,GL_UNSIGNED_SHORT,0);no_error();
    pixel(32,32,0,255,0,255);
    /* A scissored depth clear permits the farther draw in the lower left. */
    glEnable(GL_SCISSOR_TEST);glScissor(0,0,32,64);
    glClearDepthf(1);glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glDrawElements(GL_TRIANGLES,3,GL_UNSIGNED_SHORT,0);no_error();
    pixel(24,28,255,0,0,255);pixel(40,28,0,255,0,255);
    glDisable(GL_DEPTH_TEST);

    /* Disabled attributes and a uniform use the TGSI constant convention. */
    GLuint u=program(uniform_fragment);
    glUseProgram(u);
    GLint loc=glGetUniformLocation(u,"u0");assert(loc==0);
    assert(glGetUniformLocation(u,"missing")==-1);
    glUniform4f(loc,0,0,1,1);
    glDisableVertexAttribArray(1);
    glVertexAttrib4f(1,1,1,1,1);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();
    pixel(32,32,0,0,255,255);
    glDeleteProgram(u);assert(glIsProgram(u));
    glUseProgram(p);assert(!glIsProgram(u));
    glDisableVertexAttribArray(1);glVertexAttrib4f(1,1,0,0,1);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();
    pixel(32,32,255,0,0,255);
    glDeleteProgram(p);glUseProgram(0);assert(!glIsProgram(p));
    glDeleteBuffers(2,bufs);
    glFinish();no_error();
}
static void test_state(void) {
    GLuint p=program(fragment),buf[2];
    glUseProgram(p);
    glGenBuffers(2,buf);
    struct vertex { float x,y; unsigned char rgba[4]; } v[]={
        {-.8f,-.8f,{255,0,0,255}},
        { .8f,-.8f,{255,0,0,255}},
        { 0,    .8f,{255,0,0,255}}
    };
    glBindBuffer(GL_ARRAY_BUFFER,buf[0]);
    glBufferData(GL_ARRAY_BUFFER,sizeof v,v,GL_STATIC_DRAW);
    glVertexAttribPointer(0,2,GL_FLOAT,0,sizeof v[0],0);
    glVertexAttribPointer(1,4,GL_UNSIGNED_BYTE,1,sizeof v[0],(void *)(uintptr_t)8);
    glEnableVertexAttribArray(0);glEnableVertexAttribArray(1);
    unsigned char indices[]={42,0,1,2};
    glClearColor(0,0,1,1);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glViewport(0,0,32,32);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,buf[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof indices,indices,GL_STATIC_DRAW);
    glDrawElements(GL_TRIANGLES,3,GL_UNSIGNED_BYTE,(void *)(uintptr_t)1);no_error();
    pixel(16,16,255,0,0,255);pixel(48,48,0,0,255,255);
    glDrawArrays(GL_TRIANGLES,2,3);assert(glGetError()==GL_INVALID_OPERATION);
    glDrawElements(GL_TRIANGLES,4,GL_UNSIGNED_BYTE,(void *)(uintptr_t)1);
    assert(glGetError()==GL_INVALID_OPERATION);
    glViewport(0,0,64,64);
    GLuint u=program(uniform_fragment);
    glUseProgram(u);
    glUniform4f(glGetUniformLocation(u,"u0"),1,0,0,.5f);
    glDisableVertexAttribArray(1);
    glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();
    pixel(32,32,128,0,127,191);
    glDisable(GL_BLEND);
    glPixelStorei(GL_PACK_ALIGNMENT,8);
    unsigned char packed[16];memset(packed,0x7f,sizeof packed);
    glReadPixels(-1,0,1,2,GL_RGBA,GL_UNSIGNED_BYTE,packed);no_error();
#ifdef GLES2_TEST_REAL
    assert(!packed[0] && !packed[1] && !packed[2] && !packed[3]);
    assert(packed[4]==0x7f && packed[7]==0x7f && !packed[8] && !packed[11]);
#endif
    glPixelStorei(GL_PACK_ALIGNMENT,4);
    glDeleteProgram(p);glDeleteProgram(u);glUseProgram(0);
    glDeleteBuffers(2,buf);no_error();
}
static void test_limits(void) {
    /* The color target, depth target and internal clear/attribute buffer
     * occupy three of the eight device resource IDs. */
    GLuint b[6];glGenBuffers(6,b);
    for(unsigned i=0;i<5;i++) {
        glBindBuffer(GL_ARRAY_BUFFER,b[i]);
        glBufferData(GL_ARRAY_BUFFER,32,NULL,GL_STATIC_DRAW);
        no_error();
    }
    glBindBuffer(GL_ARRAY_BUFFER,b[5]);
    glBufferData(GL_ARRAY_BUFFER,32,NULL,GL_STATIC_DRAW);
    assert(glGetError()==GL_OUT_OF_MEMORY);
    glDeleteBuffers(1,&b[0]);
    glBufferData(GL_ARRAY_BUFFER,32,NULL,GL_STATIC_DRAW);no_error();
    glDeleteBuffers(6,b);no_error();

    GLuint p=program(fragment);
    glBindAttribLocation(p,0,"color");
    glLinkProgram(p);
    GLint linked=1;glGetProgramiv(p,GL_LINK_STATUS,&linked);assert(!linked);
    char log[160];glGetProgramInfoLog(p,sizeof log,NULL,log);assert(log[0]);
    glBindAttribLocation(p,1,"color");glLinkProgram(p);
    glGetProgramiv(p,GL_LINK_STATUS,&linked);assert(linked);
    glDeleteProgram(p);no_error();
}
static void test_texture(void) {
    static const char *vs_src="VERT\nDCL IN[0]\nDCL OUT[0], POSITION\n"
        "DCL OUT[1], GENERIC[0]\n0: MOV OUT[0], IN[0]\n"
        "1: MOV OUT[1], IN[0]\n2: END\n";
    static const char *fs_src="FRAG\nDCL IN[0], GENERIC[0], PERSPECTIVE\n"
        "DCL OUT[0], COLOR\nDCL SAMP[0]\nDCL SVIEW[0], 2D, FLOAT\n"
        "0: TEX OUT[0], IN[0], SAMP[0], 2D\n1: END\n";
    GLuint v=shader(GL_VERTEX_SHADER,vs_src),f=shader(GL_FRAGMENT_SHADER,fs_src);
    GLuint p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);
    glLinkProgram(p);GLint linked=0;glGetProgramiv(p,GL_LINK_STATUS,&linked);assert(linked);
    glUseProgram(p);GLint sampler=glGetUniformLocation(p,"s0");assert(sampler>=0);
    glUniform1i(sampler,1);
    GLuint tex,buf;glGenTextures(1,&tex);assert(!glIsTexture(tex));
    glActiveTexture(GL_TEXTURE0+1);glBindTexture(GL_TEXTURE_2D,tex);assert(glIsTexture(tex));
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    const unsigned char green[]={0,255,0,255};
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,green);
    const float vertices[]={-.8f,-.8f,0,1,.8f,-.8f,0,1,0,.8f,0,1};
    glGenBuffers(1,&buf);glBindBuffer(GL_ARRAY_BUFFER,buf);
    glBufferData(GL_ARRAY_BUFFER,sizeof vertices,vertices,GL_STATIC_DRAW);
    glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,0,0);
    glEnableVertexAttribArray(0);glDisableVertexAttribArray(1);
    glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();pixel(32,32,0,255,0,255);
    const unsigned char red[]={255,0,0,255};
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,red);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();pixel(32,32,255,0,0,255);
    glDeleteTextures(1,&tex);assert(!glIsTexture(tex));
    glDrawArrays(GL_TRIANGLES,0,3);assert(glGetError()==GL_INVALID_OPERATION);
    glDeleteBuffers(1,&buf);glDeleteProgram(p);glUseProgram(0);
    glDeleteShader(v);glDeleteShader(f);glActiveTexture(GL_TEXTURE0);no_error();
}
/* Exercise the compiler through the public GL API and real virgl readback. */
static void test_glsl_builtins(void) {
    const char *vs="attribute vec4 p; void main(){gl_Position=p;}";
    const char *fs="precision mediump float; void main(){"
        "vec3 a = normalize(vec3(0.0, 2.0, 0.0));"
        "vec3 b = mix(vec3(1.0,0.0,0.0),a,0.75);"
        "vec3 c = clamp(b,0.0,1.0);"
        "float d = distance(vec2(0.0,0.0),vec2(0.0,1.0));"
        "gl_FragColor=vec4(c,d);}";
    GLuint v=glsl_shader(GL_VERTEX_SHADER,vs),f=glsl_shader(GL_FRAGMENT_SHADER,fs);
    GLuint p=glCreateProgram();glAttachShader(p,v);glAttachShader(p,f);glLinkProgram(p);
    GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if(!ok){char log[160];glGetProgramInfoLog(p,sizeof log,NULL,log);fprintf(stderr,"%s\n",log);}
    assert(ok);glUseProgram(p);
    const float vertices[]={-.8f,-.8f,0,1,.8f,-.8f,0,1,0,.8f,0,1};
    GLuint b;glGenBuffers(1,&b);glBindBuffer(GL_ARRAY_BUFFER,b);
    glBufferData(GL_ARRAY_BUFFER,sizeof vertices,vertices,GL_STATIC_DRAW);
    glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,0,0);glEnableVertexAttribArray(0);
    glClearColor(0,0,0,1);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();pixel(32,32,64,191,0,255);
    glDisableVertexAttribArray(0);glDeleteBuffers(1,&b);glUseProgram(0);
    glDeleteProgram(p);glDeleteShader(v);glDeleteShader(f);no_error();
    GLuint bad=glCreateShader(GL_FRAGMENT_SHADER);
    const char *src="void main(){gl_FragColor=vec4(clamp(vec3(1.0),vec2(0.0),1.0),1.0);}";
    glShaderSource(bad,1,&src,NULL);glCompileShader(bad);
    glGetShaderiv(bad,GL_COMPILE_STATUS,&ok);assert(!ok);
    glDeleteShader(bad);no_error();
}
static void test_framebuffer(void) {
    GLuint fb,tex,rb;
    GLint v=0;
    glGenFramebuffers(1,&fb);assert(fb && !glIsFramebuffer(fb));
    glBindFramebuffer(GL_FRAMEBUFFER,fb);assert(glIsFramebuffer(fb));
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    glClear(GL_COLOR_BUFFER_BIT);assert(glGetError()==GL_INVALID_FRAMEBUFFER_OPERATION);
    glGenTextures(1,&tex);glBindTexture(GL_TEXTURE_2D,tex);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,32,16,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
    glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,tex,0);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    glGenRenderbuffers(1,&rb);glBindRenderbuffer(GL_RENDERBUFFER,rb);
    glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,16,16);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_STENCIL_ATTACHMENT,GL_RENDERBUFFER,rb);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS);
    glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH24_STENCIL8,32,16);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,
                                          GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,&v);
    assert(v==(GLint)tex);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER,GL_RENDERBUFFER_WIDTH,&v);assert(v==32);
    glClearColor(1,0,.25f,1);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);no_error();
    pixel(12,8,255,0,64,255);
    glBindFramebuffer(GL_FRAMEBUFFER,0);
    glClearColor(0,1,0,1);glClear(GL_COLOR_BUFFER_BIT);no_error();pixel(12,8,0,255,0,255);
    glBindFramebuffer(GL_FRAMEBUFFER,fb);pixel(12,8,255,0,64,255);
    glDeleteRenderbuffers(1,&rb);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE);
    glDeleteTextures(1,&tex);
    assert(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    glDeleteFramebuffers(1,&fb);glGetIntegerv(GL_FRAMEBUFFER_BINDING,&v);assert(!v);
    no_error();
}
static void test_stencil(void) {
    GLuint p=program(uniform_fragment),buf;
    const float vertices[]={-.95f,-.95f,0,1,.95f,-.95f,0,1,0,.95f,0,1};
    glUseProgram(p);
    glUniform4f(glGetUniformLocation(p,"u0"),1,0,0,1);
    glGenBuffers(1,&buf);glBindBuffer(GL_ARRAY_BUFFER,buf);
    glBufferData(GL_ARRAY_BUFFER,sizeof vertices,vertices,GL_STATIC_DRAW);
    glVertexAttribPointer(0,4,GL_FLOAT,0,0,0);glEnableVertexAttribArray(0);
    glDisable(GL_DEPTH_TEST);glDisable(GL_STENCIL_TEST);
    glClearColor(0,0,0,1);glClearStencil(1);
    glClear(GL_COLOR_BUFFER_BIT|GL_STENCIL_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);glScissor(0,0,32,64);
    glClearStencil(2);glClear(GL_STENCIL_BUFFER_BIT);glDisable(GL_SCISSOR_TEST);
    glEnable(GL_STENCIL_TEST);glStencilFunc(GL_EQUAL,2,255);
    glStencilOp(GL_KEEP,GL_KEEP,GL_KEEP);
    glDrawArrays(GL_TRIANGLES,0,3);no_error();
    pixel(24,24,255,0,0,255);pixel(40,24,0,0,0,255);
    glDisable(GL_STENCIL_TEST);glStencilMask(255);
    glDeleteBuffers(1,&buf);glDeleteProgram(p);glUseProgram(0);no_error();
}
int main(void) {
#ifdef GLES2_TEST_REAL
    struct virgl_renderer_callbacks cb={.version=1,.write_fence=fence};
    int rc=virgl_renderer_init(&renderer_cookie,
        VIRGL_RENDERER_USE_EGL|VIRGL_RENDERER_USE_SURFACELESS,&cb);
    if(rc){fprintf(stderr,"virgl init %d\n",rc);return 1;}
#endif
    assert(!kilons_gles2_create(NULL,0,1) && errno==EINVAL);
    kilons_gles2_context *c=kilons_gles2_create(NULL,64,64);assert(c);
    kilons_gles2_make_current(c);
    test_api();test_render();test_state();test_limits();test_texture();test_glsl();test_glsl_builtins();
    test_framebuffer();test_stencil();
#ifndef GLES2_TEST_REAL
    fail_submit=submits+1;
    glClearColor(1,1,1,1);glClear(GL_COLOR_BUFFER_BIT);
    assert(glGetError()==GL_CONTEXT_LOST_KHR);
    assert(glGetError()==GL_NO_ERROR);
#endif
    assert(!kilons_gles2_destroy(c));assert(!opened);
#ifdef GLES2_TEST_REAL
    virgl_renderer_cleanup(&renderer_cookie);
#endif
    printf("GLES2 subset PASS (%u submits, %u transfers)\n",submits,transfers);
    return 0;
}
