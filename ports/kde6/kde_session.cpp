// KDE Frameworks session settings and application browser for kilons.
// Uses the public KF6 APIs and the Qt platform selected by the caller.
#include <KAboutData>
#include <KActionCollection>
#include <KColorScheme>
#include <KConfigGroup>
#include <KDesktopFile>
#include <KNotification>
#include <KService>
#include <KSharedConfig>
#include <KStandardAction>
#include <KXmlGuiWindow>
#include <QApplication>
#include <QCheckBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QProcess>
#include <QMessageBox>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <QVariantMap>
#include <QWidget>
#include <cstdio>

class SessionWindow final : public KXmlGuiWindow {
    KSharedConfig::Ptr config_;
    QListWidget *list_;
    QLineEdit *filter_;
    QLabel *details_;
    QCheckBox *showHidden_;
    QStringList files_;
    void notifyKde() {
        auto *notification=new KNotification(QStringLiteral("session-message"));
        notification->setComponentName(QStringLiteral("kilons-kde-session"));
        notification->setTitle(QStringLiteral("KDE Frameworks"));
        notification->setText(QStringLiteral("Notification sent through KNotification"));
        notification->setIconName(QStringLiteral("computer"));
        connect(notification,&KNotification::closed,notification,&QObject::deleteLater);
        notification->sendEvent();
    }
    void notify() {
        auto call=QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.Notifications"),
            QStringLiteral("/org/freedesktop/Notifications"),
            QStringLiteral("org.freedesktop.Notifications"),QStringLiteral("Notify"));
        call.setArguments({QStringLiteral("kilons KDE"),QVariant::fromValue(uint(0)),
            QStringLiteral("computer"),QStringLiteral("KDE session"),
            QStringLiteral("Notification sent through QtDBus"),QStringList{},
            QVariantMap{},int(5000)});
        auto *watch=new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call),this);
        connect(watch,&QDBusPendingCallWatcher::finished,this,[this](QDBusPendingCallWatcher *w) {
            QDBusPendingReply<uint> reply=*w;
            if(reply.isError()) {
                details_->setText(reply.error().message());
                std::fprintf(stderr,"KDE_DBUS_NOTIFY_ERROR %s\n",qPrintable(reply.error().message()));
            } else {
                details_->setText(QStringLiteral("Notification delivered"));
                std::printf("KDE_DBUS_NOTIFY_READY id=%u\n",reply.value());
                std::fflush(stdout);
            }
            w->deleteLater();
        });
    }
    QStringList discover() const {
        QStringList result;
        const auto roots=QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
        QSet<QString> seen;
        for(const QString &root:roots) {
            QDir dir(root);
            const auto paths=dir.entryList({QStringLiteral("*.desktop")},QDir::Files,QDir::Name);
            for(const QString &name:paths) {
                if(seen.contains(name))continue;
                seen.insert(name);
                const QString path=dir.filePath(name);
                KDesktopFile file(path);
                const auto group=file.desktopGroup();
                if(group.readEntry("Hidden",false) ||
                   file.readType()!=QStringLiteral("Application"))continue;
                result.append(path);
            }
        }
        return result;
    }
    void populate() {
        list_->clear();
        for(const QString &path:files_) {
            KService service(path);
            if(!service.isValid())continue;
            KDesktopFile file(path);
            if(!showHidden_->isChecked() && file.desktopGroup().readEntry("NoDisplay",false))continue;
            if(!service.name().contains(filter_->text(),Qt::CaseInsensitive))continue;
            auto *item=new QListWidgetItem(service.name(),list_);
            item->setData(Qt::UserRole,path);
        }
    }
