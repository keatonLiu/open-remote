#include "mac_capturer.h"
#include "logger.h"

#import <AppKit/AppKit.h>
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

struct StreamFrameBox {
    std::mutex mtx;
    std::condition_variable cv;
    uint32_t display_id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t ts_us = 0;
    uint64_t seq = 0;
    uint64_t consumed_seq = 0;
    uint64_t cb_count = 0;
    uint64_t last_stat_us = 0;
    uint64_t started_us = 0;
    std::atomic<bool> alive{true};
    std::atomic<bool> stream_failed{false};
    std::shared_ptr<void> pixels; // newest CVPixelBufferRef
};

void ComputeCappedCaptureSize(uint32_t raw_w, uint32_t raw_h, uint32_t max_w, uint32_t max_h,
                              uint32_t& out_w, uint32_t& out_h) {
    uint32_t w = raw_w;
    uint32_t h = raw_h;
    // Orientation-aware cap: never crush a portrait display (e.g. 1080x1920) against a landscape max_h!
    uint32_t eff_mw = max_w;
    uint32_t eff_mh = max_h;
    if (eff_mw > 0 && eff_mh > 0 && ((raw_h > raw_w) != (eff_mh > eff_mw))) {
        std::swap(eff_mw, eff_mh);
    }
    if (eff_mw > 0 && w > eff_mw) {
        h = static_cast<uint32_t>((static_cast<uint64_t>(h) * eff_mw) / w);
        w = eff_mw;
    }
    if (eff_mh > 0 && h > eff_mh) {
        w = static_cast<uint32_t>((static_cast<uint64_t>(w) * eff_mh) / h);
        h = eff_mh;
    }
    // The encoder takes a width that is a multiple of 16 as it is; any other costs it an extra copy (4 ms at 4K).
    // Only when scaling anyway: a native-size picture must stay pixel for pixel.
    if (w != raw_w) w &= ~15u;
    out_w = std::max<uint32_t>(64, w & ~1u);
    out_h = std::max<uint32_t>(64, h & ~1u);
}

void QueryPhysicalPixelSize(CGDirectDisplayID did, uint32_t fallback_w, uint32_t fallback_h,
                            uint32_t& out_pw, uint32_t& out_ph) {
    out_pw = fallback_w;
    out_ph = fallback_h;
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(did);
    if (mode) {
        size_t pw = CGDisplayModeGetPixelWidth(mode);
        size_t ph = CGDisplayModeGetPixelHeight(mode);
        CGDisplayModeRelease(mode);
        if (pw > 0 && ph > 0) {
            out_pw = static_cast<uint32_t>(pw);
            out_ph = static_cast<uint32_t>(ph);
        }
    }
}

std::string QueryMacDisplayName(CGDirectDisplayID did) {
    @autoreleasepool {
        @try {
            for (NSScreen* scr in [NSScreen screens]) {
                NSNumber* num = [scr.deviceDescription objectForKey:@"NSScreenNumber"];
                if (num && static_cast<CGDirectDisplayID>([num unsignedIntValue]) == did) {
                    if (@available(macOS 10.15, *)) {
                        NSString* ln = [scr localizedName];
                        if (ln && ln.length > 0) {
                            return std::string([ln UTF8String]);
                        }
                    }
                }
            }
        } @catch (...) {
        }
    }
    return CGDisplayIsBuiltin(did) ? "Built-in Retina" : ("Display " + std::to_string(did));
}

SCStreamConfiguration* MakeStreamConfig(uint32_t cap_w, uint32_t cap_h, int fps) {
    SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
    cfg.width = cap_w;
    cfg.height = cap_h;
    // The encoder's own format: the GPU converts, and frames reach the encoder without touching the CPU
    cfg.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
    cfg.colorMatrix = kCVImageBufferYCbCrMatrix_ITU_R_709_2;
    // Ask for twice the rate: with exactly 1/60 s on a 60 Hz display, a frame arriving a hair early is dropped and
    // the rate falls towards 30. The display limits the real rate, the stream thread takes only the newest frame.
    cfg.minimumFrameInterval = CMTimeMake(1, (fps > 0 ? fps : 60) * 2);
    cfg.showsCursor = NO;
    if (@available(macOS 14.0, *)) {
        cfg.preservesAspectRatio = NO; // the size may be a few pixels off the exact ratio: no black line for that
    }
    // Map Display P3 desktop cleanly into sRGB for accurate, vivid BT.709 encoding on all receivers
    cfg.colorSpaceName = kCGColorSpaceSRGB;
    // We hold up to three buffers (newest, being encoded, last static picture); leave ScreenCaptureKit enough
    // free ones or it stalls. 8 is the maximum.
    cfg.queueDepth = 8;
    return cfg;
}

} // namespace

