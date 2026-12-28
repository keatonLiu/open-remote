#include "mac_capturer.h"
#include "logger.h"

#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>

namespace {

uint64_t NowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct SlotFrameBox {
    std::mutex mtx;
    std::condition_variable cv;
    uint32_t display_id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t ts_us = 0;
    uint64_t seq = 0;
    uint64_t consumed_seq = 0;
    bool force_deliver = false;
    std::atomic<bool> alive{true};
    std::atomic<bool> stream_failed{false};
    std::vector<uint8_t> bgra;
};

void ComputeCappedCaptureSize(uint32_t raw_w, uint32_t raw_h, uint32_t& out_w, uint32_t& out_h) {
    uint32_t w = raw_w;
    uint32_t h = raw_h;
    if (w > 1920) {
        h = static_cast<uint32_t>((static_cast<uint64_t>(h) * 1920) / w);
        w = 1920;
    }
    if (h > 1080) {
        w = static_cast<uint32_t>((static_cast<uint64_t>(w) * 1080) / h);
        h = 1080;
    }
    out_w = (w & ~1u);
    out_h = (h & ~1u);
}

SCStreamConfiguration* MakeStreamConfig(uint32_t cap_w, uint32_t cap_h, int fps) {
    SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
    cfg.width = cap_w;
    cfg.height = cap_h;
    cfg.pixelFormat = kCVPixelFormatType_32BGRA;
    cfg.minimumFrameInterval = CMTimeMake(1, fps > 0 ? fps : 2);
    cfg.showsCursor = NO;
    cfg.queueDepth = 1;
    return cfg;
}

} // namespace

@interface OpenRemoteSCStreamOutput : NSObject <SCStreamOutput, SCStreamDelegate> {
    std::shared_ptr<SlotFrameBox> _box;
}
@property (nonatomic, assign) BOOL loggedFirstFrame;
- (instancetype)initWithBox:(std::shared_ptr<SlotFrameBox>)box;
@end

@implementation OpenRemoteSCStreamOutput

- (instancetype)initWithBox:(std::shared_ptr<SlotFrameBox>)box {
    self = [super init];
    if (self) {
        _box = std::move(box);
        _loggedFirstFrame = NO;
    }
    return self;
}

- (void)stream:(SCStream*)stream didStopWithError:(NSError*)error {
    (void)stream;
    if (!_box || !_box->alive.load()) return;
    openremote::Logf("MacCap", "SCStream didStopWithError displayID=%u err=%s",
                     _box->display_id, error ? error.localizedDescription.UTF8String : "none");
    _box->stream_failed.store(true);
}

- (void)stream:(SCStream*)stream
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        ofType:(SCStreamOutputType)type
{
    (void)stream;
    if (type != SCStreamOutputTypeScreen || !sampleBuffer || !CMSampleBufferIsValid(sampleBuffer)) {
        return;
    }
    auto box = _box;
    if (!box || !box->alive.load()) return;

    // Inspect SCStreamFrameInfoStatus: ignore idle/blank frames so valid bgra is never clobbered
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
    if (attachments && CFArrayGetCount(attachments) > 0) {
        CFDictionaryRef dict = reinterpret_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
        if (dict) {
            NSNumber* statusNum = (__bridge NSNumber*)CFDictionaryGetValue(
                dict, (__bridge const void*)SCStreamFrameInfoStatus);
            if (statusNum) {
                SCFrameStatus status = static_cast<SCFrameStatus>([statusNum integerValue]);
                if (status != SCFrameStatusComplete) {
                    return;
                }
            }
        }
    }

    CVImageBufferRef imgBuf = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!imgBuf) return;

    CVPixelBufferLockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
    uint32_t w = static_cast<uint32_t>(CVPixelBufferGetWidth(imgBuf));
    uint32_t h = static_cast<uint32_t>(CVPixelBufferGetHeight(imgBuf));
    size_t stride = CVPixelBufferGetBytesPerRow(imgBuf);
    const uint8_t* src = reinterpret_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(imgBuf));

    if (src && w > 0 && h > 0) {
        size_t row_bytes = static_cast<size_t>(w) * 4;
        std::lock_guard<std::mutex> lk(box->mtx);
        if (box->alive.load()) {
            if (!self.loggedFirstFrame) {
                self.loggedFirstFrame = YES;
                openremote::Logf("MacCap", "FirstFrame displayID=%u buf=%ux%u", box->display_id, w, h);
            }
            box->width = w;
            box->height = h;
            box->ts_us = NowUs();
            box->bgra.resize(row_bytes * h);
            for (uint32_t y = 0; y < h; ++y) {
                std::memcpy(box->bgra.data() + y * row_bytes, src + y * stride, row_bytes);
            }
            box->seq++;
            box->cv.notify_all();
        }
    }
    CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
}