public:
    explicit SessionWindow(bool verify) : config_(KSharedConfig::openConfig(
            QStringLiteral("kilons-kde-sessionrc"))) {
        setWindowTitle(QStringLiteral("KDE Session — kilons"));
        auto *body=new QWidget(this);
        auto *layout=new QVBoxLayout(body);
        auto *heading=new QLabel(QStringLiteral("KDE application services"),body);
        layout->addWidget(heading);
        filter_=new QLineEdit(body);filter_->setPlaceholderText(QStringLiteral("Filter applications"));
        layout->addWidget(filter_);
        list_=new QListWidget(body);layout->addWidget(list_,1);
        details_=new QLabel(body);details_->setWordWrap(true);layout->addWidget(details_);
        showHidden_=new QCheckBox(QStringLiteral("Show entries marked NoDisplay"),body);
        showHidden_->setChecked(config_->group("Browser").readEntry("ShowNoDisplay",false));
        layout->addWidget(showHidden_);
        auto *save=new QPushButton(QStringLiteral("Save session settings"),body);
        layout->addWidget(save);
        setCentralWidget(body);
        const KColorScheme colors(QPalette::Normal,KColorScheme::View,config_);
        QPalette palette=list_->palette();
        palette.setBrush(QPalette::Base,colors.background());
        palette.setBrush(QPalette::Text,colors.foreground());
        list_->setPalette(palette);
        files_=discover();populate();
        connect(filter_,&QLineEdit::textChanged,this,[this]{populate();});
        connect(showHidden_,&QCheckBox::toggled,this,[this]{populate();});
        connect(list_,&QListWidget::currentItemChanged,this,[this](QListWidgetItem *item) {
            if(!item){details_->clear();return;}
            KService service(item->data(Qt::UserRole).toString());
            details_->setText(service.exec());
        });
        auto launch=[this](QListWidgetItem *item) {
            if(!item)return;
            const QString launcher=qEnvironmentVariable("KILONS_KSTART",QStringLiteral("/bin/kstart"));
            if(!QProcess::startDetached(launcher,{item->data(Qt::UserRole).toString()}))
                QMessageBox::warning(this,QStringLiteral("KDE Session"),
                                     QStringLiteral("Could not start the application launcher."));
        };
        connect(list_,&QListWidget::itemDoubleClicked,this,launch);
        auto *open=new QPushButton(QStringLiteral("Launch selected application"),body);
        layout->addWidget(open);
        connect(open,&QPushButton::clicked,this,[this,launch]{launch(list_->currentItem());});
        auto *notification=new QPushButton(QStringLiteral("Send notification"),body);
        layout->addWidget(notification);
        connect(notification,&QPushButton::clicked,this,[this]{notify();});
        auto *knotification=new QPushButton(QStringLiteral("Send KDE notification"),body);
        layout->addWidget(knotification);
        connect(knotification,&QPushButton::clicked,this,[this]{notifyKde();});
        connect(save,&QPushButton::clicked,this,[this] {
            auto group=config_->group("Browser");
            group.writeEntry("ShowNoDisplay",showHidden_->isChecked());
            config_->sync();
        });
        auto *refresh=actionCollection()->addAction(QStringLiteral("refresh"));
        refresh->setText(QStringLiteral("Refresh applications"));
        connect(refresh,&QAction::triggered,this,[this]{files_=discover();populate();});
        // An XMLGUI action collection is available to other KDE clients.
        resize(520,400);
        if(verify) {
            notify();
            notifyKde();
            auto group=config_->group("Verification");
            group.writeEntry("Framework","KConfig");
            config_->sync();
            const QString sample=QStandardPaths::locate(QStandardPaths::ApplicationsLocation,
                                                         QStringLiteral("kilons-terminal.desktop"));
            const KService service(sample);
            const auto bus=QDBusConnection::sessionBus();
            std::printf("KDE_SESSION_READY config=%s service=%s color=%s dbus=%d xmlgui=%d count=%lld\n",
                qPrintable(group.readEntry("Framework",QString())),
                qPrintable(service.name()),qPrintable(colors.foreground().color().name()),
                bus.isConnected(),actionCollection()!=nullptr,(long long)list_->count());
            std::fflush(stdout);
        }
    }
};

int main(int argc,char **argv) {
#ifdef KILONS_KDE_TARGET
    if(qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "kilons");
#endif
    QApplication app(argc,argv);
    KAboutData about(QStringLiteral("kilons-kde-session"),QStringLiteral("kilons KDE Session"),
                     QStringLiteral("0.6.13"));
    KAboutData::setApplicationData(about);
    bool verify=app.arguments().contains(QStringLiteral("--verify"));
    SessionWindow window(verify);window.show();
    return app.exec();
}
