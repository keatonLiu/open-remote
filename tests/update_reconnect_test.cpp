// The viewer keeps asking until the updated host is back, and stops when that is pointless.
#include <QCoreApplication>
#include <QEventLoop>
#include <cstdio>

#include "update_reconnect.h"

using openremote::UpdateReconnector;

static void Spin(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static bool Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    return ok;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    bool ok = true;
    int asked = 0, failed = 0;
    QString why;
    bool can_ask = true;
    UpdateReconnector r;
    r.timing = {20, 20, 100, 700};
    r.request = [&]() { ++asked; return can_ask; };
    r.gave_up = [&](const QString& w) { ++failed; why = w; };

    r.Begin();
    r.Begin(); // reported twice: over UDP and by the server
    Spin(60);
    ok &= Check(asked == 1, "one request at a time while waiting for the answer");
    r.OnAnswer(false, QStringLiteral("目标设备 1 不在线"));
    Spin(60);
    ok &= Check(asked == 2 && r.Active(), "asks again while the host is offline");
    Spin(150);
    ok &= Check(asked >= 3, "asks again when no answer comes");
    r.OnAnswer(true, QString());
    int before = asked;
    Spin(150);
    ok &= Check(!r.Active() && asked == before && failed == 0, "stops once connected");

    r.Begin();
    Spin(60);
    r.OnAnswer(false, QStringLiteral("Invalid access password"));
    ok &= Check(!r.Active() && failed == 1 && !why.isEmpty(), "stops at once when the password changed");

    r.Begin();
    Spin(60);
    r.OnAnswer(false, QStringLiteral("密码输错次数过多，请 2 分钟后再试"));
    ok &= Check(!r.Active() && failed == 2 && why.contains(QStringLiteral("2 分钟")), "stops and says why after too many wrong passwords");

    can_ask = false; // own connection to the server is down
    r.Begin(true);
    Spin(1000);
    ok &= Check(!r.Active() && failed == 3 && why.isEmpty(), "gives up after the time limit");

    r.Begin();
    r.Cancel();
    before = asked;
    Spin(100);
    ok &= Check(asked == before && failed == 3, "closing the window stops it");
    return ok ? 0 : 1;
}
