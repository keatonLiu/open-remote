#include "mac_permissions.h"

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

namespace openremote {

bool HasMacScreenRecordingPermission() {
    return CGPreflightScreenCaptureAccess();
}

bool HasMacAccessibilityPermission() {
    return AXIsProcessTrusted();
}

void RequestMacScreenRecordingPermission() {
    CGRequestScreenCaptureAccess();
    NSURL* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"];
    if (url) {
        [[NSWorkspace sharedWorkspace] openURL:url];
    }
}

void RequestMacAccessibilityPermission() {
    NSDictionary* opts = @{(__bridge id)kAXTrustedCheckOptionPrompt: @YES};
    AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)opts);
    NSURL* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"];
    if (url) {
        [[NSWorkspace sharedWorkspace] openURL:url];
    }
}

void ResetMacStaleTccPermissions() {
    // Clears stale ad-hoc CDHash TCC entries after reinstalling a newly built OpenRemote.app
    NSTask* t1 = [[NSTask alloc] init];
    t1.executableURL = [NSURL fileURLWithPath:@"/usr/bin/tccutil"];
    t1.arguments = @[@"reset", @"ScreenCapture", @"com.openremote.client"];
    @try { [t1 launchAndReturnError:nil]; [t1 waitUntilExit]; } @catch (NSException*) {}

    NSTask* t2 = [[NSTask alloc] init];
    t2.executableURL = [NSURL fileURLWithPath:@"/usr/bin/tccutil"];
    t2.arguments = @[@"reset", @"Accessibility", @"com.openremote.client"];
    @try { [t2 launchAndReturnError:nil]; [t2 waitUntilExit]; } @catch (NSException*) {}
}

long MacClipboardChangeCount() {
    @autoreleasepool {
        return static_cast<long>([NSPasteboard generalPasteboard].changeCount);
    }
}

} // namespace openremote
