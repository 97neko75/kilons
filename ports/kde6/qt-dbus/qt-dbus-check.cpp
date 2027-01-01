// Exercise the target QtDBus client against the native upstream daemon.
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusError>
#include <QThread>
#include <cerrno>
#include <cstdio>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    char path[100], address[120], option[130];
    std::snprintf(path, sizeof path, "/tmp/qt-dbus-%ld", long(getpid()));
    std::snprintf(address, sizeof address, "unix:path=%s", path);
    std::snprintf(option, sizeof option, "--address=%s", address);
    pid_t daemon = fork();
    if (daemon == 0) {
        execl("/bin/dbus-daemon", "dbus-daemon", "--nofork", "--nopidfile",
              "--config-file=/usr/share/kilons/dbus-test.conf", option, nullptr);
        _exit(127);
    }
    if (daemon < 0) { std::perror("fork"); return 1; }
    QCoreApplication app(argc, argv);
    bool passed = false;
    for (int i = 0; i < 500; ++i) {
        auto bus = QDBusConnection::connectToBus(QString::fromLatin1(address),
                                                  QStringLiteral("kilons-check"));
        if (bus.isConnected()) {
            auto call = QDBusMessage::createMethodCall(
                QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                QStringLiteral("org.freedesktop.DBus"), QStringLiteral("GetId"));
            QDBusReply<QString> reply = bus.call(call, QDBus::Block, 5000);
            passed = reply.isValid() && reply.value().size() == 32;
            if (!passed)
                std::fprintf(stderr, "qt-dbus-check: %s\n", qPrintable(reply.error().message()));
            QDBusConnection::disconnectFromBus(QStringLiteral("kilons-check"));
            break;
        }
        QDBusConnection::disconnectFromBus(QStringLiteral("kilons-check"));
        int status;
        if (waitpid(daemon, &status, WNOHANG) == daemon) { daemon = -1; break; }
        QThread::msleep(10);
    }
    if (daemon > 0) {
        kill(daemon, SIGTERM);
        while (waitpid(daemon, nullptr, 0) < 0 && errno == EINTR) {}
    }
    unlink(path);
    std::puts(passed ? "qt-dbus-check: native QtDBus GetId PASS" : "qt-dbus-check: FAIL");
    return passed ? 0 : 1;
}
