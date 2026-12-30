#pragma once

#include <QElapsedTimer>
#include <QString>
#include <QTimer>
#include <functional>

namespace openremote {

// Sent along with the disconnect when the host restarts for an update. Viewers that do not know it show it as it is.
inline QString UpdateRestartReason() {
    return QStringLiteral("被控端正在更新并重启，请稍后重新连接");
}

// Keeps asking for a new session until the updated host is back online. GUI thread only.
class UpdateReconnector {
public:
    struct Timing {
        int first_ms = 2000;
        int retry_ms = 3000;
        int answer_ms = 10000;  // no answer from the signaling server
        int limit_ms = 180000;
    };

    std::function<bool()> request;               // asks for a session; false if that is impossible right now
    std::function<void(const QString&)> gave_up; // empty text: the host did not come back in time
    Timing timing;

    UpdateReconnector() {
        timer_.setSingleShot(true);
        QObject::connect(&timer_, &QTimer::timeout, [this]() { Tick(); });
    }

    bool Active() const { return active_; }

    void Begin(bool at_once = false) {
        if (active_) return;
        active_ = true;
        clock_.start();
        timer_.start(at_once ? 0 : timing.first_ms);
    }

    void Cancel() {
        active_ = false;
        timer_.stop();
    }

    void OnAnswer(bool ok, const QString& error) {
        if (!active_) return;
        if (ok) {
            Cancel();
        } else if (error.contains(QStringLiteral("次数过多"))) {
            GiveUp(error); // too many wrong passwords from here lately
        } else if (error.contains(QStringLiteral("密码")) || error.contains(QStringLiteral("password"), Qt::CaseInsensitive)) {
            GiveUp(QStringLiteral("远端的访问密码已更改，请重新输入密码连接")); // asking again cannot help
        } else {
            timer_.start(timing.retry_ms); // still offline
        }
    }

private:
    void Tick() {
        if (!active_) return;
        if (clock_.elapsed() >= timing.limit_ms) {
            GiveUp(QString());
            return;
        }
        timer_.start(request && request() ? timing.answer_ms : timing.retry_ms);
    }

    void GiveUp(const QString& why) {
        Cancel();
        if (gave_up) gave_up(why);
    }

    QTimer timer_;
    QElapsedTimer clock_;
    bool active_ = false;
};

} // namespace openremote
