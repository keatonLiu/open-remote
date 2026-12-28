#include "privacy_screen.h"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

namespace openremote {

struct PrivacyScreenController::Impl {
    NSMutableArray<NSWindow*>* windows = nil;

    void DestroyWindows() {
        if (!windows) return;
        NSArray<NSWindow*>* toClose = [windows copy];
        [windows removeAllObjects];
        dispatch_block_t block = ^{
            for (NSWindow* w in toClose) {
                [w orderOut:nil];
                [w close];
            }
        };
        if ([NSThread isMainThread]) block();
        else dispatch_sync(dispatch_get_main_queue(), block);
    }

    bool CreateWindows() {
        DestroyWindows();
        if (!windows) windows = [[NSMutableArray alloc] init];

        dispatch_block_t block = ^{
            for (NSScreen* screen in [NSScreen screens]) {
                NSWindow* w = [[NSWindow alloc] initWithContentRect:screen.frame
                                                          styleMask:NSWindowStyleMaskBorderless
                                                            backing:NSBackingStoreBuffered
                                                              defer:NO];
                [w setTitle:@"OpenRemotePrivacyOverlay"];
                [w setBackgroundColor:[NSColor colorWithRed:0.02 green:0.03 blue:0.05 alpha:1.0]];
                [w setOpaque:YES];
                [w setHasShadow:NO];
                [w setIgnoresMouseEvents:YES];
                [w setSharingType:NSWindowSharingNone];
                [w setLevel:NSScreenSaverWindowLevel];
                [w setCollectionBehavior:NSWindowCollectionBehaviorCanJoinAllSpaces |
                                         NSWindowCollectionBehaviorStationary |
                                         NSWindowCollectionBehaviorFullScreenAuxiliary];

                NSTextField* label = [NSTextField labelWithString:@"OpenRemote 隐私屏保护已开启\n物理屏幕已隐藏，远程控制不受影响"];
                label.textColor = [NSColor colorWithRed:0.42 green:0.52 blue:0.64 alpha:1.0];
                label.font = [NSFont systemFontOfSize:22 weight:NSFontWeightSemibold];
                label.alignment = NSTextAlignmentCenter;
                label.frame = NSMakeRect(0, screen.frame.size.height * 0.45, screen.frame.size.width, 80);
                [w.contentView addSubview:label];

                [w orderFrontRegardless];
                [windows addObject:w];
            }
        };
        if ([NSThread isMainThread]) block();
        else dispatch_sync(dispatch_get_main_queue(), block);
        return [windows count] > 0;
    }
};

PrivacyScreenController::PrivacyScreenController() : impl_(new Impl()) {}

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
