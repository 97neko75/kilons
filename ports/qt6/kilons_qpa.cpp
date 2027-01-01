// Raster QPA adapter for the kilons desktop protocol.
// Requires matching Qt private headers and libraries.
#include <QtCore/QSocketNotifier>
#include <QtCore/QByteArray>
#include <QtCore/QDirIterator>
#include <QtCore/QDebug>
#include <QtCore/QFile>
#include <QtGui/QImage>
#include <QtGui/QWindow>
#include <QtGui/QRegion>
#include <QtGui/private/qtguiglobal_p.h>
#include <QtGui/private/qgenericunixeventdispatcher_p.h>
#if !QT_CONFIG(freetype)
#error "kilons QPA requires a Qt Gui build with FreeType enabled"
#endif
#include <QtGui/private/qfreetypefontdatabase_p.h>
#include <QtGui/QFont>
#include <QtGui/QClipboard>
#include <QtCore/QMimeData>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformintegrationplugin.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qplatformbackingstore.h>
#include <qpa/qplatformclipboard.h>
#include <qpa/qwindowsysteminterface.h>
#include <algorithm>
#include <cstring>
#include <utility>
#if !defined(QT_NO_OPENGL) && defined(KILONS_QT_VIRGL)
#define KILONS_QPA_OPENGL 1
#include <QtGui/QOpenGLContext>
#include <QtGui/QOffscreenSurface>
#include <qpa/qplatformopenglcontext.h>
#include <qpa/qplatformoffscreensurface.h>
#include <qpa/qplatformsurface.h>
#include "kilons_gl_bridge.h"
#endif
extern "C" {
#include "../../system/gui/client.h"
}

class KilonsScreen final : public QPlatformScreen {
    QSize size_;
public:
    explicit KilonsScreen(QSize size) : size_(size) {}
    QRect geometry() const override { return QRect(QPoint(0,0),size_); }
    QRect availableGeometry() const override {
        return QRect(0,0,size_.width(),std::max(1,size_.height()-32));
    }
    int depth() const override { return 32; }
    QImage::Format format() const override { return QImage::Format_RGB32; }
    QString name() const override { return QStringLiteral("kilons-fb0"); }
};