@interface OpenRemoteSCStreamOutput : NSObject <SCStreamOutput, SCStreamDelegate> {
    std::shared_ptr<StreamFrameBox> _box;
}
@property (nonatomic, assign) BOOL loggedFirstFrame;
- (instancetype)initWithBox:(std::shared_ptr<StreamFrameBox>)box;
@end

@implementation OpenRemoteSCStreamOutput

- (instancetype)initWithBox:(std::shared_ptr<StreamFrameBox>)box {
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

    // Rely directly on valid CVImageBufferRef rather than strict SCFrameStatus filtering
    // so macOS ScreenCaptureKit frames are never silently dropped on status transitions.
    CVImageBufferRef imgBuf = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!imgBuf) return;

    uint32_t w = static_cast<uint32_t>(CVPixelBufferGetWidth(imgBuf));
    uint32_t h = static_cast<uint32_t>(CVPixelBufferGetHeight(imgBuf));

    if (w > 0 && h > 0) {
        uint64_t now = NowUs();
        std::shared_ptr<void> pixels(CVPixelBufferRetain(imgBuf),
                                     [](void* p) { CVPixelBufferRelease(static_cast<CVPixelBufferRef>(p)); });
        std::lock_guard<std::mutex> lk(box->mtx);
        if (box->alive.load()) {
            if (!self.loggedFirstFrame) {
                self.loggedFirstFrame = YES;
                box->last_stat_us = now;
                openremote::Logf("MacCap", "FirstFrame displayID=%u buf=%ux%u", box->display_id, w, h);
            }
            box->width = w;
            box->height = h;
            box->ts_us = now;
            box->pixels = std::move(pixels);
            box->seq++;
            box->cb_count++;
            if (now - box->last_stat_us >= 3000000ULL) {
                double dt = static_cast<double>(now - box->last_stat_us) / 1000000.0;
                openremote::Logf("MacCap", "SCK callbacks displayID=%u rate=%.1f fps (seq=%llu)",
                                 box->display_id, box->cb_count / dt,
                                 static_cast<unsigned long long>(box->seq));
                box->cb_count = 0;
                box->last_stat_us = now;
            }
            box->cv.notify_all();
        }
    }
}

@end

namespace openremote {

struct MacDisplayInfo {
    SCDisplay* sc_display = nil;
    CGDirectDisplayID display_id = 0;
    DisplayRect rect{};
    uint32_t phys_w = 0; // Real Retina / 4K physical pixel width
    uint32_t phys_h = 0; // Real Retina / 4K physical pixel height
    uint32_t cap_w = 0;
    uint32_t cap_h = 0;
};

struct MacScreenCapturer::Impl {
    mutable std::mutex mtx;
    std::vector<MacDisplayInfo> displays;
    NSArray<SCWindow*>* cached_excluded = nil;
    uint32_t max_cap_w = 1920;
    uint32_t max_cap_h = 1080;

    // Single active high-performance SCStream pinned strictly to active_display_id
    // (avoids macOS multi-SCStream IOSurface starvation while guaranteeing zero cross-display bleed!).
    uint32_t active_display_id = 0;
    SCStream* active_stream = nil;
    OpenRemoteSCStreamOutput* active_output = nil;
    dispatch_queue_t active_queue = nil;
    std::shared_ptr<StreamFrameBox> active_box;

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

