#include <QApplication>
#include <QCommandLineParser>

#include "main_window.h"
#include "theme.h"

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("OpenRemote");
    app.setOrganizationName("OpenRemote");
    app.setStyle(new openremote::OpenRemoteStyle());
    app.setWindowIcon(openremote::CreateAppIcon());
    app.setStyleSheet(openremote::GetOpenRemoteLightStyleSheet());

    QCommandLineParser parser;
    parser.setApplicationDescription("OpenRemote - Low-Latency P2P Remote Desktop (Qt 6)");
    parser.addHelpOption();
    QCommandLineOption profileOpt(QStringList() << "p" << "profile",
                                  "Profile name for running multiple instances on one PC (e.g. host / viewer).",
                                  "name", "default");
    parser.addOption(profileOpt);
    parser.process(app);

    openremote::MainWindow win(parser.value(profileOpt));
    win.show();
    return app.exec();
}
