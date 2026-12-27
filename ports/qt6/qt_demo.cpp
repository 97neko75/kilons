#include <QApplication>
#include <QWidget>
#include <QVBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>
#include <QClipboard>
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    QWidget window;
    window.setWindowTitle(QStringLiteral("kilons Qt Widgets"));
    auto *layout=new QVBoxLayout(&window);
    auto *label=new QLabel(QStringLiteral("Clicks: 0"),&window);
    auto *button=new QPushButton(QStringLiteral("Click"),&window);
    auto *text=new QLineEdit(QStringLiteral("kilons Qt clipboard"),&window);
    auto *copy=new QPushButton(QStringLiteral("Copy text"),&window);
    auto *paste=new QPushButton(QStringLiteral("Paste text"),&window);
    layout->addWidget(label);layout->addWidget(button);
    layout->addWidget(text);layout->addWidget(copy);layout->addWidget(paste);
    int count=0;
    QObject::connect(button,&QPushButton::clicked,&window,[&]{label->setText(QStringLiteral("Clicks: %1").arg(++count));});
    QObject::connect(copy,&QPushButton::clicked,&window,[text]{QApplication::clipboard()->setText(text->text());});
    QObject::connect(paste,&QPushButton::clicked,&window,[text]{text->setText(QApplication::clipboard()->text());});
    window.resize(360,300);window.show();
    return app.exec();
}
