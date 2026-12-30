/* Interactive 3D cube. The GPU renders offscreen; the desktop presents readback. */
#include "app.h"
#include <GLES2/gl2kilons.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>

enum { W=256, H=192 };
static const signed char corners[8][3]={
    {-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},
    {-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1}
};
static const unsigned char faces[6][4]={
    {0,3,2,1},{4,5,6,7},{0,4,7,3},{1,2,6,5},{0,1,5,4},{3,7,6,2}
};
static const unsigned char colors[6][3]={
    {240,90,65},{55,175,230},{120,85,220},{60,210,145},{235,170,55},{230,95,155}
};
static GLuint compile(GLenum type,const char *source) {
    GLuint s=glCreateShader(type);
    glShaderSource(s,1,&source,NULL);glCompileShader(s);
    GLint ok=0;glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if(!ok) {
        char log[160];glGetShaderInfoLog(s,sizeof log,NULL,log);
        fprintf(stderr,"glscene shader: %s\n",log);glDeleteShader(s);return 0;
    }
    return s;
}
static void vertices(float out[36*8],float cy,float sy,float cx,float sx) {
    static const unsigned char order[6]={0,1,2,0,2,3};
    for(unsigned f=0;f<6;f++)for(unsigned j=0;j<6;j++) {
        const signed char *v=corners[faces[f][order[j]]];
        float x=v[0]*cy+v[2]*sy,z=-v[0]*sy+v[2]*cy;
        float y=v[1]*cx-z*sx;z=v[1]*sx+z*cx;
        float *p=out+(f*6+j)*8;
        /* Clip coordinates with perspective, depth in the GL clip range. */
        p[0]=x*.88f;p[1]=y*1.12f;p[2]=z*.48f;p[3]=3.8f+z;
        for(unsigned k=0;k<3;k++)p[4+k]=colors[f][k]/255.0f;
        p[7]=1;
    }
}
static void rotate(float *c,float *s,float dc,float ds) {
    float x=*c*dc-*s*ds,y=*s*dc+*c*ds;
    *c=x;*s=y;
}
int main(void) {
    struct kg_client window;
    struct kg_surface surface={0};
    if(kg_app_size(&surface,400,300)<0)return 1;
    if(kg_client_open(&window,"3D scene",surface.width,surface.height)<0) {
        fprintf(stderr,"glscene: start kdesktop first\n");free(surface.pixels);return 1;
    }
    unsigned char *pixels=malloc(W*H*4);
    kilons_gles2_context *ctx=kilons_gles2_create(NULL,W,H);
    GLuint vs=0,fs=0,program=0,buffer=0;
    int result=1,paused=0,dirty=1,frames=0;
    float cy=.8f,sy=.6f,cx=.92f,sx=.392f,mesh[36*8];
    const char *failure=NULL;
    if(!pixels || !ctx) {failure="Enable virtio-vga-gl for 3D";goto done;}
    kilons_gles2_make_current(ctx);
    vs=compile(GL_VERTEX_SHADER,
        "attribute vec4 position; attribute vec4 shade; varying vec4 tint;"
        "void main(){gl_Position=position; tint=shade;}");
    fs=compile(GL_FRAGMENT_SHADER,
        "precision mediump float; varying vec4 tint; void main(){gl_FragColor=tint;}");
    if(!vs || !fs){failure="Shader compilation failed";goto done;}
    program=glCreateProgram();glAttachShader(program,vs);glAttachShader(program,fs);
    glBindAttribLocation(program,0,"position");glBindAttribLocation(program,1,"shade");
    glLinkProgram(program);GLint linked=0;glGetProgramiv(program,GL_LINK_STATUS,&linked);
    if(!linked){failure="Shader link failed";goto done;}
    glUseProgram(program);
    glGenBuffers(1,&buffer);glBindBuffer(GL_ARRAY_BUFFER,buffer);
    glBufferData(GL_ARRAY_BUFFER,sizeof mesh,NULL,GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,8*sizeof(float),NULL);
    glVertexAttribPointer(1,4,GL_FLOAT,GL_FALSE,8*sizeof(float),(void *)(4*sizeof(float)));
    glEnableVertexAttribArray(0);glEnableVertexAttribArray(1);glEnable(GL_DEPTH_TEST);
    glClearColor(.035f,.06f,.09f,1);
    for(;;) {
        if(dirty || !paused) {
            vertices(mesh,cy,sy,cx,sx);
            glBufferSubData(GL_ARRAY_BUFFER,0,sizeof mesh,mesh);
            glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
            glDrawArrays(GL_TRIANGLES,0,36);
            glReadPixels(0,0,W,H,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
            if(glGetError()){failure="GPU rendering failed";goto done;}
            struct kg_rect all={0,0,surface.width,surface.height};
            kg_fill(surface,all,0xff09121b);
            int height=surface.height>28?surface.height-28:1;
            for(int y=0;y<height;y++)for(int x=0;x<surface.width;x++) {
                size_t src=((size_t)(H-1-y*H/height)*W+x*W/surface.width)*4;
                surface.pixels[(size_t)y*surface.stride+x]=0xff000000U |
                    (uint32_t)pixels[src]<<16 | (uint32_t)pixels[src+1]<<8 | pixels[src+2];
            }
            kg_text(surface,8,height+5,"Space pause | arrows rotate",0xffd5e5f5,all);
            if(kg_client_present(&window,surface,all)<0)break;
            if(!frames++)fprintf(stderr,"glscene: first 3D frame presented\n");
            dirty=0;
            if(!paused){rotate(&cy,&sy,.9992f,.04f);rotate(&cx,&sx,.9997f,.024f);}
        }
        struct pollfd p={window.fd,POLLIN,0};
        int rc=poll(&p,1,paused?-1:66);
        if(rc<0 && errno==EINTR)continue;
        if(rc<0 || (p.revents&(POLLERR|POLLHUP|POLLNVAL)))break;
        struct kg_message m;
        while((rc=kg_client_event(&window,&m))>0) {
            if(m.type==KG_EVENT_CLOSE)goto done;
            if(m.type==KG_EVENT_CONFIGURE && kg_app_size(&surface,m.c,m.d)==0)dirty=1;
            if(m.type==KG_EVENT_KEY && m.b) {
                if(m.a==57) {
                    paused=!paused;
                    fprintf(stderr,"glscene: %s\n",paused?"paused":"resumed");
                }
                if(m.a==105)rotate(&cy,&sy,.98f,-.2f);
                if(m.a==106)rotate(&cy,&sy,.98f,.2f);
                if(m.a==103)rotate(&cx,&sx,.98f,-.2f);
                if(m.a==108)rotate(&cx,&sx,.98f,.2f);
                dirty=1;
            }
        }
        if(rc<0)break;
    }
    result=0;
done:
    if(failure) {
        struct kg_rect all={0,0,surface.width,surface.height};
        kg_fill(surface,all,0xff182838);
        kg_text(surface,12,18,failure,0xffffffff,all);
        (void)kg_client_present(&window,surface,all);
        fprintf(stderr,"glscene: %s\n",failure);
        /* Keep the explanation visible until the window is closed. */
        struct pollfd p={window.fd,POLLIN,0};struct kg_message m;
        while(poll(&p,1,-1)>0) {
            int rc;while((rc=kg_client_event(&window,&m))>0)
                if(m.type==KG_EVENT_CLOSE)goto cleanup;
            if(rc<0 || (p.revents&(POLLERR|POLLHUP|POLLNVAL)))break;
        }
    }
cleanup:
    if(ctx) {
        if(buffer)glDeleteBuffers(1,&buffer);
        if(program)glDeleteProgram(program);
        if(vs)glDeleteShader(vs);
        if(fs)glDeleteShader(fs);
        if(kilons_gles2_destroy(ctx)<0)result=1;
    }
    free(pixels);free(surface.pixels);kg_client_close(&window);
    return result;
}