    void StopActiveStream() {
        SCStream* st = nil;
        OpenRemoteSCStreamOutput* out = nil;
        std::shared_ptr<StreamFrameBox> box;
        {
            std::lock_guard<std::mutex> lk(mtx);
            st = active_stream;
            out = active_output;
            box = active_box;
            active_stream = nil;
            active_output = nil;
            active_queue = nil;
            active_box.reset();
        }
        if (box) {
            box->alive.store(false);
            std::lock_guard<std::mutex> blk(box->mtx);
            box->cv.notify_all();
        }
        if (st) {
            if (out) {
                NSError* rmErr = nil;
                [st removeStreamOutput:out type:SCStreamOutputTypeScreen error:&rmErr];
            }
            uint64_t t0 = NowUs();
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [st stopCaptureWithCompletionHandler:^(NSError* _Nullable) {
                dispatch_semaphore_signal(sem);
            }];
            long waited = dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 400 * NSEC_PER_MSEC));
            Logf("MacCap", "StopActiveStream done in %.1f ms (timed_out=%d)",
                 static_cast<double>(NowUs() - t0) / 1000.0, waited != 0 ? 1 : 0);
        }
    }

    bool RefreshDisplayTable() {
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
            Logf("MacCap", "RefreshDisplayTable: SCShareableContent returned 0 displays");
            return false;
        }

        CGDirectDisplayID main_id = CGMainDisplayID();
        std::vector<MacDisplayInfo> built;
        for (NSUInteger i = 0; i < raw_disps.count; ++i) {
            SCDisplay* d = raw_disps[i];
            CGDirectDisplayID did = d.displayID;
            if (d.width == 0 || d.height == 0) continue;
            if (CGDisplayMirrorsDisplay(did) != kCGNullDirectDisplay) continue;
            CGRect b = CGDisplayBounds(did);
            if (b.size.width <= 0 || b.size.height <= 0) continue;

            DisplayRect r{};
            r.left = static_cast<int32_t>(b.origin.x);
            r.top = static_cast<int32_t>(b.origin.y);
            r.width = static_cast<uint32_t>(b.size.width);
            r.height = static_cast<uint32_t>(b.size.height);
            r.is_primary = (did == main_id);
            r.display_id = static_cast<uint32_t>(did);
            r.name = QueryMacDisplayName(did);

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

            MacDisplayInfo info;
            info.sc_display = d;
            info.display_id = did;
            info.rect = r;
            QueryPhysicalPixelSize(did, static_cast<uint32_t>(d.width), static_cast<uint32_t>(d.height),
                                   info.phys_w, info.phys_h);
            uint32_t mw = 1920, mh = 1080;
            {
                std::lock_guard<std::mutex> lk(mtx);
                mw = max_cap_w;
                mh = max_cap_h;
            }
            ComputeCappedCaptureSize(info.phys_w, info.phys_h, mw, mh, info.cap_w, info.cap_h);
            if (info.cap_w > 0 && info.cap_h > 0) {
                built.push_back(std::move(info));
            }
        }

        if (built.empty()) {
            SCDisplay* d = raw_disps[0];
            CGRect b = CGDisplayBounds(d.displayID);
            MacDisplayInfo info;
            info.sc_display = d;
            info.display_id = d.displayID;
            info.rect.left = static_cast<int32_t>(b.origin.x);
            info.rect.top = static_cast<int32_t>(b.origin.y);
            info.rect.width = static_cast<uint32_t>(b.size.width);
            info.rect.height = static_cast<uint32_t>(b.size.height);
            info.rect.is_primary = (d.displayID == main_id);
            info.rect.display_id = static_cast<uint32_t>(d.displayID);
            info.rect.name = QueryMacDisplayName(d.displayID);
            QueryPhysicalPixelSize(d.displayID, static_cast<uint32_t>(d.width), static_cast<uint32_t>(d.height),
                                   info.phys_w, info.phys_h);
            uint32_t mw = 1920, mh = 1080;
            {
                std::lock_guard<std::mutex> lk(mtx);
                mw = max_cap_w;
                mh = max_cap_h;
            }
            ComputeCappedCaptureSize(info.phys_w, info.phys_h, mw, mh, info.cap_w, info.cap_h);
            built.push_back(std::move(info));
        }

        std::sort(built.begin(), built.end(), [](const MacDisplayInfo& a, const MacDisplayInfo& b) {
            if (a.rect.is_primary != b.rect.is_primary) return a.rect.is_primary > b.rect.is_primary;
            if (a.rect.left != b.rect.left) return a.rect.left < b.rect.left;
            if (a.rect.top != b.rect.top) return a.rect.top < b.rect.top;
            return a.display_id < b.display_id;
        });

        for (size_t i = 0; i < built.size(); ++i) {
            const auto& e = built[i];
            Logf("MacCap", "  disp[%zu] (Tab %zu) id=%u primary=%d name=\"%s\" rect=(%d,%d,%ux%u) cap=%ux%u",
                 i, i + 1, static_cast<unsigned>(e.display_id), e.rect.is_primary ? 1 : 0,
                 e.rect.name.c_str(), e.rect.left, e.rect.top, e.rect.width, e.rect.height, e.cap_w, e.cap_h);
        }

        {
            std::lock_guard<std::mutex> lk(mtx);
            displays = std::move(built);
            cached_excluded = excl;
        }
        return true;
    }

    bool StartStreamForTarget(uint32_t target_display_id, int fallback_index,
                              int& out_index, uint32_t& out_w, uint32_t& out_h, DisplayRect& out_rect) {
        MacDisplayInfo chosen{};
        NSArray<SCWindow*>* excl = nil;
        size_t chosen_idx = 0;
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (displays.empty()) return false;
            bool matched = false;
            if (target_display_id != 0) {
                for (size_t i = 0; i < displays.size(); ++i) {
                    if (static_cast<uint32_t>(displays[i].display_id) == target_display_id) {
                        chosen_idx = i;
                        matched = true;
                        break;
                    }
                }
            }
            if (!matched) {
                chosen_idx = (fallback_index >= 0 && static_cast<size_t>(fallback_index) < displays.size())
                    ? static_cast<size_t>(fallback_index) : 0;
            }
            chosen = displays[chosen_idx];
            excl = cached_excluded;
        }
        if (!chosen.sc_display || chosen.cap_w == 0 || chosen.cap_h == 0) return false;

        StopActiveStream();

        auto box = std::make_shared<StreamFrameBox>();
        box->display_id = static_cast<uint32_t>(chosen.display_id);

        SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:chosen.sc_display
                                                          excludingWindows:(excl ? excl : @[])];
        SCStreamConfiguration* cfg = MakeStreamConfig(chosen.cap_w, chosen.cap_h, 60);

        char qname[64];
        std::snprintf(qname, sizeof(qname), "com.openremote.sck.%u", static_cast<unsigned>(chosen.display_id));
        dispatch_queue_t q = dispatch_queue_create(qname, DISPATCH_QUEUE_SERIAL);
        OpenRemoteSCStreamOutput* out = [[OpenRemoteSCStreamOutput alloc] initWithBox:box];
        SCStream* st = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:out];

        NSError* addErr = nil;
        if (![st addStreamOutput:out type:SCStreamOutputTypeScreen sampleHandlerQueue:q error:&addErr]) {
            Logf("MacCap", "addStreamOutput failed id=%u err=%s",
                 static_cast<unsigned>(chosen.display_id),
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
                 static_cast<unsigned>(chosen.display_id),
                 startErr ? startErr.localizedDescription.UTF8String : "timeout");
            box->alive.store(false);
            if (!startErr) {
                // Timed out rather than refused: make sure a late start does not leave an orphan stream running
                [st stopCaptureWithCompletionHandler:^(NSError* _Nullable) {}];
            }
            return false;
        }
        box->started_us = NowUs();

        CGRect b = CGDisplayBounds(chosen.display_id);
        DisplayRect fresh_rect{};
        fresh_rect.left = static_cast<int32_t>(b.origin.x);
        fresh_rect.top = static_cast<int32_t>(b.origin.y);
        fresh_rect.width = static_cast<uint32_t>(b.size.width);
        fresh_rect.height = static_cast<uint32_t>(b.size.height);
        fresh_rect.is_primary = (chosen.display_id == CGMainDisplayID());
        fresh_rect.display_id = static_cast<uint32_t>(chosen.display_id);
        fresh_rect.name = chosen.rect.name.empty() ? QueryMacDisplayName(chosen.display_id) : chosen.rect.name;

        {
            std::lock_guard<std::mutex> lk(mtx);
            active_display_id = static_cast<uint32_t>(chosen.display_id);
            active_stream = st;
            active_output = out;
            active_queue = q;
            active_box = box;
            if (chosen_idx < displays.size()) {
                displays[chosen_idx].rect = fresh_rect;
            }
        }

        out_index = static_cast<int>(chosen_idx);
        out_w = chosen.cap_w;
        out_h = chosen.cap_h;
        out_rect = fresh_rect;

        Logf("MacCap", "StartStream OK req_id=%u fallback=%d -> idx=%zu (Tab %zu) id=%u cap=%ux%u rect=(%d,%d,%ux%u) start_ms=%.1f",
             target_display_id, fallback_index, chosen_idx, chosen_idx + 1,
             static_cast<unsigned>(chosen.display_id), chosen.cap_w, chosen.cap_h,
             fresh_rect.left, fresh_rect.top, fresh_rect.width, fresh_rect.height,
             static_cast<double>(NowUs() - t0) / 1000.0);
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

        std::lock_guard<std::mutex> lk(mtx);
        cached_excluded = excl;
        if (!active_stream) return;
        for (const auto& d : displays) {
            if (static_cast<uint32_t>(d.display_id) == active_display_id && d.sc_display) {
                SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:d.sc_display
                                                                  excludingWindows:(excl ? excl : @[])];
                [active_stream updateContentFilter:filter completionHandler:^(NSError* _Nullable err) {
                    if (err) {
                        openremote::Logf("MacCap", "updateContentFilter(privacy) err=%s", err.localizedDescription.UTF8String);
                    }
                }];
                break;
            }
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
        std::lock_guard<std::mutex> lk(impl_->mtx);
        out.reserve(impl_->displays.size());
        for (const auto& d : impl_->displays) {
            out.push_back(d.rect);
        }
    }
    if (!out.empty()) return out;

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