@end

namespace openremote {

struct MacDisplaySlot {
    SCDisplay* sc_display = nil;
    CGDirectDisplayID display_id = 0;
    DisplayRect rect{};
    uint32_t cap_w = 0;
    uint32_t cap_h = 0;
    SCStream* stream = nil;
    OpenRemoteSCStreamOutput* output = nil;
    dispatch_queue_t queue = nil;
    std::shared_ptr<SlotFrameBox> box;
    bool is_active_fps = false;
};

struct MacScreenCapturer::Impl {
    static constexpr size_t kMaxPrewarmStreams = 4;

    mutable std::mutex slots_mtx;
    std::vector<MacDisplaySlot> slots;
    NSArray<SCWindow*>* cached_excluded = nil;
    uint32_t active_display_id = 0;

    std::atomic<bool> reconfig_registered{false};
    std::atomic<bool> topology_dirty{false};
    std::atomic<uint64_t> topology_dirty_us{0};

    static void DisplayReconfigCallback(CGDirectDisplayID display,
                                        CGDisplayChangeSummaryFlags flags,
                                        void* userInfo) {
        auto* self = reinterpret_cast<Impl*>(userInfo);
        if (!self) return;
        if (flags & kCGDisplayBeginConfigurationFlag) return;
        constexpr CGDisplayChangeSummaryFlags kRelevant =
            kCGDisplayAddFlag | kCGDisplayRemoveFlag | kCGDisplayMovedFlag |
            kCGDisplaySetModeFlag | kCGDisplaySetMainFlag | kCGDisplayDesktopShapeChangedFlag |
            kCGDisplayEnabledFlag | kCGDisplayDisabledFlag |
            kCGDisplayMirrorFlag | kCGDisplayUnMirrorFlag;
        if (flags & kRelevant) {
            Logf("MacCap", "CGDisplayReconfigCallback displayID=%u flags=0x%x",
                 static_cast<unsigned>(display), static_cast<unsigned>(flags));
            self->topology_dirty_us.store(NowUs());
            self->topology_dirty.store(true);
        }
    }

    void RegisterReconfig() {
        if (!reconfig_registered.exchange(true)) {
            CGError err = CGDisplayRegisterReconfigurationCallback(&Impl::DisplayReconfigCallback, this);
            Logf("MacCap", "CGDisplayRegisterReconfigurationCallback err=%d", static_cast<int>(err));
        }
    }

    void UnregisterReconfig() {
        if (reconfig_registered.exchange(false)) {
            CGDisplayRemoveReconfigurationCallback(&Impl::DisplayReconfigCallback, this);
        }
    }

