#include "power_manager.h"
#include "logger.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <IOKit/pwr_mgt/IOPMLib.h>

#include <dlfcn.h>

#include <atomic>
#include <memory>
#include <mutex>

namespace openremote {

struct PowerManager::Impl {
    std::mutex mtx;
    IOPMAssertionID sys_sleep_id = kIOPMNullAssertionID;
    IOPMAssertionID disp_sleep_id = kIOPMNullAssertionID;
    IOPMAssertionID user_active_id = kIOPMNullAssertionID;
    id<NSObject> app_nap_token = nil;
    id wake_obs = nil;
    id screen_wake_obs = nil;
    std::function<void()> on_wake_cb;

    void ApplySystemSleepLocked(bool enable) {
        if (enable) {
            if (sys_sleep_id == kIOPMNullAssertionID) {
                IOReturn r = IOPMAssertionCreateWithName(
                    kIOPMAssertionTypePreventUserIdleSystemSleep,
                    kIOPMAssertionLevelOn,
                    CFSTR("OpenRemote Keep Online While Allowing Display Sleep"),
                    &sys_sleep_id);
                Logf("Power", "macOS PreventUserIdleSystemSleep enable err=%d id=%u",
                     static_cast<int>(r), static_cast<unsigned>(sys_sleep_id));
            }
            if (!app_nap_token) {
                // Disable macOS App Nap so background Qt heartbeat timers & TCP sockets never freeze!
                NSActivityOptions opts = NSActivityIdleSystemSleepDisabled |
                                         NSActivityAutomaticTerminationDisabled |
                                         NSActivitySuddenTerminationDisabled;
                app_nap_token = [[NSProcessInfo processInfo]
                    beginActivityWithOptions:opts
                                      reason:@"OpenRemote remote-control background connectivity"];
                Logf("Power", "macOS App Nap disabled");
            }
        } else {
            if (sys_sleep_id != kIOPMNullAssertionID) {
                IOPMAssertionRelease(sys_sleep_id);
                sys_sleep_id = kIOPMNullAssertionID;
                Logf("Power", "macOS PreventUserIdleSystemSleep released");
            }
            if (app_nap_token) {
                [[NSProcessInfo processInfo] endActivity:app_nap_token];
                app_nap_token = nil;
            }
        }
    }

    void ApplyDisplayAwakeLocked(bool enable) {
        if (enable) {
            if (disp_sleep_id == kIOPMNullAssertionID) {
                IOReturn r = IOPMAssertionCreateWithName(
                    kIOPMAssertionTypePreventUserIdleDisplaySleep,
                    kIOPMAssertionLevelOn,
                    CFSTR("OpenRemote Active Remote Desktop Session"),
                    &disp_sleep_id);
                Logf("Power", "macOS PreventUserIdleDisplaySleep enable err=%d id=%u",
                     static_cast<int>(r), static_cast<unsigned>(disp_sleep_id));
            }
        } else {
            if (disp_sleep_id != kIOPMNullAssertionID) {
                IOPMAssertionRelease(disp_sleep_id);
                disp_sleep_id = kIOPMNullAssertionID;
                Logf("Power", "macOS PreventUserIdleDisplaySleep released");
            }
            if (user_active_id != kIOPMNullAssertionID) {
                IOPMAssertionRelease(user_active_id);
                user_active_id = kIOPMNullAssertionID;
            }
        }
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
    impl_->ApplySystemSleepLocked(enable);
}

void PowerManager::SetKeepDisplayAwake(bool enable) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->ApplyDisplayAwakeLocked(enable);
}

void PowerManager::WakeDisplay() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lk(impl_->mtx);
    // Keep the assertion until the session ends (releasing it at once can cancel a wake that is still in
    // progress); passing the same id again renews it.
    IOReturn r = IOPMAssertionDeclareUserActivity(
        CFSTR("OpenRemote Incoming Remote Control Wake"),
        kIOPMUserActiveLocal,
        &impl_->user_active_id);
    Logf("Power", "macOS IOPMAssertionDeclareUserActivity wake err=%d id=%u",
         static_cast<int>(r), static_cast<unsigned>(impl_->user_active_id));
}

void PowerManager::StartWakeObserver(std::function<void()> on_wake) {
    if (!impl_) return;
    StopWakeObserver();
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->on_wake_cb = std::move(on_wake);
    Impl* self = impl_;
    NSNotificationCenter* nc = [[NSWorkspace sharedWorkspace] notificationCenter];
    impl_->wake_obs = [nc addObserverForName:NSWorkspaceDidWakeNotification
                                      object:nil
                                       queue:[NSOperationQueue mainQueue]
                                  usingBlock:^(NSNotification*) {
        Logf("Power", "macOS NSWorkspaceDidWakeNotification received");
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> cb_lk(self->mtx);
            cb = self->on_wake_cb;
        }
        if (cb) cb();
    }];
    impl_->screen_wake_obs = [nc addObserverForName:NSWorkspaceScreensDidWakeNotification
                                             object:nil
                                              queue:[NSOperationQueue mainQueue]
                                         usingBlock:^(NSNotification*) {
        Logf("Power", "macOS NSWorkspaceScreensDidWakeNotification received");
        std::function<void()> cb;
        {
            std::lock_guard<std::mutex> cb_lk(self->mtx);
            cb = self->on_wake_cb;
        }
        if (cb) cb();
    }];
}

void PowerManager::StopWakeObserver() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lk(impl_->mtx);
    NSNotificationCenter* nc = [[NSWorkspace sharedWorkspace] notificationCenter];
    if (impl_->wake_obs) {
        [nc removeObserver:impl_->wake_obs];
        impl_->wake_obs = nil;
    }
    if (impl_->screen_wake_obs) {
        [nc removeObserver:impl_->screen_wake_obs];
        impl_->screen_wake_obs = nil;
    }
    impl_->on_wake_cb = nullptr;
}

bool PowerManager::LockScreen() {
    // There is no public call for this; it is the one behind the Apple menu's "Lock Screen"
    using LockFn = int (*)();
    static LockFn lock = [] {
        void* lib = dlopen("/System/Library/PrivateFrameworks/login.framework/Versions/Current/login", RTLD_LAZY);
        return lib ? reinterpret_cast<LockFn>(dlsym(lib, "SACLockScreenImmediate")) : nullptr;
    }();
    if (!lock) {
        Logf("Power", "Lock screen: not available");
        return false;
    }
    // It asks another process, and the session has to end in any case
    auto result = std::make_shared<std::atomic<int>>(-1);
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        result->store(lock());
        dispatch_semaphore_signal(done);
    });
    const bool answered = dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)) == 0;
    Logf("Power", "Lock screen: %s (%d)", !answered ? "no answer yet" : result->load() == 0 ? "ok" : "failed", result->load());
    return !answered || result->load() == 0;
}

} // namespace openremote