void MacScreenCapturer::PrepareSession() {
    output_index_ = 0; // every session starts on the primary display
    if (!CGPreflightScreenCaptureAccess()) {
        CGRequestScreenCaptureAccess();
    }
    impl_->RegisterReconfig();
}

bool MacScreenCapturer::HasPermission() {
    return CGPreflightScreenCaptureAccess();
}

bool MacScreenCapturer::IsDisplayUnavailable() {
    uint32_t count = 0;
    if (CGGetActiveDisplayList(0, nullptr, &count) != kCGErrorSuccess || count == 0) return true;
    return CGDisplayIsAsleep(CGMainDisplayID());
}

void MacScreenCapturer::RequestRestart() {
    if (!impl_) return;
    impl_->topology_dirty_us.store(NowUs());
    impl_->topology_dirty.store(true);
}

bool MacScreenCapturer::NeedsRecovery() const {
    std::shared_ptr<StreamFrameBox> box;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        box = impl_->active_box;
    }
    if (!box || box->stream_failed.load()) return true;
    // A healthy stream delivers its first frame at once, even on a static screen; a sleeping display never does
    std::lock_guard<std::mutex> blk(box->mtx);
    return box->seq == 0 && NowUs() - box->started_us > 2500000ULL;
}

bool MacScreenCapturer::Recover(uint32_t preferred_display_id) {
    uint32_t target = preferred_display_id;
    if (target == 0) {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        target = impl_->active_display_id;
    }
    impl_->topology_dirty.store(false);
    if (!impl_->RefreshDisplayTable()) return false;
    return impl_->StartStreamForTarget(target, output_index_, output_index_, width_, height_, active_rect_);
}

