// Qt Quick software scene graph on the kilons raster platform.
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTimer>
#include <QVariant>
#include <cstdio>
int main(int argc,char **argv) {
    // This backend works without an EGL or GPU driver.
    QQuickWindow::setSceneGraphBackend(QStringLiteral("software"));
    QGuiApplication app(argc,argv);
    QQmlApplicationEngine engine;
    const QByteArray qml=R"QML(
import QtQuick
Window {
    id: root
    width: 440; height: 280; visible: true
    title: "kilons Qt Quick"
    color: "#203247"
    property int clicks: 0
    Rectangle {
        x: 24; y: 24; width: 64; height: 32
        color: root.clicks ? "#17c964" : "#13579b"
    }
    Text {
        x: 24; y: 76; color: "white"; font.pixelSize: 20
        text: "Clicks: " + root.clicks
    }
    Rectangle {
        x: 24; y: 120; width: 180; height: 48
        color: "#28668b"; radius: 6
        Text { anchors.centerIn: parent; text: "Click"; color: "white" }
        MouseArea { anchors.fill: parent; onClicked: root.clicks++ }
    }
    TextInput {
        x: 24; y: 190; width: 300; height: 32; color: "white"
        text: "Qt Quick"; focus: true
    }
}
)QML";
    engine.loadData(qml,QUrl(QStringLiteral("qrc:/kilons/quick.qml")));
    if(engine.rootObjects().isEmpty())return 1;
    if(app.arguments().contains(QStringLiteral("--verify"))) {
        auto *root=engine.rootObjects().first();
        QTimer::singleShot(300,root,[root] {
            std::printf("QT_QUICK_READY clicks=%d\n",root->property("clicks").toInt());
            std::fflush(stdout);
        });

    }
    return app.exec();
}
