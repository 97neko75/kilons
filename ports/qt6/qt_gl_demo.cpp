/* A Qt QWindow using the kilons QPA OpenGL context. */
#include <QtGui/QGuiApplication>
#include <QtGui/QOpenGLContext>
#include <QtGui/QOpenGLFunctions>
#include <QtGui/QOffscreenSurface>
#include <QtOpenGL/QOpenGLFramebufferObject>
#include <QtGui/QSurfaceFormat>
#include <QtGui/QWindow>
#include <QtCore/QTimer>
#include <QtCore/QCoreApplication>
#include <cstring>
#include <cstdio>

class Scene final : public QWindow {
    QOpenGLContext context_;
    QOffscreenSurface offscreen_;
    QTimer timer_;
    GLuint program_=0,buffer_=0;
    bool ready_=false;
    bool smoke_=false;
    unsigned frames_=0;
    QOpenGLFunctions *gl_=nullptr;
    bool initialize() {
        gl_=context_.functions();
        if(!gl_)return false;
        gl_->initializeOpenGLFunctions();
        const char *sources[]={
            "attribute vec4 position; attribute vec4 shade; varying vec4 tint;"
            "void main(){gl_Position=position; tint=shade;}",
            "precision mediump float; varying vec4 tint; void main(){gl_FragColor=tint;}"
        };
        GLuint shaders[2];
        for(int i=0;i<2;i++) {
            shaders[i]=gl_->glCreateShader(i?GL_FRAGMENT_SHADER:GL_VERTEX_SHADER);
            gl_->glShaderSource(shaders[i],1,&sources[i],nullptr);gl_->glCompileShader(shaders[i]);
            GLint ok=0;gl_->glGetShaderiv(shaders[i],GL_COMPILE_STATUS,&ok);
            if(!ok)return false;
        }
        program_=gl_->glCreateProgram();
        gl_->glAttachShader(program_,shaders[0]);gl_->glAttachShader(program_,shaders[1]);
        gl_->glBindAttribLocation(program_,0,"position");gl_->glBindAttribLocation(program_,1,"shade");
        gl_->glLinkProgram(program_);GLint ok=0;gl_->glGetProgramiv(program_,GL_LINK_STATUS,&ok);
        if(!ok)return false;
        gl_->glUseProgram(program_);
        static const float data[]={
            -.8f,-.8f,0,1, 1,.2f,.1f,1,
             .8f,-.8f,0,1, .1f,1,.2f,1,
               0, .8f,0,1, .2f,.3f,1,1
        };
        gl_->glGenBuffers(1,&buffer_);gl_->glBindBuffer(GL_ARRAY_BUFFER,buffer_);
        gl_->glBufferData(GL_ARRAY_BUFFER,sizeof data,data,GL_STATIC_DRAW);
        gl_->glVertexAttribPointer(0,4,GL_FLOAT,GL_FALSE,8*sizeof(float),nullptr);
        gl_->glVertexAttribPointer(1,4,GL_FLOAT,GL_FALSE,8*sizeof(float),
                       reinterpret_cast<const void *>(4*sizeof(float)));
        gl_->glEnableVertexAttribArray(0);gl_->glEnableVertexAttribArray(1);
        /* Exercise the Qt FBO abstraction as well as the window framebuffer. */
        QOpenGLFramebufferObjectFormat format;
        format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
        QOpenGLFramebufferObject target(QSize(32,32),format);
        if(!target.isValid() || target.attachment()!=QOpenGLFramebufferObject::CombinedDepthStencil || !target.bind())return false;
        gl_->glClearColor(1,0,.25f,1);
        gl_->glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        GLubyte pixel[4]={};
        gl_->glReadPixels(8,8,1,1,GL_RGBA,GL_UNSIGNED_BYTE,pixel);
        target.release();
        if(pixel[0]<250 || pixel[1]>2 || pixel[2]<60 || pixel[2]>68 || pixel[3]<250)
            return false;
        return true;
    }
    void render() {
        if(!isExposed() || width()>512 || height()>512 || !context_.makeCurrent(this))return;
        if(!ready_) {
            ready_=initialize();
            if(!ready_){std::fprintf(stderr,"Qt 3D initialization failed\n");return;}
            std::puts("KILONS_QT_3D_READY");std::fflush(stdout);
        }
        gl_->glViewport(0,0,width(),height());gl_->glClearColor(.03f,.06f,.1f,1);
        gl_->glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);gl_->glDrawArrays(GL_TRIANGLES,0,3);
        if(smoke_) {
            GLubyte center[4]={},corner[4]={};
            gl_->glReadPixels(width()/2,height()/2,1,1,GL_RGBA,GL_UNSIGNED_BYTE,center);
            gl_->glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,corner);
            GLenum error=gl_->glGetError();
            bool ok=error==GL_NO_ERROR && center[3]>250 &&
                (center[0]>80 || center[1]>80 || center[2]>80) &&
                corner[0]<20 && corner[1]<30 && corner[2]<40;
            if(!ok) {
                std::fprintf(stderr,"QT_KILONS_GL_GUEST FAIL error=%u center=%u,%u,%u,%u corner=%u,%u,%u,%u\n",
                    unsigned(error),center[0],center[1],center[2],center[3],
                    corner[0],corner[1],corner[2],corner[3]);
                std::fflush(stderr);context_.doneCurrent();QCoreApplication::exit(1);return;
            }
        }
        context_.swapBuffers(this);context_.doneCurrent();
        if(smoke_ && ++frames_==3) {
            std::puts("QT_KILONS_GL_GUEST PASS");std::fflush(stdout);
            timer_.stop();QTimer::singleShot(500,qApp,&QCoreApplication::quit);
        }
    }
protected:
    void exposeEvent(QExposeEvent *) override { if(isExposed())render(); }
public:
    explicit Scene(bool smoke) : smoke_(smoke) {
        setSurfaceType(QSurface::OpenGLSurface);
        QSurfaceFormat fmt;fmt.setRenderableType(QSurfaceFormat::OpenGLES);
        fmt.setVersion(2,0);fmt.setDepthBufferSize(24);setFormat(fmt);
        context_.setFormat(fmt);
        setTitle(QStringLiteral("kilons Qt 3D"));resize(256,192);
        QObject::connect(&timer_,&QTimer::timeout,this,[this]{render();});
    }
    bool start() {
        if(!context_.create())return false;
        offscreen_.setFormat(context_.format());
        offscreen_.create();
        if(!offscreen_.isValid() || !context_.makeCurrent(&offscreen_))return false;
        ready_=initialize();
        context_.doneCurrent();
        if(!ready_)return false;
        std::puts("KILONS_QT_3D_READY");std::fflush(stdout);
        show();timer_.start(100);return true;
    }
};
int main(int argc,char **argv) {
    QGuiApplication app(argc,argv);
    bool smoke=false;
    for(int i=1;i<argc;i++)if(!std::strcmp(argv[i],"--guest-smoke"))smoke=true;
    Scene scene(smoke);
    if(!scene.start()){std::fprintf(stderr,"Cannot create kilons OpenGL context\n");return 1;}
    return app.exec();
}