bool MacScreenCapturer::Initialize(int output_index) {
    Shutdown();
    PrepareSession();
    impl_->topology_dirty.store(false);
    if (!impl_->RefreshDisplayTable()) return false;
    return impl_->StartStreamForTarget(0, output_index, output_index_, width_, height_, active_rect_);
}

bool MacScreenCapturer::SwitchOutput(int output_index) {
    return SwitchOutputById(0, output_index);
}

bool MacScreenCapturer::SwitchOutputById(uint32_t display_id, int fallback_index) {
    if (impl_->StartStreamForTarget(display_id, fallback_index, output_index_, width_, height_, active_rect_)) {
        return true;
    }
    Logf("MacCap", "StartStreamForTarget failed (id=%u idx=%d); refreshing display table and retrying", display_id, fallback_index);
    if (impl_->RefreshDisplayTable()) {
        return impl_->StartStreamForTarget(display_id, fallback_index, output_index_, width_, height_, active_rect_);
    }
    return false;
}

void MacScreenCapturer::SetMaxCaptureSize(uint32_t max_w, uint32_t max_h) {
    if (!impl_) return;
    uint32_t eff_w = (max_w > 0) ? max_w : 3840;
    uint32_t eff_h = (max_h > 0) ? max_h : 2160;
    SCStream* st = nil;
    uint32_t new_w = 0, new_h = 0;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        impl_->max_cap_w = eff_w;
        impl_->max_cap_h = eff_h;
        for (auto& d : impl_->displays) {
            ComputeCappedCaptureSize(d.phys_w, d.phys_h, eff_w, eff_h, d.cap_w, d.cap_h);
            if (static_cast<uint32_t>(d.display_id) == impl_->active_display_id) {
                new_w = d.cap_w;
                new_h = d.cap_h;
                st = impl_->active_stream;
            }
        }
    }
    if (st && new_w > 0 && new_h > 0 && (new_w != width_ || new_h != height_)) {
        SCStreamConfiguration* cfg = MakeStreamConfig(new_w, new_h, 60);
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [st updateConfiguration:cfg completionHandler:^(NSError* _Nullable err) {
            if (err) {
                openremote::Logf("MacCap", "SetMaxCaptureSize updateConfiguration err=%s", err.localizedDescription.UTF8String);
            }
            dispatch_semaphore_signal(sem);
        }];
        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 500 * NSEC_PER_MSEC));
        {
            std::lock_guard<std::mutex> lk(impl_->mtx);
            if (impl_->active_box) {
                std::lock_guard<std::mutex> blk(impl_->active_box->mtx);
                impl_->active_box->consumed_seq = impl_->active_box->seq;
            }
        }
        width_ = new_w;
        height_ = new_h;
        Logf("MacCap", "Updated active SCStream resolution -> %ux%u (cap=%ux%u)", new_w, new_h, eff_w, eff_h);
    }
}

