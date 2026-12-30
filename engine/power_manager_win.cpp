#include "power_manager.h"
#include "logger.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <powrprof.h>

#include <mutex>

#pragma comment(lib, "powrprof.lib")

namespace openremote {

struct PowerManager::Impl {
    std::mutex mtx;
    bool prevent_sys = false;
    bool keep_disp = false;
    HPOWERNOTIFY notify_handle = nullptr;
    std::function<void()> on_wake_cb;

    void ApplyExecutionStateLocked() {
        EXECUTION_STATE st = ES_CONTINUOUS;
        if (prevent_sys || keep_disp) st |= ES_SYSTEM_REQUIRED;
        if (keep_disp) st |= ES_DISPLAY_REQUIRED;
        SetThreadExecutionState(st);
        Logf("Power", "Windows SetThreadExecutionState sys=%d disp=%d",
             (prevent_sys || keep_disp) ? 1 : 0, keep_disp ? 1 : 0);
    }

    static ULONG CALLBACK SuspendResumeCallback(PVOID ctx, ULONG type, PVOID /*setting*/) {
        if (type == PBT_APMRESUMEAUTOMATIC || type == PBT_APMRESUMESUSPEND) {
            auto* self = reinterpret_cast<Impl*>(ctx);
            Logf("Power", "Windows PowerSuspendResume wake event type=%lu", static_cast<unsigned long>(type));
            std::function<void()> cb;
            {
                std::lock_guard<std::mutex> lk(self->mtx);
                cb = self->on_wake_cb;
            }
            if (cb) cb();
        }
        return ERROR_SUCCESS;
    }
};

PowerManager::PowerManager() : impl_(new Impl()) {}

PowerManager::~PowerManager() {
    StopWakeObserver();
    SetKeepDisplayAwake(false);
    SetPreventSystemSleep(false);
    delete impl_;
    impl_ = nullptr;
}

void PowerManager::SetPreventSystemSleep(bool enable) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lk(impl_->mtx);
    if (impl_->prevent_sys == enable) return;
    impl_->prevent_sys = enable;
    impl_->ApplyExecutionStateLocked();
}

void PowerManager::SetKeepDisplayAwake(bool enable) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lk(impl_->mtx);
    if (impl_->keep_disp == enable) return;
    impl_->keep_disp = enable;
    impl_->ApplyExecutionStateLocked();
}

void PowerManager::WakeDisplay() {
    SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    // Inject a 0-delta mouse move to wake powered-off monitors so DXGI Desktop Duplication resumes immediately
    INPUT inp{};
    inp.type = INPUT_MOUSE;
    inp.mi.dwFlags = MOUSEEVENTF_MOVE;
    inp.mi.dx = 0;
    inp.mi.dy = 0;
    SendInput(1, &inp, sizeof(INPUT));
    Logf("Power", "Windows WakeDisplay triggered");
}

void PowerManager::StartWakeObserver(std::function<void()> on_wake) {
    if (!impl_) return;
    StopWakeObserver();
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->on_wake_cb = std::move(on_wake);
    DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS params{};
    params.Callback = &Impl::SuspendResumeCallback;
    params.Context = impl_;
    DWORD err = PowerRegisterSuspendResumeNotification(
        DEVICE_NOTIFY_CALLBACK, &params, &impl_->notify_handle);
    Logf("Power", "Windows PowerRegisterSuspendResumeNotification err=%lu", static_cast<unsigned long>(err));
}

void PowerManager::StopWakeObserver() {
    if (!impl_) return;
    HPOWERNOTIFY h = nullptr;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        h = impl_->notify_handle;
        impl_->notify_handle = nullptr;
        impl_->on_wake_cb = nullptr;
    }
    if (h) {
        PowerUnregisterSuspendResumeNotification(h);
    }
}

bool PowerManager::LockScreen() {
    const bool ok = LockWorkStation() != 0;
    Logf("Power", "Lock screen: %s", ok ? "ok" : "failed");
    return ok;
}

} // namespace openremote