class KilonsFonts final : public QFreeTypeFontDatabase {
public:
    QString fontDir() const override { return QStringLiteral("/usr/share/fonts"); }
    QFont defaultFont() const override { return QFont(QStringLiteral("DejaVu Sans"),10); }
    void populateFontDatabase() override {
        // Host distributions commonly keep fonts in subdirectories. Kilons
        // installs its fonts directly in fontDir().
        QDirIterator files(fontDir(), {QStringLiteral("*.ttf"), QStringLiteral("*.otf"),
                                       QStringLiteral("*.ttc"), QStringLiteral("*.otc")},
                           QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
        int registered = 0;
        auto registerFile = [&](const QString &name) {
            QFile file(name);
            if (!file.open(QIODevice::ReadOnly)) return;
            const QByteArray data = file.readAll();
            if (!data.isEmpty()) registered += addTTFile(data, QByteArray()).size();
        };
        while (files.hasNext()) registerFile(files.next());
        if (!registered) {
            registerFile(fontDir() + QStringLiteral("/DejaVuSans.ttf"));
            registerFile(fontDir() + QStringLiteral("/DejaVuSansMono.ttf"));
        }
        if (!registered) qWarning() << "kilons: no fonts registered from" << fontDir();
    }
};

/* The input device reports translated PS/2 set-1 keys using Linux key
 * numbers. Printable text currently follows the US keyboard layout. */
static int keyForCode(int c) {
    static const char row1[]="1234567890-=";
    static const char row2[]="QWERTYUIOP[]";
    static const char row3[]="ASDFGHJKL;'\x60";
    static const char row4[]="ZXCVBNM,./";
    if(c>=2 && c<14)return row1[c-2];
    if(c>=16 && c<28)return row2[c-16];
    if(c>=30 && c<42)return row3[c-30];
    if(c==43)return Qt::Key_Backslash;
    if(c>=44 && c<54)return row4[c-44];
    if(c>=59 && c<=68)return Qt::Key_F1+c-59;
    switch(c) {
    case 1:return Qt::Key_Escape;
    case 14:return Qt::Key_Backspace;
    case 15:return Qt::Key_Tab;
    case 28:case 96:return Qt::Key_Return;
    case 29:case 97:return Qt::Key_Control;
    case 42:case 54:return Qt::Key_Shift;
    case 56:case 100:return Qt::Key_Alt;
    case 57:return Qt::Key_Space;
    case 58:return Qt::Key_CapsLock;
    case 87:return Qt::Key_F11;
    case 88:return Qt::Key_F12;
    case 102:return Qt::Key_Home;
    case 103:return Qt::Key_Up;
    case 104:return Qt::Key_PageUp;
    case 105:return Qt::Key_Left;
    case 106:return Qt::Key_Right;
    case 107:return Qt::Key_End;
    case 108:return Qt::Key_Down;
    case 109:return Qt::Key_PageDown;
    case 110:return Qt::Key_Insert;
    case 111:return Qt::Key_Delete;
    case 125:case 126:return Qt::Key_Meta;
    default:return 0;
    }
}
static QString keyText(int key,bool shift,bool caps) {
    if(key>='A' && key<='Z')
        return QString(QChar((shift!=caps)?key:key-'A'+'a'));
    if(key==Qt::Key_Return)return QStringLiteral("\n");
    if(key==Qt::Key_Tab)return QStringLiteral("\t");
    if(key>=32 && key<=126) {
        const char *plain="1234567890-=[];'\x60\\,./";
        const char *upper="!@#$%^&*()_+{}:\"~|<>?";
        if(shift)for(int i=0;plain[i];i++)if(key==plain[i])return QString(QChar(upper[i]));
        return QString(QChar(key));
    }
    return {};
}

/* The compositor retains bounded UTF-8 text across client exits. */
class KilonsClipboard final : public QPlatformClipboard {
    QMimeData *data_=nullptr;
    uint32_t generation_=0,owned_=0;
    bool owns_=false;
public:
    ~KilonsClipboard() override { delete data_; }
    bool supportsMode(QClipboard::Mode mode) const override { return mode==QClipboard::Clipboard; }
    bool ownsMode(QClipboard::Mode mode) const override { return supportsMode(mode) && owns_; }
    void refresh(bool notify) {
        char text[KG_CLIPBOARD_MAX];size_t length=0;uint32_t generation=0;
        if(kg_clipboard_get(text,sizeof text,&length,&generation)<0 ||
           (data_ && generation==generation_))return;
        generation_=generation;
        if(generation_!=owned_)owns_=false;
        delete data_;data_=new QMimeData;
        data_->setText(QString::fromUtf8(text,qsizetype(length)));
        if(notify)emitChanged(QClipboard::Clipboard);
    }
    QMimeData *mimeData(QClipboard::Mode mode) override {
        if(!supportsMode(mode))return nullptr;
        refresh(false);
        return data_;
    }
    void setMimeData(QMimeData *data,QClipboard::Mode mode) override {
        if(!supportsMode(mode)) {delete data;return;}
        QByteArray text=data?data->text().toUtf8():QByteArray();
        uint32_t generation=0;
        if(text.size()>KG_CLIPBOARD_MAX ||
           kg_clipboard_set(text.constData(),size_t(text.size()),&generation)<0) {delete data;return;}
        /* Only text is shared by the compositor. Keep the local view consistent
           with what other applications can retrieve. */
        if(data_!=data)delete data_;
        else data_=nullptr;
        delete data;
        data_=new QMimeData;
        data_->setText(QString::fromUtf8(text));
        generation_=owned_=generation;owns_=true;
        emitChanged(mode);
    }
};
static KilonsClipboard *clipboardBackend=nullptr;

class KilonsWindow final : public QPlatformWindow {
    kg_client client_{-1,{},0};
    QSocketNotifier *notifier_=nullptr;
    bool active_=false, keys_[128]={}, caps_=false;
    Qt::KeyboardModifiers modifiers() const {
        Qt::KeyboardModifiers m=Qt::NoModifier;
        if(keys_[42] || keys_[54])m|=Qt::ShiftModifier;
        if(keys_[29] || keys_[97])m|=Qt::ControlModifier;
        if(keys_[56] || keys_[100])m|=Qt::AltModifier;
        if(keys_[125] || keys_[126])m|=Qt::MetaModifier;
        return m;
    }
    void receive() {
        kg_message m{};
        int rc;
        while((rc=kg_client_event(&client_,&m))>0) {
            if(m.type==KG_EVENT_CONFIGURE) {
                QRect r(m.a,m.b,m.c,m.d);
                if(r.isValid() && r!=geometry()) {
                    QPlatformWindow::setGeometry(r);
                    QWindowSystemInterface::handleGeometryChange(window(),r);
                    QWindowSystemInterface::handleExposeEvent(window(),QRegion(QRect(QPoint(),r.size())));
                }
            } else if(m.type==KG_EVENT_FOCUS) {
                active_=m.a!=0;
                if(active_)QWindowSystemInterface::handleFocusWindowChanged(window(),Qt::ActiveWindowFocusReason);
                else {
                    /* A release may have gone to a different client. */
                    for(int code=0;code<128;code++)if(keys_[code]) {
                        keys_[code]=false;
                        if(int key=keyForCode(code))
                            QWindowSystemInterface::handleKeyEvent(window(),QEvent::KeyRelease,key,modifiers());
                    }
                    QWindowSystemInterface::handleFocusWindowChanged(nullptr,Qt::ActiveWindowFocusReason);
                }
            } else if(m.type==KG_EVENT_CLOSE) {
                if(notifier_)notifier_->setEnabled(false);
                QWindowSystemInterface::handleCloseEvent(window());
                return;
            } else if(m.type==KG_EVENT_CLIPBOARD) {
                if(clipboardBackend)clipboardBackend->refresh(true);
            } else if(m.type==KG_EVENT_ENTER) {
                QPointF local(m.a,m.b);
                QWindowSystemInterface::handleEnterEvent(window(),local,local+geometry().topLeft());
            } else if(m.type==KG_EVENT_LEAVE) {
                QWindowSystemInterface::handleLeaveEvent(window());
            } else if(m.type==KG_EVENT_WHEEL) {
                QPointF local(m.a,m.b);
                QWindowSystemInterface::handleWheelEvent(window(),local,local+geometry().topLeft(),
                    QPoint(),QPoint(0,m.c*120),modifiers());
            } else if(m.type==KG_EVENT_POINTER) {
                Qt::MouseButtons buttons=Qt::NoButton;
                if(m.c&1)buttons|=Qt::LeftButton;
                if(m.c&2)buttons|=Qt::RightButton;
                if(m.c&4)buttons|=Qt::MiddleButton;
                if(m.c&8)buttons|=Qt::BackButton;
                if(m.c&16)buttons|=Qt::ForwardButton;
                Qt::MouseButton button=m.d==1?Qt::LeftButton:m.d==2?Qt::RightButton:
                    m.d==4?Qt::MiddleButton:m.d==8?Qt::BackButton:
                    m.d==16?Qt::ForwardButton:Qt::NoButton;
                QEvent::Type type=button==Qt::NoButton?QEvent::MouseMove:
                    buttons.testFlag(button)?QEvent::MouseButtonPress:QEvent::MouseButtonRelease;
                QPointF local(m.a,m.b);
                QWindowSystemInterface::handleMouseEvent(window(),local,local+geometry().topLeft(),
                    buttons,button,type,modifiers());
            } else if(m.type==KG_EVENT_KEY && m.a>=0 && m.a<128) {
                int code=m.a,key=keyForCode(code);
                bool repeat=keys_[code] && m.b;
                keys_[code]=m.b!=0;
                if(code==58 && m.b && !repeat)caps_=!caps_;
                if(key)QWindowSystemInterface::handleKeyEvent(window(),
                    m.b?QEvent::KeyPress:QEvent::KeyRelease,key,modifiers(),
                    keyText(key,keys_[42] || keys_[54],caps_),repeat);
            }
        }
        if(rc<0 && notifier_) {
            notifier_->setEnabled(false);
            QWindowSystemInterface::handleCloseEvent(window());
        }
    }
    void disconnectClient() {
        delete notifier_;notifier_=nullptr;
        kg_client_close(&client_);active_=false;
    }
public:
    explicit KilonsWindow(QWindow *w) : QPlatformWindow(w) {}
    ~KilonsWindow() override { disconnectClient(); }
    bool isActive() const override { return active_; }
    bool connected() const { return client_.fd>=0; }
    void setVisible(bool visible) override {
        if(!visible) {
            disconnectClient();
            QWindowSystemInterface::handleExposeEvent(window(),QRegion());
            return;
        }
        if(!connected()) {
            QRect r=geometry();
            int w=std::clamp(r.width(),1,KG_MAX_W),h=std::clamp(r.height(),1,KG_MAX_H);
            QByteArray title=window()->title().toUtf8();
            if(kg_client_open(&client_,title.constData(),w,h)<0)return;
            notifier_=new QSocketNotifier(client_.fd,QSocketNotifier::Read);
            QObject::connect(notifier_,&QSocketNotifier::activated,notifier_,[this]{receive();});
            if(!r.topLeft().isNull())kg_client_move(&client_,r.x(),r.y());
        }
        QWindowSystemInterface::handleExposeEvent(window(),QRegion(QRect(QPoint(),geometry().size())));
    }
    void setGeometry(const QRect &r) override {
        QRect old=geometry();
        QPlatformWindow::setGeometry(r);
        if(!connected())return;
        if(r.size()!=old.size())
            kg_client_resize(&client_,std::clamp(r.width(),1,KG_MAX_W),std::clamp(r.height(),1,KG_MAX_H));
        if(r.topLeft()!=old.topLeft())kg_client_move(&client_,r.x(),r.y());
    }
    void setWindowTitle(const QString &title) override {
        if(connected())kg_client_title(&client_,title.toUtf8().constData());
    }
    void requestActivateWindow() override { if(connected())kg_client_activate(&client_); }
    void present(const QImage &image,const QRect &rect) {
        if(!connected() || image.isNull())return;
        kg_surface s{reinterpret_cast<uint32_t *>(const_cast<uchar *>(image.constBits())),
                     image.width(),image.height(),int(image.bytesPerLine()/4)};
        (void)kg_client_present(&client_,s,{rect.x(),rect.y(),rect.width(),rect.height()});
    }
    void presentGL(const unsigned char *rgba,int width,int height,int stride) {
        if(!connected() || !rgba || width<1 || height<1)return;
        QImage image(width,height,QImage::Format_RGB32);
        if(image.isNull())return;
        for(int y=0;y<height;y++) {
            auto *out=reinterpret_cast<QRgb *>(image.scanLine(y));
            const auto *in=rgba+size_t(height-1-y)*stride*4;
            for(int x=0;x<width;x++,in+=4)out[x]=qRgb(in[0],in[1],in[2]);
        }
        present(image,image.rect());
    }
};

#ifdef KILONS_QPA_OPENGL
class KilonsOffscreenSurface final : public QPlatformOffscreenSurface {
public:
    explicit KilonsOffscreenSurface(QOffscreenSurface *surface) : QPlatformOffscreenSurface(surface) {}
    bool isValid() const override { return true; }
    QSurfaceFormat format() const override {
        QSurfaceFormat f=offscreenSurface()->requestedFormat();
        f.setRenderableType(QSurfaceFormat::OpenGLES);
        f.setVersion(2,0);
        return f;
    }
};

/* One offscreen virgl context per process. The driver owns the GPU session.
   Window sizes are limited by the backing target. */
class KilonsOpenGLContext final : public QPlatformOpenGLContext {
    QSurfaceFormat format_;
    void *gpu_=nullptr;
    QByteArray pixels_;
    int width_=0,height_=0;
public:
    static constexpr int extent=1024;
    explicit KilonsOpenGLContext(QOpenGLContext *context);
    ~KilonsOpenGLContext() override;
    QSurfaceFormat format() const override { return format_; }
    bool isValid() const override { return gpu_!=nullptr; }
    bool makeCurrent(QPlatformSurface *surface) override;
    void doneCurrent() override;
    void swapBuffers(QPlatformSurface *surface) override;
    QFunctionPointer getProcAddress(const char *name) override;
};
#endif

class KilonsBackingStore final : public QPlatformBackingStore {
    QImage image_;
public:
    explicit KilonsBackingStore(QWindow *w) : QPlatformBackingStore(w) {}
    QPaintDevice *paintDevice() override { return &image_; }
    QImage toImage() const override { return image_; }
    void resize(const QSize &size,const QRegion &staticContents) override {
        if(size==image_.size())return;
        QImage next(size,QImage::Format_RGB32);
        if(!next.isNull()) {
            next.fill(Qt::black);
            for(const QRect &r:staticContents) {
                QRect a=r.intersected(image_.rect()).intersected(next.rect());
                for(int y=a.top();y<=a.bottom();y++)
                    if(a.width()>0)std::memcpy(next.scanLine(y)+a.x()*4,image_.constScanLine(y)+a.x()*4,size_t(a.width())*4);
            }
        }
        image_=std::move(next);
    }
    void flush(QWindow *w,const QRegion &region,const QPoint &offset) override {
        if(!w || !w->handle())return;
        auto *platform=static_cast<KilonsWindow *>(w->handle());
        if(!platform)return;
        for(const QRect &r:region)platform->present(image_,r.translated(offset).intersected(image_.rect()));
    }
};

class KilonsIntegration final : public QPlatformIntegration {
    KilonsScreen *screen_;
    bool screenAdded_=false;
    mutable KilonsFonts fonts_;
    mutable KilonsClipboard clipboard_;
public:
    explicit KilonsIntegration(QSize size) : screen_(new KilonsScreen(size)) { clipboardBackend=&clipboard_; }
    void initialize() override {
        QPlatformIntegration::initialize();
        QWindowSystemInterface::handleScreenAdded(screen_);
        screenAdded_=true;
    }
    ~KilonsIntegration() override {
        clipboardBackend=nullptr;
        if(screenAdded_)QWindowSystemInterface::handleScreenRemoved(screen_);
        else delete screen_;
    }
    bool hasCapability(Capability cap) const override {
        if(cap==MultipleWindows || cap==NonFullScreenWindows || cap==WindowActivation)return true;
#ifdef KILONS_QPA_OPENGL
        if(cap==OpenGL)return true;
#endif
        return QPlatformIntegration::hasCapability(cap);
    }
    QPlatformWindow *createPlatformWindow(QWindow *w) const override { return new KilonsWindow(w); }
    QPlatformBackingStore *createPlatformBackingStore(QWindow *w) const override {
        return new KilonsBackingStore(w);
    }
    QPlatformFontDatabase *fontDatabase() const override { return &fonts_; }
    QPlatformClipboard *clipboard() const override { return &clipboard_; }
    QAbstractEventDispatcher *createEventDispatcher() const override { return createUnixEventDispatcher(); }
#ifdef KILONS_QPA_OPENGL
    QPlatformOffscreenSurface *createPlatformOffscreenSurface(QOffscreenSurface *surface) const override {
        return new KilonsOffscreenSurface(surface);
    }
    QPlatformOpenGLContext *createPlatformOpenGLContext(QOpenGLContext *context) const override {
        if(context->shareContext())return nullptr;
        return new KilonsOpenGLContext(context);
    }
#endif
};

#ifdef KILONS_QPA_OPENGL
KilonsOpenGLContext::KilonsOpenGLContext(QOpenGLContext *context)
    : format_(context->format()) {
    format_.setRenderableType(QSurfaceFormat::OpenGLES);
    format_.setVersion(2,0);
    format_.setDepthBufferSize(24);
    format_.setStencilBufferSize(8);
    format_.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    gpu_=kilons_qgl_create(1,1);
    if(gpu_){width_=1;height_=1;}
}
KilonsOpenGLContext::~KilonsOpenGLContext() {
    if(gpu_)kilons_qgl_destroy(gpu_);
}
bool KilonsOpenGLContext::makeCurrent(QPlatformSurface *surface) {
    if(!gpu_ || !surface)return false;
    const QSize size=surface->surface()->size();
    const int w=size.width(),h=size.height();
    if(w<1 || h<1 || w>extent || h>extent || w>262144/h)return false;
    if((w!=width_ || h!=height_) && !kilons_qgl_resize(gpu_,w,h))return false;
    bool resized=w!=width_ || h!=height_;
    width_=w;height_=h;
    kilons_qgl_current(gpu_);
    if(resized)kilons_qgl_viewport(w,h);
    return true;
}
void KilonsOpenGLContext::doneCurrent() {
    kilons_qgl_current(nullptr);
}
void KilonsOpenGLContext::swapBuffers(QPlatformSurface *surface) {
    if(!gpu_ || !surface || surface->surface()->surfaceClass()!=QSurface::Window)return;
    auto *window=static_cast<QWindow *>(surface->surface());
    QSize size=window->size();
    if(!window->handle() || size.width()<1 || size.height()<1 ||
       size.width()>extent || size.height()>extent)return;
    if(size.width()!=width_ || size.height()!=height_)return;
    pixels_.resize(width_*height_*4);
    kilons_qgl_current(gpu_);
    if(!kilons_qgl_read(gpu_,width_,height_,pixels_.data()))return;
    static_cast<KilonsWindow *>(window->handle())->presentGL(
        reinterpret_cast<const unsigned char *>(pixels_.constData()),width_,height_,width_);
}
QFunctionPointer KilonsOpenGLContext::getProcAddress(const char *name) {
    return reinterpret_cast<QFunctionPointer>(kilons_qgl_proc(name));
}
#endif

class KilonsPlugin final : public QPlatformIntegrationPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "kilons.json")
public:
    QPlatformIntegration *create(const QString &key,const QStringList &) override {
        if(key.compare(QStringLiteral("kilons"),Qt::CaseInsensitive)!=0)return nullptr;
        int w=0,h=0;
        if(kg_client_screen(&w,&h)<0)return nullptr;
        return new KilonsIntegration(QSize(w,h));
    }
};
#include "kilons_qpa.moc"