    void StopAllSlots() {
        std::vector<MacDisplaySlot> old_slots;
        {
            std::lock_guard<std::mutex> lk(slots_mtx);
            old_slots = std::move(slots);
            slots.clear();
        }
        for (auto& s : old_slots) {
            if (s.box) {
                s.box->alive.store(false);
                std::lock_guard<std::mutex> lk(s.box->mtx);
                s.box->cv.notify_all();
            }
            if (s.stream) {
                SCStream* st = s.stream;
                OpenRemoteSCStreamOutput* out = s.output;
                s.stream = nil;
                s.output = nil;
                if (out) {
                    NSError* rmErr = nil;
                    [st removeStreamOutput:out type:SCStreamOutputTypeScreen error:&rmErr];
                }
                dispatch_semaphore_t sem = dispatch_semaphore_create(0);
                [st stopCaptureWithCompletionHandler:^(NSError* _Nullable) {
                    dispatch_semaphore_signal(sem);
                }];
                dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 450 * NSEC_PER_MSEC));
            }
        }
    }

    bool StartSlotStream(MacDisplaySlot& slot, NSArray<SCWindow*>* excl, bool high_fps) {
        if (!slot.sc_display || slot.cap_w == 0 || slot.cap_h == 0) return false;

        auto box = std::make_shared<SlotFrameBox>();
        box->display_id = static_cast<uint32_t>(slot.display_id);

        SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:slot.sc_display
                                                          excludingWindows:(excl ? excl : @[])];
        SCStreamConfiguration* cfg = MakeStreamConfig(slot.cap_w, slot.cap_h, high_fps ? 60 : 2);

        char qname[64];
        std::snprintf(qname, sizeof(qname), "com.openremote.sck.%u", static_cast<unsigned>(slot.display_id));
        dispatch_queue_t q = dispatch_queue_create(qname, DISPATCH_QUEUE_SERIAL);
        OpenRemoteSCStreamOutput* out = [[OpenRemoteSCStreamOutput alloc] initWithBox:box];
        SCStream* st = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:out];

        NSError* addErr = nil;
        if (![st addStreamOutput:out type:SCStreamOutputTypeScreen sampleHandlerQueue:q error:&addErr]) {
            Logf("MacCap", "addStreamOutput failed id=%u err=%s",
                 static_cast<unsigned>(slot.display_id),
                 addErr ? addErr.localizedDescription.UTF8String : "unknown");
            return false;
        }

        uint64_t t0 = NowUs();
        __block BOOL started = NO;
        __block NSError* startErr = nil;
        dispatch_semaphore_t startSem = dispatch_semaphore_create(0);
        [st startCaptureWithCompletionHandler:^(NSError* _Nullable err) {
            started = (err == nil);
            startErr = err;
            dispatch_semaphore_signal(startSem);
        }];
        dispatch_semaphore_wait(startSem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
        if (!started) {
            Logf("MacCap", "startCapture FAILED id=%u err=%s",
                 static_cast<unsigned>(slot.display_id),
                 startErr ? startErr.localizedDescription.UTF8String : "timeout");
            return false;
        }

        slot.stream = st;
        slot.output = out;
        slot.queue = q;
        slot.box = box;
        slot.is_active_fps = high_fps;
        Logf("MacCap", "Prewarmed SCStream OK id=%u cap=%ux%u fps=%d rect=(%d,%d,%ux%u) start_ms=%.1f",
             static_cast<unsigned>(slot.display_id), slot.cap_w, slot.cap_h, high_fps ? 60 : 2,
             slot.rect.left, slot.rect.top, slot.rect.width, slot.rect.height,
             static_cast<double>(NowUs() - t0) / 1000.0);
        return true;
    }

    bool RebuildAllStreams(uint32_t preferred_display_id, int preferred_index,
                           int& out_index, uint32_t& out_w, uint32_t& out_h, DisplayRect& out_rect) {
        __block NSArray<SCDisplay*>* raw_disps = nil;
        __block NSArray<SCWindow*>* excl = @[];
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);

        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* _Nullable content, NSError* _Nullable error) {
            if (!error && content && content.displays.count > 0) {
                raw_disps = content.displays;
                NSMutableArray<SCWindow*>* list = [NSMutableArray array];
                for (SCWindow* w in content.windows) {
                    if (w.title && [w.title isEqualToString:@"OpenRemotePrivacyOverlay"]) {
                        [list addObject:w];
                    }
                }
                excl = list;
            }
            dispatch_semaphore_signal(sem);
        }];

        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
        if (!raw_disps || raw_disps.count == 0) {
            Logf("MacCap", "RebuildAllStreams: SCShareableContent returned 0 displays");
            return false;
        }

        CGDirectDisplayID main_id = CGMainDisplayID();
        Logf("MacCap", "RebuildAllStreams: raw SCDisplay count=%lu, CGMainDisplayID=%u",
             static_cast<unsigned long>(raw_disps.count), static_cast<unsigned>(main_id));

        std::vector<MacDisplaySlot> built;
        for (NSUInteger i = 0; i < raw_disps.count; ++i) {
            SCDisplay* d = raw_disps[i];
            CGDirectDisplayID did = d.displayID;
            CGDirectDisplayID mirrors = CGDisplayMirrorsDisplay(did);
            CGRect b = CGDisplayBounds(did);
            CGRect sf = d.frame;
            Logf("MacCap", "  raw[%lu] id=%u sc=%ldx%ld scFrame=(%.0f,%.0f,%.0fx%.0f) cgBounds=(%.0f,%.0f,%.0fx%.0f) main=%d mirrors=%u active=%d online=%d",
                 static_cast<unsigned long>(i), static_cast<unsigned>(did),
                 static_cast<long>(d.width), static_cast<long>(d.height),
                 sf.origin.x, sf.origin.y, sf.size.width, sf.size.height,
                 b.origin.x, b.origin.y, b.size.width, b.size.height,
                 (did == main_id) ? 1 : 0, static_cast<unsigned>(mirrors),
                 CGDisplayIsActive(did) ? 1 : 0, CGDisplayIsOnline(did) ? 1 : 0);

            if (d.width == 0 || d.height == 0) continue;
            if (mirrors != kCGNullDirectDisplay) continue;
            if (b.size.width <= 0 || b.size.height <= 0) continue;

            DisplayRect r{};
            r.left = static_cast<int32_t>(b.origin.x);
            r.top = static_cast<int32_t>(b.origin.y);
            r.width = static_cast<uint32_t>(b.size.width);
            r.height = static_cast<uint32_t>(b.size.height);
            r.is_primary = (did == main_id);
            r.display_id = static_cast<uint32_t>(did);

            bool dup = false;
            for (const auto& ex : built) {
                if (ex.display_id == did ||
                    (ex.rect.left == r.left && ex.rect.top == r.top &&
                     ex.rect.width == r.width && ex.rect.height == r.height)) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;

            MacDisplaySlot s;
            s.sc_display = d;
            s.display_id = did;
            s.rect = r;
            ComputeCappedCaptureSize(static_cast<uint32_t>(d.width), static_cast<uint32_t>(d.height), s.cap_w, s.cap_h);
            if (s.cap_w > 0 && s.cap_h > 0) {
                built.push_back(std::move(s));
            }
        }

        if (built.empty()) {
            SCDisplay* d = raw_disps[0];
            CGRect b = CGDisplayBounds(d.displayID);
            MacDisplaySlot s;
            s.sc_display = d;
            s.display_id = d.displayID;
            s.rect.left = static_cast<int32_t>(b.origin.x);
            s.rect.top = static_cast<int32_t>(b.origin.y);
            s.rect.width = static_cast<uint32_t>(b.size.width);
            s.rect.height = static_cast<uint32_t>(b.size.height);
            s.rect.is_primary = (d.displayID == main_id);
            s.rect.display_id = static_cast<uint32_t>(d.displayID);
            ComputeCappedCaptureSize(static_cast<uint32_t>(d.width), static_cast<uint32_t>(d.height), s.cap_w, s.cap_h);
            built.push_back(std::move(s));
        }

        // Deterministic sort: Primary ALWAYS Tab 1 (index 0), then left-to-right, top-to-bottom, display_id
        std::sort(built.begin(), built.end(), [](const MacDisplaySlot& a, const MacDisplaySlot& b) {
            if (a.rect.is_primary != b.rect.is_primary) return a.rect.is_primary > b.rect.is_primary;
            if (a.rect.left != b.rect.left) return a.rect.left < b.rect.left;
            if (a.rect.top != b.rect.top) return a.rect.top < b.rect.top;
            return a.display_id < b.display_id;
        });

        // Pick active slot by exact hardware display_id first, fallback to preferred_index
        size_t active_idx = 0;
        bool matched_id = false;
        if (preferred_display_id != 0) {
            for (size_t i = 0; i < built.size(); ++i) {
                if (static_cast<uint32_t>(built[i].display_id) == preferred_display_id) {
                    active_idx = i;
                    matched_id = true;
                    break;
                }
            }
        }
        if (!matched_id && preferred_index >= 0 && static_cast<size_t>(preferred_index) < built.size()) {
            active_idx = static_cast<size_t>(preferred_index);
        }

        StopAllSlots();

        // Start active stream first (60 FPS), then pre-warm remaining displays (2 FPS idle) for ~0ms switching!
        size_t started_count = 0;
        if (!StartSlotStream(built[active_idx], excl, true)) {
            return false;
        }
        started_count++;

        for (size_t i = 0; i < built.size() && started_count < kMaxPrewarmStreams; ++i) {
            if (i == active_idx) continue;
            if (StartSlotStream(built[i], excl, false)) {
                started_count++;
            }
        }

        for (size_t i = 0; i < built.size(); ++i) {
            const auto& e = built[i];
            Logf("MacCap", "  slot[%zu] (Tab %zu) id=%u primary=%d rect=(%d,%d,%ux%u) stream=%s",
                 i, i + 1, static_cast<unsigned>(e.display_id), e.rect.is_primary ? 1 : 0,
                 e.rect.left, e.rect.top, e.rect.width, e.rect.height,
                 e.stream ? (e.is_active_fps ? "ACTIVE_60FPS" : "PREWARM_2FPS") : "LAZY");
        }

        const auto& chosen = built[active_idx];
        out_index = static_cast<int>(active_idx);
        out_w = chosen.cap_w;
        out_h = chosen.cap_h;
        out_rect = chosen.rect;

        {
            std::lock_guard<std::mutex> lk(slots_mtx);
            slots = std::move(built);
            cached_excluded = excl;
            active_display_id = static_cast<uint32_t>(chosen.display_id);
        }
        return true;
    }

    bool ActivateSlot(uint32_t target_display_id, int fallback_index,
                      int& out_index, uint32_t& out_w, uint32_t& out_h, DisplayRect& out_rect) {
        std::unique_lock<std::mutex> lk(slots_mtx);
        if (slots.empty()) return false;

        size_t chosen_idx = 0;
        bool matched = false;
        if (target_display_id != 0) {
            for (size_t i = 0; i < slots.size(); ++i) {
                if (static_cast<uint32_t>(slots[i].display_id) == target_display_id) {
                    chosen_idx = i;
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            chosen_idx = (fallback_index >= 0 && static_cast<size_t>(fallback_index) < slots.size())
                ? static_cast<size_t>(fallback_index) : 0;
        }

        auto& chosen = slots[chosen_idx];
        // If this slot wasn't prewarmed (>4 displays) or its SCStream stopped with error, start it now!
        if (!chosen.stream || (chosen.box && chosen.box->stream_failed.load())) {
            NSArray<SCWindow*>* excl = cached_excluded;
            lk.unlock();
            // Stop failed stream if any, then start cleanly
            if (chosen.stream) {
                SCStream* oldSt = chosen.stream;
                chosen.stream = nil;
                chosen.output = nil;
                dispatch_semaphore_t sem = dispatch_semaphore_create(0);
                [oldSt stopCaptureWithCompletionHandler:^(NSError* _Nullable) { dispatch_semaphore_signal(sem); }];
                dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC));
            }
            if (!StartSlotStream(chosen, excl, true)) return false;
            lk.lock();
        }

        // Adjust FPS smoothly via updateConfiguration (NEVER updateContentFilter across displays!):
        // New active stream -> 60 FPS; previously active streams -> 2 FPS idle.
        for (size_t i = 0; i < slots.size(); ++i) {
            auto& s = slots[i];
            if (!s.stream) continue;
            bool want_active = (i == chosen_idx);
            if (s.is_active_fps != want_active) {
                s.is_active_fps = want_active;
                SCStream* st = s.stream;
                SCStreamConfiguration* cfg = MakeStreamConfig(s.cap_w, s.cap_h, want_active ? 60 : 2);
                uint32_t did = static_cast<uint32_t>(s.display_id);
                [st updateConfiguration:cfg completionHandler:^(NSError* _Nullable err) {
                    if (err) {
                        openremote::Logf("MacCap", "updateConfiguration id=%u fps=%d err=%s",
                                         did, want_active ? 60 : 2, err.localizedDescription.UTF8String);
                    }
                }];
            }
        }

        // Refresh exact CGDisplayBounds for the chosen hardware display_id so mouse & video stay 100% locked
        CGRect b = CGDisplayBounds(chosen.display_id);
        chosen.rect.left = static_cast<int32_t>(b.origin.x);
        chosen.rect.top = static_cast<int32_t>(b.origin.y);
        chosen.rect.width = static_cast<uint32_t>(b.size.width);
        chosen.rect.height = static_cast<uint32_t>(b.size.height);
        chosen.rect.is_primary = (chosen.display_id == CGMainDisplayID());
        chosen.rect.display_id = static_cast<uint32_t>(chosen.display_id);

        active_display_id = static_cast<uint32_t>(chosen.display_id);
        out_index = static_cast<int>(chosen_idx);
        out_w = chosen.cap_w;
        out_h = chosen.cap_h;
        out_rect = chosen.rect;

        // Immediately mark warm buffer ready to deliver (0ms switch!)
        if (chosen.box) {
            std::lock_guard<std::mutex> blk(chosen.box->mtx);
            chosen.box->force_deliver = true;
            chosen.box->cv.notify_all();
        }

        Logf("MacCap", "InstantSwitch OK req_id=%u fallback=%d -> slot=%zu (Tab %zu) id=%u rect=(%d,%d,%ux%u) warm=%d",
             target_display_id, fallback_index, chosen_idx, chosen_idx + 1,
             static_cast<unsigned>(chosen.display_id),
             out_rect.left, out_rect.top, out_rect.width, out_rect.height,
             (chosen.box && !chosen.box->bgra.empty()) ? 1 : 0);
        return true;
    }

    void RefreshExcludedWindowsOnly() {
        __block NSArray<SCWindow*>* excl = @[];
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* _Nullable content, NSError* _Nullable error) {
            if (!error && content) {
                NSMutableArray<SCWindow*>* list = [NSMutableArray array];
                for (SCWindow* w in content.windows) {
                    if (w.title && [w.title isEqualToString:@"OpenRemotePrivacyOverlay"]) {
                        [list addObject:w];
                    }
                }
                excl = list;
            }
            dispatch_semaphore_signal(sem);
        }];
        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));

        std::lock_guard<std::mutex> lk(slots_mtx);
        cached_excluded = excl;
        for (auto& s : slots) {
            if (!s.stream || !s.sc_display) continue;
            // Same SCDisplay, only updating excluded privacy overlay windows!
            SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:s.sc_display
                                                              excludingWindows:(excl ? excl : @[])];
            [s.stream updateContentFilter:filter completionHandler:^(NSError* _Nullable err) {
                if (err) {
                    openremote::Logf("MacCap", "updateContentFilter(privacy) err=%s", err.localizedDescription.UTF8String);
                }
            }];
        }
    }
};

