#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <cstdio>
#include <memory>

class ColorMarker final : public QWidget {
    QColor color_{QStringLiteral("#13579b")};
public:
    explicit ColorMarker(QWidget *parent) : QWidget(parent) {
        setFixedSize(40, 24);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }
    void setColor(const QColor &color) {
        color_ = color;
        update();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), color_);
    }
};

class DemoWindow final : public QWidget {
    const bool selfTest_;
    ColorMarker *marker_ = nullptr;
    QLabel *label_;
    QPushButton *button_;
    QLineEdit *text_;
    QPushButton *copy_;
    QPushButton *paste_;
    QSize initialSize_;
    bool clicked_ = false, typed_ = false, copied_ = false;
    bool notified_ = false, pasted_ = false, resized_ = false, passed_ = false;

    void mark(const char *color) {
        if (marker_) marker_->setColor(QColor(QString::fromLatin1(color)));
    }
    void reportReady() {
        initialSize_ = size();
        auto point = [this](QWidget *widget, QPoint p) {
            QPoint mapped = widget->mapTo(this, p);
            return QJsonObject{{QStringLiteral("x"), mapped.x()}, {QStringLiteral("y"), mapped.y()}};
        };
        QJsonObject positions{
            {QStringLiteral("width"), width()},
            {QStringLiteral("height"), height()},
            {QStringLiteral("fontFamilies"), QFontDatabase::families().size()},
            {QStringLiteral("marker"), point(marker_, QPoint(0, 0))},
            {QStringLiteral("button"), point(button_, button_->rect().center())},
            {QStringLiteral("edit"), point(text_, text_->rect().center())},
            {QStringLiteral("copy"), point(copy_, copy_->rect().center())},
            {QStringLiteral("paste"), point(paste_, paste_->rect().center())}
        };
        QPoint editOrigin = text_->mapTo(this, QPoint(0, 0));
        positions.insert(QStringLiteral("editRect"), QJsonObject{
            {QStringLiteral("x"), editOrigin.x()}, {QStringLiteral("y"), editOrigin.y()},
            {QStringLiteral("width"), text_->width()}, {QStringLiteral("height"), text_->height()}
        });
        QByteArray data = QJsonDocument(positions).toJson(QJsonDocument::Compact);
        std::printf("QT_HOST_READY %s\n", data.constData());
        std::fflush(stdout);
    }
public:
    explicit DemoWindow(bool selfTest) : selfTest_(selfTest) {
        setWindowTitle(QStringLiteral("kilons Qt Widgets"));
        auto *layout = new QVBoxLayout(this);
        if (selfTest_) {
            marker_ = new ColorMarker(this);
            layout->addWidget(marker_, 0, Qt::AlignLeft);
        }
        label_ = new QLabel(QStringLiteral("Clicks: 0"), this);
        button_ = new QPushButton(QStringLiteral("Click"), this);
        text_ = new QLineEdit(selfTest_ ? QString() : QStringLiteral("kilons Qt clipboard"), this);
        text_->setObjectName(QStringLiteral("demo-text"));
        if (selfTest_) {
            QPalette palette = text_->palette();
            palette.setColor(QPalette::Base, Qt::white);
            palette.setColor(QPalette::Text, Qt::black);
            text_->setPalette(palette);
        }
        copy_ = new QPushButton(QStringLiteral("Copy text"), this);
        paste_ = new QPushButton(QStringLiteral("Paste text"), this);
        for (QWidget *widget : QList<QWidget *>{label_, button_, text_, copy_, paste_})
            layout->addWidget(widget);

        int clicks = 0;
        connect(button_, &QPushButton::clicked, this, [this, clicks]() mutable {
            label_->setText(QStringLiteral("Clicks: %1").arg(++clicks));
            clicked_ = true;
            mark("#17c964");
        });
        connect(text_, &QLineEdit::textEdited, this, [this](const QString &text) {
            if (clicked_ && text == QStringLiteral("Kilons")) {
                typed_ = true;
                mark("#fa8c16");
            }
        });
        connect(copy_, &QPushButton::clicked, this, [this] {
            QApplication::clipboard()->setText(text_->text());
            if (typed_) {
                copied_ = true;
                mark("#00c2d1");
            }
        });
        if (selfTest_) {
            connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] {
                if (copied_ && QApplication::clipboard()->text() == QStringLiteral("from host ✓")) {
                    notified_ = true;
                    std::puts("QT_HOST_CLIPBOARD_CHANGED");
                    std::fflush(stdout);
                }
            });
        }
        connect(paste_, &QPushButton::clicked, this, [this] {
            QString value = QApplication::clipboard()->text();
            text_->setText(value);
            if (copied_ && value == QStringLiteral("from host ✓")) {
                pasted_ = true;
                mark("#9b4de0");
            }
        });
        resize(360, 300);
        if (selfTest_) QTimer::singleShot(0, this, [this] { reportReady(); });
    }
    bool passed() const { return passed_; }
