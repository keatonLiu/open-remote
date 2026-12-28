#include <QApplication>
#include <QCommandLineParser>

#include "main_window.h"
#include "theme.h"

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("UURemote");
    app.setOrganizationName("UURemote");
    app.setStyleSheet(uuremote::GetUURemoteDarkStyleSheet());

    QCommandLineParser parser;
    parser.setApplicationDescription("UURemote - Low-Latency P2P Remote Desktop (Qt 6)");
    parser.addHelpOption();
    QCommandLineOption profileOpt(QStringList() << "p" << "profile",
                                  "Profile name for running multiple instances on one PC (e.g. host / viewer).",
                                  "name", "default");
    parser.addOption(profileOpt);
    parser.process(app);

    uuremote::MainWindow win(parser.value(profileOpt));
    win.show();
    return app.exec();
}