MacScreenCapturer::MacScreenCapturer() : impl_(new Impl()) {}
MacScreenCapturer::~MacScreenCapturer() {
    Shutdown();
    delete impl_;
}

std::vector<DisplayRect> MacScreenCapturer::EnumerateDisplays() const {
    std::vector<DisplayRect> out;
    if (impl_) {
        std::lock_guard<std::mutex> lk(impl_->slots_mtx);
        out.reserve(impl_->slots.size());
        for (const auto& s : impl_->slots) {
            out.push_back(s.rect);
        }
    }
    if (!out.empty()) return out;

    // Pre-init fallback
    CGDirectDisplayID ids[8]{};
    uint32_t count = 0;
    CGDirectDisplayID main_id = CGMainDisplayID();
    if (CGGetActiveDisplayList(8, ids, &count) == kCGErrorSuccess) {
        for (uint32_t i = 0; i < count; ++i) {
            if (CGDisplayMirrorsDisplay(ids[i]) != kCGNullDirectDisplay) continue;
            CGRect b = CGDisplayBounds(ids[i]);
            DisplayRect r{};
            r.left = static_cast<int32_t>(b.origin.x);
            r.top = static_cast<int32_t>(b.origin.y);
            r.width = static_cast<uint32_t>(b.size.width);
            r.height = static_cast<uint32_t>(b.size.height);
            r.is_primary = (ids[i] == main_id);
            r.display_id = static_cast<uint32_t>(ids[i]);
            if (r.width > 0 && r.height > 0) out.push_back(r);
        }
    }
    return out;
}