protected:
    void resizeEvent(QResizeEvent *event) override {
        QWidget::resizeEvent(event);
        if (selfTest_ && pasted_ && event->size() != initialSize_) {
            resized_ = true;
            mark("#e83e8c");
        }
    }
    void closeEvent(QCloseEvent *event) override {
        if (selfTest_) {
            passed_ = QGuiApplication::platformName() == QStringLiteral("kilons")
                && clicked_ && typed_ && copied_ && notified_ && pasted_ && resized_
                && text_->text() == QStringLiteral("from host ✓");
            std::printf("QT_HOST_RESULT %s\n", passed_ ? "PASS" : "FAIL");
            std::fflush(stdout);
        }
        QWidget::closeEvent(event);
    }
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    const bool selfTest = app.arguments().contains(QStringLiteral("--self-test"));
    const bool guestSmoke = app.arguments().contains(QStringLiteral("--guest-smoke"));
    DemoWindow window(selfTest);
    window.show();
    if (guestSmoke) {
        auto *edit = window.findChild<QLineEdit *>(QStringLiteral("demo-text"));
        auto stage = std::make_shared<int>(0);
        QTimer::singleShot(2000, &app, [&app, &window, edit] {
            const bool ok = QGuiApplication::platformName() == QStringLiteral("kilons")
                && window.isVisible() && edit && !QFontDatabase::families().isEmpty();
            std::printf("QT_KILONS_GUEST platform=%s visible=%d fonts=%lld\n",
                        QGuiApplication::platformName().toUtf8().constData(), int(window.isVisible()),
                        static_cast<long long>(QFontDatabase::families().size()));
            if (!ok) {
                std::puts("QT_KILONS_GUEST FAIL"); std::fflush(stdout); app.exit(1); return;
            }
            edit->clear();
            edit->setFocus(Qt::OtherFocusReason);
            std::puts("QT_KILONS_INPUT_READY"); std::fflush(stdout);
        });
        if (edit) {
            QObject::connect(edit, &QLineEdit::textChanged, &app, [&app, stage](const QString &value) {
                if (*stage == 0 && value == QStringLiteral("kilons")) {
                    *stage = 1;
                    std::puts("QT_KILONS_INPUT_TYPED"); std::fflush(stdout);
                } else if (*stage == 1 && value.isEmpty()) {
                    *stage = 2;
                    std::puts("QT_KILONS_INPUT_CLEARED"); std::fflush(stdout);
                } else if (*stage == 2 && value == QStringLiteral("kilons")) {
                    const bool ok = QApplication::clipboard()->text() == value;
                    std::puts(ok ? "QT_KILONS_GUEST PASS" : "QT_KILONS_GUEST FAIL");
                    std::fflush(stdout);
                    QTimer::singleShot(0, &app, [&app, ok] { app.exit(ok ? 0 : 1); });
                }
            });
        }
        QTimer::singleShot(120000, &app, [&app] {
            std::puts("QT_KILONS_GUEST FAIL"); std::fflush(stdout); app.exit(1);
        });
    }
    int status = app.exec();
    return selfTest && !window.passed() ? 1 : status;
}