void MacScreenCapturer::RefreshPrivacyFilter() {
    if (impl_) impl_->RefreshExcludedWindowsOnly();
}

bool MacScreenCapturer::ConsumeTopologyChanged() {
    if (!impl_) return false;
    if (!impl_->topology_dirty.load()) return false;
    if (NowUs() - impl_->topology_dirty_us.load() < 250000ULL) {
        return false;
    }
    impl_->topology_dirty.store(false);
    uint32_t keep_id = 0;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        keep_id = impl_->active_display_id;
    }
    Logf("MacCap", "Topology change settled; refreshing displays (keeping active_display_id=%u)", keep_id);
    if (!impl_->RefreshDisplayTable()) {
        // Displays are momentarily gone (sleep / hot-plug): drop the stream so NeedsRecovery() keeps retrying
        impl_->StopActiveStream();
        return false;
    }
    return impl_->StartStreamForTarget(keep_id, output_index_, output_index_, width_, height_, active_rect_);
}

void MacScreenCapturer::Shutdown() {
    if (impl_) {
        impl_->UnregisterReconfig();
        impl_->StopActiveStream();
        {
            std::lock_guard<std::mutex> lk(impl_->mtx);
            impl_->active_display_id = 0;
        }
        impl_->topology_dirty.store(false);
    }
    width_ = 0;
    height_ = 0;
}

bool MacScreenCapturer::Capture(CapturedFrame& out_frame, int timeout_ms, bool force_frame) {
    if (!impl_) return false;

    std::shared_ptr<StreamFrameBox> box;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        box = impl_->active_box;
    }
    if (!box) return false;

    if (box->stream_failed.load()) return false; // the host sees NeedsRecovery() and restarts the stream

    std::unique_lock<std::mutex> lk(box->mtx);
    bool got_new = box->cv.wait_for(
        lk, std::chrono::milliseconds(timeout_ms > 0 ? timeout_ms : 16),
        [&]() { return !box->alive.load() || box->seq > box->consumed_seq; });

    if (!box->alive.load() || !box->pixels) {
        out_frame.changed = false;
        return false;
    }

    if (!got_new && !force_frame) {
        out_frame.changed = false;
        return false;
    }

    bool actually_changed = (box->seq > box->consumed_seq);
    box->consumed_seq = box->seq;

    width_ = box->width;
    height_ = box->height;
    out_frame.width = box->width;
    out_frame.height = box->height;
    out_frame.capture_ts_us = box->ts_us;
    out_frame.changed = actually_changed;
    out_frame.source_seq = box->seq;
    out_frame.native = box->pixels;
    return true;
}

} // namespace openremote