bool MacScreenCapturer::Initialize(int output_index) {
    Shutdown();

    if (!CGPreflightScreenCaptureAccess()) {
        CGRequestScreenCaptureAccess();
    }

    impl_->RegisterReconfig();
    impl_->topology_dirty.store(false);
    return impl_->RebuildAllStreams(0, output_index, output_index_, width_, height_, active_rect_);
}

bool MacScreenCapturer::SwitchOutput(int output_index) {
    return SwitchOutputById(0, output_index);
}

bool MacScreenCapturer::SwitchOutputById(uint32_t display_id, int fallback_index) {
    if (impl_->ActivateSlot(display_id, fallback_index, output_index_, width_, height_, active_rect_)) {
        return true;
    }
    Logf("MacCap", "ActivateSlot failed (id=%u idx=%d), rebuilding streams", display_id, fallback_index);
    return impl_->RebuildAllStreams(display_id, fallback_index, output_index_, width_, height_, active_rect_);
}

void MacScreenCapturer::RefreshPrivacyFilter() {
    if (impl_) impl_->RefreshExcludedWindowsOnly();
}

bool MacScreenCapturer::ConsumeTopologyChanged() {
    if (!impl_) return false;
    if (!impl_->topology_dirty.load()) return false;
    // Debounce 250ms so macOS multi-step display reconfiguration settles cleanly
    if (NowUs() - impl_->topology_dirty_us.load() < 250000ULL) {
        return false;
    }
    impl_->topology_dirty.store(false);
    uint32_t keep_id = impl_->active_display_id;
    Logf("MacCap", "Topology change settled; rebuilding all streams (keeping active_display_id=%u)", keep_id);
    return impl_->RebuildAllStreams(keep_id, output_index_, output_index_, width_, height_, active_rect_);
}

