#include "privacy_screen.h"
#include "logger.h"

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

namespace openremote {

struct PrivacyScreenController::Impl {
    NSMutableArray<NSWindow*>* windows = nil;
    id screen_observer = nil;
    id hotkey_monitor = nil;
    PrivacyScreenController* owner = nullptr;

    void RemoveObserversLocked() {
        if (screen_observer) {
            [[NSNotificationCenter defaultCenter] removeObserver:screen_observer];
            screen_observer = nil;
        }
        if (hotkey_monitor) {
            [NSEvent removeMonitor:hotkey_monitor];
            hotkey_monitor = nil;
        }
    }

    void RebuildWindowsOnMain() {
        if (!windows) windows = [[NSMutableArray alloc] init];
        for (NSWindow* w in windows) {
            [w orderOut:nil];
            [w close];
        }
        [windows removeAllObjects];

        NSInteger shieldLevel = static_cast<NSInteger>(CGShieldingWindowLevel());
        for (NSScreen* screen in [NSScreen screens]) {
            NSWindow* w = [[NSWindow alloc] initWithContentRect:screen.frame
                                                      styleMask:NSWindowStyleMaskBorderless
                                                        backing:NSBackingStoreBuffered
                                                          defer:NO];
            w.releasedWhenClosed = NO; // or closing it releases it once more than ARC expects, which crashes
            [w setTitle:@"OpenRemotePrivacyOverlay"];
            [w setBackgroundColor:[NSColor colorWithRed:0.02 green:0.03 blue:0.05 alpha:1.0]];
            [w setOpaque:YES];
            [w setHasShadow:NO];
            [w setIgnoresMouseEvents:YES];
            [w setSharingType:NSWindowSharingNone];
            [w setLevel:shieldLevel];
            [w setCollectionBehavior:NSWindowCollectionBehaviorCanJoinAllSpaces |
                                     NSWindowCollectionBehaviorStationary |
                                     NSWindowCollectionBehaviorFullScreenAuxiliary];

            NSTextField* label = [NSTextField labelWithString:
                @"OpenRemote 隐私屏保护已开启\n物理屏幕已隐藏，远程控制不受影响\n本地紧急退出快捷键：Ctrl + Option + Cmd + P"];
            label.textColor = [NSColor colorWithRed:0.48 green:0.58 blue:0.70 alpha:1.0];
            label.font = [NSFont systemFontOfSize:20 weight:NSFontWeightSemibold];
            label.alignment = NSTextAlignmentCenter;
            label.frame = NSMakeRect(0, screen.frame.size.height * 0.42, screen.frame.size.width, 110);
            [w.contentView addSubview:label];

            [w orderFrontRegardless];
            [windows addObject:w];
        }
        Logf("Privacy", "Created %lu macOS privacy overlay window(s)", static_cast<unsigned long>(windows.count));
    }

    void DestroyWindows() {
        dispatch_block_t block = ^{
            RemoveObserversLocked();
            if (!windows) return;
            NSArray<NSWindow*>* toClose = [windows copy];
            [windows removeAllObjects];
            for (NSWindow* w in toClose) {
                [w orderOut:nil];
                [w close];
            }
            Logf("Privacy", "Destroyed macOS privacy overlay windows");
        };
        if ([NSThread isMainThread]) block();
        else dispatch_async(dispatch_get_main_queue(), block); // nobody needs to wait for it
    }

    bool CreateWindows() {
        __block bool ok = false;
        dispatch_block_t block = ^{
            RemoveObserversLocked();
            RebuildWindowsOnMain();
            ok = (windows && windows.count > 0);

            // Watch screen parameter changes (resolution/hot-plug) and rebuild overlays cleanly
            Impl* selfPtr = this;
            screen_observer = [[NSNotificationCenter defaultCenter]
                addObserverForName:NSApplicationDidChangeScreenParametersNotification
                            object:nil
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification*) {
                            if (selfPtr->owner && selfPtr->owner->IsEnabled()) {
                                Logf("Privacy", "Screen parameters changed; rebuilding privacy overlays");
                                selfPtr->RebuildWindowsOnMain();
                            }
                        }];

            // Emergency local hotkey Ctrl+Option+Cmd+P so physical Mac owner can always exit blackout
            hotkey_monitor = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                                    handler:^(NSEvent* ev) {
                NSEventModifierFlags mods = ev.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
                const NSEventModifierFlags want = NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagCommand;
                if ((mods & want) == want && [[ev.charactersIgnoringModifiers lowercaseString] isEqualToString:@"p"]) {
                    if (selfPtr->owner && selfPtr->owner->IsEnabled()) {
                        Logf("Privacy", "Emergency local hotkey Ctrl+Option+Cmd+P pressed; disabling privacy screen");
                        selfPtr->owner->SetEnabled(false);
                    }
                }
            }];
        };
        if ([NSThread isMainThread]) block();
        else dispatch_sync(dispatch_get_main_queue(), block);
        return ok;
    }
};

PrivacyScreenController::PrivacyScreenController() : impl_(new Impl()) {
    impl_->owner = this;
}

PrivacyScreenController::~PrivacyScreenController() {
    SetEnabled(false);
    delete impl_;
}

bool PrivacyScreenController::SetEnabled(bool enable) {
    if (enable == enabled_.load()) return true;
    if (enable) {
        bool ok = impl_->CreateWindows();
        enabled_.store(ok);
        return ok;
    } else {
        impl_->DestroyWindows();
        enabled_.store(false);
        return true;
    }
}

} // namespace openremote
