#include "mac_virtual_display.h"
#include "logger.h"

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <objc/message.h>

#include <mutex>

namespace openremote {

struct MacVirtualDisplayController::Impl {
    std::mutex mtx;
    id display_obj = nil;
    uint32_t display_id = 0;

    static bool ClassesAvailable() {
        return NSClassFromString(@"CGVirtualDisplay") != Nil &&
               NSClassFromString(@"CGVirtualDisplayDescriptor") != Nil &&
               NSClassFromString(@"CGVirtualDisplaySettings") != Nil &&
               NSClassFromString(@"CGVirtualDisplayMode") != Nil;
    }
};

MacVirtualDisplayController::MacVirtualDisplayController() : impl_(new Impl()) {}

MacVirtualDisplayController::~MacVirtualDisplayController() {
    Destroy();
    delete impl_;
}

bool MacVirtualDisplayController::IsSupported() const {
    return Impl::ClassesAvailable();
}

bool MacVirtualDisplayController::IsActive() const {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    return impl_->display_obj != nil && impl_->display_id != 0;
}

uint32_t MacVirtualDisplayController::DisplayId() const {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    return impl_->display_id;
}

bool MacVirtualDisplayController::Create(uint16_t width, uint16_t height) {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    if (impl_->display_obj != nil && impl_->display_id != 0) {
        return true;
    }
    if (!Impl::ClassesAvailable()) {
        Logf("VirtDisp", "CGVirtualDisplay runtime classes unavailable on this macOS version");
        return false;
    }

    uint32_t w = (width >= 640 && width <= 3840) ? width : 1920;
    uint32_t h = (height >= 480 && height <= 2160) ? height : 1080;

    @autoreleasepool {
        Class clsDesc = NSClassFromString(@"CGVirtualDisplayDescriptor");
        Class clsDisp = NSClassFromString(@"CGVirtualDisplay");
        Class clsSettings = NSClassFromString(@"CGVirtualDisplaySettings");
        Class clsMode = NSClassFromString(@"CGVirtualDisplayMode");

        id desc = [[clsDesc alloc] init];
        if (!desc) return false;

        ((void (*)(id, SEL, NSString*))objc_msgSend)(desc, sel_registerName("setName:"), @"OpenRemote Virtual Display");
        ((void (*)(id, SEL, uint32_t))objc_msgSend)(desc, sel_registerName("setMaxPixelsWide:"), w);
        ((void (*)(id, SEL, uint32_t))objc_msgSend)(desc, sel_registerName("setMaxPixelsHigh:"), h);
        ((void (*)(id, SEL, CGSize))objc_msgSend)(desc, sel_registerName("setSizeInMillimeters:"), CGSizeMake(527.0, 296.0));
        ((void (*)(id, SEL, uint32_t))objc_msgSend)(desc, sel_registerName("setProductID:"), 0x4F52u);
        ((void (*)(id, SEL, uint32_t))objc_msgSend)(desc, sel_registerName("setVendorID:"), 0x1E6Du);
        ((void (*)(id, SEL, uint32_t))objc_msgSend)(desc, sel_registerName("setSerialNum:"), 0x0001u);
        ((void (*)(id, SEL, dispatch_queue_t))objc_msgSend)(
            desc, sel_registerName("setQueue:"), dispatch_get_main_queue());

        id disp = ((id (*)(id, SEL, id))objc_msgSend)([clsDisp alloc], sel_registerName("initWithDescriptor:"), desc);
        if (!disp) {
            Logf("VirtDisp", "CGVirtualDisplay initWithDescriptor failed");
            return false;
        }

        id mode = ((id (*)(id, SEL, uint32_t, uint32_t, double))objc_msgSend)(
            [clsMode alloc], sel_registerName("initWithWidth:height:refreshRate:"), w, h, 60.0);
        id settings = [[clsSettings alloc] init];
        ((void (*)(id, SEL, uint32_t))objc_msgSend)(settings, sel_registerName("setHiDPI:"), 0u);
        ((void (*)(id, SEL, NSArray*))objc_msgSend)(settings, sel_registerName("setModes:"), mode ? @[mode] : @[]);

        BOOL applied = ((BOOL (*)(id, SEL, id))objc_msgSend)(disp, sel_registerName("applySettings:"), settings);
        uint32_t did = ((uint32_t (*)(id, SEL))objc_msgSend)(disp, sel_registerName("displayID"));

        if (!applied || did == 0) {
            Logf("VirtDisp", "CGVirtualDisplay applySettings failed applied=%d id=%u", applied ? 1 : 0, did);
            return false;
        }

        impl_->display_obj = disp;
        impl_->display_id = did;
        Logf("VirtDisp", "Created macOS virtual display id=%u (%ux%u @ 60Hz)", did, w, h);
        return true;
    }
}

void MacVirtualDisplayController::Destroy() {
    std::lock_guard<std::mutex> lk(impl_->mtx);
    if (impl_->display_obj) {
        Logf("VirtDisp", "Destroying macOS virtual display id=%u", impl_->display_id);
        impl_->display_obj = nil;
        impl_->display_id = 0;
    }
}

} // namespace openremote