void MacScreenCapturer::Shutdown() {
    if (impl_) {
        impl_->UnregisterReconfig();
        impl_->StopAllSlots();
        impl_->active_display_id = 0;
        impl_->topology_dirty.store(false);
    }
    width_ = 0;
    height_ = 0;
}

bool MacScreenCapturer::Capture(CapturedFrame& out_frame, int timeout_ms, bool force_frame) {
    if (!impl_) return false;

    std::shared_ptr<SlotFrameBox> box;
    {
        std::lock_guard<std::mutex> lk(impl_->slots_mtx);
        for (const auto& s : impl_->slots) {
            if (static_cast<uint32_t>(s.display_id) == impl_->active_display_id) {
                box = s.box;
                break;
            }
        }
    }
    if (!box) return false;

    if (box->stream_failed.load()) {
        Logf("MacCap", "Active SCStream failed; triggering auto-recovery for displayID=%u", box->display_id);
        impl_->topology_dirty_us.store(0);
        impl_->topology_dirty.store(true);
        return false;
    }

    std::unique_lock<std::mutex> lk(box->mtx);
    bool got_new = box->cv.wait_for(
        lk, std::chrono::milliseconds(timeout_ms > 0 ? timeout_ms : 16),
        [&]() {
            return !box->alive.load() || box->seq > box->consumed_seq ||
                   (box->force_deliver && !box->bgra.empty());
        });

    if (!box->alive.load() || box->bgra.empty()) {
        out_frame.changed = false;
        return false;
    }

    bool deliver_now = (box->seq > box->consumed_seq) || box->force_deliver || force_frame;
    if (!deliver_now) {
        out_frame.changed = false;
        return false;
    }

    bool actually_changed = (box->seq > box->consumed_seq) || box->force_deliver;
    box->consumed_seq = box->seq;
    box->force_deliver = false;

    width_ = box->width;
    height_ = box->height;
    out_frame.width = box->width;
    out_frame.height = box->height;
    out_frame.stride = box->width * 4;
    out_frame.capture_ts_us = box->ts_us;
    out_frame.changed = actually_changed;
    out_frame.bgra = box->bgra;
    return true;
}

} // namespace openremote
