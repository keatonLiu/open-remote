#pragma once

#include <functional>

namespace openremote {

// Cross-platform sleep prevention, display-wake, App Nap suppression, and OS wake observer:
// - SetPreventSystemSleep(true): keeps CPU + network online so the host stays connectable while
//   still allowing the display to turn off / sleep normally.
// - WakeDisplay(): instantly wakes a sleeping/powered-off display when an incoming remote call arrives.
// - SetKeepDisplayAwake(true): keeps the display awake for the duration of an active remote session.
// - StartWakeObserver(cb): fires immediately when the OS resumes from manual sleep / lid-close
//   so signaling TCP & STUN NAT mappings reconnect without waiting for TCP timeouts.
class PowerManager {
public:
    PowerManager();
    ~PowerManager();

    PowerManager(const PowerManager&) = delete;
    PowerManager& operator=(const PowerManager&) = delete;

    void SetPreventSystemSleep(bool enable);
    void SetKeepDisplayAwake(bool enable);
    void WakeDisplay();
    // Locks the user session, as Win+L or Ctrl+Cmd+Q would
    static bool LockScreen();
    void StartWakeObserver(std::function<void()> on_wake);
    void StopWakeObserver();

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace openremote
