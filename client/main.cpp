#include <QApplication>
#include <QCommandLineParser>
#include <QEvent>
#include <QLocalServer>
#include <QDir>
#include <QLocalSocket>
#include <QTimer>

#include <csignal>

#include "logger.h"
#include "main_window.h"
#include "self_heal.h"
#include "theme.h"

namespace {

class AppLifecycleFilter : public QObject {
public:
    explicit AppLifecycleFilter(openremote::MainWindow* win, QObject* parent = nullptr)
        : QObject(parent), win_(win) {}

protected:
    bool eventFilter(QObject* obj, QEvent* ev) override {
        if (win_) {
            if (ev->type() == QEvent::Quit) {
                win_->PrepareQuit();
            }
#ifdef __APPLE__
            else if (ev->type() == QEvent::ApplicationActivate && !win_->isVisible()) {
                win_->ShowAndActivate();
            }
#endif
        }
        return QObject::eventFilter(obj, ev);
    }

private:
    openremote::MainWindow* win_ = nullptr;
};

} // namespace

int main(int argc, char* argv[]) {
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN); // or a mapped port's program that closes its connection ends this one
#endif
    QApplication app(argc, argv);
    app.setApplicationName("OpenRemote");
    app.setOrganizationName("OpenRemote");
    app.setQuitOnLastWindowClosed(false); // Stay alive in tray / menu bar when main window closes!
    app.setStyle(new openremote::OpenRemoteStyle());
    openremote::ApplyLightAppearance(app);
    app.setWindowIcon(openremote::CreateAppIcon());
    app.setStyleSheet(openremote::GetOpenRemoteLightStyleSheet());

    QCommandLineParser parser;
    parser.setApplicationDescription("OpenRemote - Low-Latency P2P Remote Desktop (Qt 6)");
    parser.addHelpOption();
    QCommandLineOption profileOpt(QStringList() << "p" << "profile",
                                  "Profile name for running multiple instances on one PC (e.g. host / viewer).",
                                  "name", "default");
    QCommandLineOption bgOpt(QStringList() << "b" << "background",
                             "Start silently minimized to the system tray / menu bar.");
    parser.addOption(profileOpt);
    parser.addOption(bgOpt);
    parser.process(app);

    QString profile = parser.value(profileOpt);
    bool start_background = parser.isSet(bgOpt);

    // Single-instance check per profile: if already running in background, wake its window and exit!
    QString ipc_name = QStringLiteral("OpenRemote_IPC_%1").arg(profile);
    {
        QLocalSocket probe;
        probe.connectToServer(ipc_name);
        if (probe.waitForConnected(220)) {
            if (!start_background) {
                probe.write("SHOW\n");
                probe.flush();
                probe.waitForBytesWritten(200);
            }
            probe.disconnectFromServer();
            return 0;
        }
    }

    openremote::InitLogger(profile.toStdString());
    openremote::Logf("App", "Started OpenRemote profile=%s background=%d log=%s",
                     profile.toUtf8().constData(), start_background ? 1 : 0,
                     openremote::GetLogFilePath().c_str());

    openremote::MainWindow win(profile);

    AppLifecycleFilter lifecycle_filter(&win);
    app.installEventFilter(&lifecycle_filter);

    QLocalServer ipc_server;
    QLocalServer::removeServer(ipc_name);
    if (ipc_server.listen(ipc_name)) {
        QObject::connect(&ipc_server, &QLocalServer::newConnection, &win, [&ipc_server, &win]() {
            while (QLocalSocket* client = ipc_server.nextPendingConnection()) {
                QObject::connect(client, &QLocalSocket::readyRead, &win, [client, &win]() {
                    QByteArray data = client->readAll();
                    if (data.contains("SHOW")) {
                        win.ShowAndActivate();
                    }
                    if (data.contains("UPDATE")) { // from the installer, which waits for the end of this process
                        client->write("OK\n");
                        client->waitForBytesWritten(200);
                        QTimer::singleShot(0, &win, &openremote::MainWindow::QuitForUpdate);
                        return; // the connection ends with this process
                    }
                    client->disconnectFromServer();
                    client->deleteLater();
                });
                QObject::connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
            }
        });
    }

    if (!start_background) {
        win.show();
    }

    if (profile == "default") { // others are for development
        openremote::self_heal::Options heal;
#ifdef __APPLE__
        // Six seconds: if the system's login item starts it again as well, that one is up by then and this one gives way
        QString bundle = QDir(QCoreApplication::applicationDirPath() + "/../..").canonicalPath();
        const QString open = QStringLiteral("sleep 6; exec /usr/bin/open -n '%1'").arg(bundle.replace("'", "'\\''"));
        heal.command = (open + " --args --background").toStdString();
        heal.command_visible = open.toStdString();
#elif defined(_WIN32)
        const QString start = QStringLiteral("ping -n 4 127.0.0.1 >nul & start \"\" \"%1\"").arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()));
        heal.command = (start + " --background").toStdString();
        heal.command_visible = start.toStdString();
#endif
        openremote::self_heal::Start(heal);
        auto* beat = new QTimer(&win);
        QObject::connect(beat, &QTimer::timeout, &win, [&win]() { openremote::self_heal::Beat(win.isVisible()); });
        beat->start(1000);
    }
    const int result = app.exec();
    openremote::Logf("App", "Ended OpenRemote profile=%s", profile.toUtf8().constData());
    return result;
}
