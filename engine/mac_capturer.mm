#include "mac_capturer.h"
#include "logger.h"

#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>

namespace {

uint64_t NowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

struct SharedFrameBox {
    std::mutex mtx;
    std::condition_variable cv;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t ts_us = 0;
    uint64_t seq = 0;
    uint32_t generation = 0; // Incremented on every display switch so old-display callbacks are rejected!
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

} // namespace

@interface OpenRemoteSCStreamOutput : NSObject <SCStreamOutput>
@property (nonatomic, assign) SharedFrameBox* frameBox;
@property (nonatomic, assign) uint32_t expectedGeneration;
@property (nonatomic, assign) uint32_t targetDisplayId;
@property (nonatomic, assign) BOOL loggedFirstFrame;
@end

@implementation OpenRemoteSCStreamOutput

- (void)stream:(SCStream*)stream
didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
        ofType:(SCStreamOutputType)type
{
    (void)stream;
    if (type != SCStreamOutputTypeScreen || !sampleBuffer || !CMSampleBufferIsValid(sampleBuffer)) {
        return;
    }
    CVImageBufferRef imgBuf = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!imgBuf || !self.frameBox) return;

    CVPixelBufferLockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
    uint32_t w = static_cast<uint32_t>(CVPixelBufferGetWidth(imgBuf));
    uint32_t h = static_cast<uint32_t>(CVPixelBufferGetHeight(imgBuf));
    size_t stride = CVPixelBufferGetBytesPerRow(imgBuf);
    const uint8_t* src = reinterpret_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(imgBuf));

    if (src && w > 0 && h > 0) {
        size_t row_bytes = static_cast<size_t>(w) * 4;
        std::lock_guard<std::mutex> lk(self.frameBox->mtx);
        if (self.frameBox->generation == self.expectedGeneration) {
            if (!self.loggedFirstFrame) {
                self.loggedFirstFrame = YES;
                openremote::Logf("MacCap", "FirstFrame gen=%u displayID=%u buf=%ux%u",
                                 self.expectedGeneration, self.targetDisplayId, w, h);
            }
            self.frameBox->width = w;
            self.frameBox->height = h;
            self.frameBox->ts_us = NowUs();
            self.frameBox->bgra.resize(row_bytes * h);
            for (uint32_t y = 0; y < h; ++y) {
                std::memcpy(self.frameBox->bgra.data() + y * row_bytes, src + y * stride, row_bytes);
            }
            self.frameBox->seq++;
            self.frameBox->cv.notify_all();
        }
    }
    CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
}

@end

namespace openremote {

struct MacDisplayEntry {
    SCDisplay* sc_display = nil;
    CGDirectDisplayID display_id = 0;
    DisplayRect rect{};
};

struct MacScreenCapturer::Impl {
    SCStream* stream = nil;
    OpenRemoteSCStreamOutput* output = nil;
    dispatch_queue_t queue = nil;
    NSArray<SCWindow*>* cached_excluded = nil;

    // SINGLE SOURCE OF TRUTH for display tabs, SCStream capture, and CGEvent mouse bounds!
    // Filtered (no mirrored slaves / duplicate bounds) & deterministically sorted (Primary first, then left-to-right).
    mutable std::mutex disp_mtx;
    std::vector<MacDisplayEntry> displays;

    SharedFrameBox box;
    uint64_t last_seq = 0;

    bool RefreshShareableCache() {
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
        if (!raw_disps || raw_disps.count == 0) return false;

        CGDirectDisplayID main_id = CGMainDisplayID();
        Logf("MacCap", "RefreshShareableCache: raw SCDisplay count=%lu, CGMainDisplayID=%u",
             static_cast<unsigned long>(raw_disps.count), static_cast<unsigned>(main_id));

        std::vector<MacDisplayEntry> built;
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
            // Skip hardware-mirrored slave displays so we never create duplicate tabs for the same screen!
            if (mirrors != kCGNullDirectDisplay) continue;
            if (b.size.width <= 0 || b.size.height <= 0) continue;

            DisplayRect r{};
            r.left = static_cast<int32_t>(b.origin.x);
            r.top = static_cast<int32_t>(b.origin.y);
            r.width = static_cast<uint32_t>(b.size.width);
            r.height = static_cast<uint32_t>(b.size.height);
            r.is_primary = (did == main_id);

            // Deduplicate identical desktop bounds (e.g. software-mirrored / virtual clone display)
            bool dup = false;
            for (const auto& existing : built) {
                if (existing.display_id == did ||
                    (existing.rect.left == r.left && existing.rect.top == r.top &&
                     existing.rect.width == r.width && existing.rect.height == r.height)) {
                    dup = true;
                    break;
                }
            }
            if (dup) {
                Logf("MacCap", "  -> skipped duplicate id=%u rect=(%d,%d,%ux%u)",
                     static_cast<unsigned>(did), r.left, r.top, r.width, r.height);
                continue;
            }

            MacDisplayEntry entry;
            entry.sc_display = d;
            entry.display_id = did;
            entry.rect = r;
            built.push_back(entry);
        }

        if (built.empty()) {
            // Safety fallback: include the first SCDisplay if all were filtered
            SCDisplay* d = raw_disps[0];
            CGRect b = CGDisplayBounds(d.displayID);
            MacDisplayEntry entry;
            entry.sc_display = d;
            entry.display_id = d.displayID;
            entry.rect.left = static_cast<int32_t>(b.origin.x);
            entry.rect.top = static_cast<int32_t>(b.origin.y);
            entry.rect.width = static_cast<uint32_t>(b.size.width);
            entry.rect.height = static_cast<uint32_t>(b.size.height);
            entry.rect.is_primary = (d.displayID == main_id);
            built.push_back(entry);
        }

        // Deterministic order: Primary display is ALWAYS index 0 (Tab 1), followed by secondary displays left-to-right!
        std::sort(built.begin(), built.end(), [](const MacDisplayEntry& a, const MacDisplayEntry& b) {
            if (a.rect.is_primary != b.rect.is_primary) return a.rect.is_primary > b.rect.is_primary;
            if (a.rect.left != b.rect.left) return a.rect.left < b.rect.left;
            if (a.rect.top != b.rect.top) return a.rect.top < b.rect.top;
            return a.display_id < b.display_id;
        });

        for (size_t i = 0; i < built.size(); ++i) {
            const auto& e = built[i];
            Logf("MacCap", "  sorted[%zu] (Tab %zu) id=%u primary=%d rect=(%d,%d,%ux%u)",
                 i, i + 1, static_cast<unsigned>(e.display_id), e.rect.is_primary ? 1 : 0,
                 e.rect.left, e.rect.top, e.rect.width, e.rect.height);
        }

        {
            std::lock_guard<std::mutex> lk(disp_mtx);
            displays = std::move(built);
            cached_excluded = excl;
        }
        return true;
    }

    // Stop the old SCStream cleanly (bounded 400ms wait) before starting a new SCStream so
    // ScreenCaptureKit never races two concurrent capture streams in the same process.
    void StopStreamBounded() {
        SCStream* oldStream = stream;
        OpenRemoteSCStreamOutput* oldOutput = output;
        stream = nil;
        output = nil;
        queue = nil;

        {
            std::lock_guard<std::mutex> lk(box.mtx);
            box.bgra.clear();
            box.width = 0;
            box.height = 0;
            box.generation++;
            last_seq = box.seq;
        }

        if (oldStream) {
            if (oldOutput) oldOutput.frameBox = nullptr;
            uint64_t t0 = NowUs();
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [oldStream stopCaptureWithCompletionHandler:^(NSError* _Nullable err) {
                (void)oldOutput;
                if (err) {
                    openremote::Logf("MacCap", "stopCapture err=%s", err.localizedDescription.UTF8String);
                }
                dispatch_semaphore_signal(sem);
            }];
            long waited = dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 400 * NSEC_PER_MSEC));
            Logf("MacCap", "StopStreamBounded done in %.1f ms (timed_out=%d)",
                 static_cast<double>(NowUs() - t0) / 1000.0, waited != 0 ? 1 : 0);
        }
    }

    bool StartStreamForIndex(
        int requested_index,
        int& out_index,
        uint32_t& out_w,
        uint32_t& out_h,
        DisplayRect& out_rect)
    {
        MacDisplayEntry chosen{};
        NSArray<SCWindow*>* excl = nil;
        int chosenIdx = 0;
        {
            std::lock_guard<std::mutex> lk(disp_mtx);
            if (displays.empty()) return false;
            chosenIdx = (requested_index >= 0 && static_cast<size_t>(requested_index) < displays.size())
                ? requested_index : 0;
            chosen = displays[static_cast<size_t>(chosenIdx)];
            excl = cached_excluded;
        }
        if (!chosen.sc_display) return false;

        uint32_t cap_w = 0, cap_h = 0;
        ComputeCappedCaptureSize(static_cast<uint32_t>(chosen.sc_display.width),
                                 static_cast<uint32_t>(chosen.sc_display.height),
                                 cap_w, cap_h);
        if (cap_w == 0 || cap_h == 0) return false;

        StopStreamBounded();

        uint32_t gen = 0;
        {
            std::lock_guard<std::mutex> lk(box.mtx);
            gen = box.generation;
        }

        SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:chosen.sc_display
                                                          excludingWindows:(excl ? excl : @[])];
        SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
        cfg.width = cap_w;
        cfg.height = cap_h;
        cfg.pixelFormat = kCVPixelFormatType_32BGRA;
        cfg.minimumFrameInterval = CMTimeMake(1, 60);
        cfg.showsCursor = NO;
        cfg.queueDepth = 1;

        dispatch_queue_t q = dispatch_queue_create("com.openremote.screencapture", DISPATCH_QUEUE_SERIAL);
        OpenRemoteSCStreamOutput* out = [[OpenRemoteSCStreamOutput alloc] init];
        out.frameBox = &box;
        out.expectedGeneration = gen;
        out.targetDisplayId = static_cast<uint32_t>(chosen.display_id);
        out.loggedFirstFrame = NO;
        SCStream* st = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:nil];

        NSError* addErr = nil;
        if (![st addStreamOutput:out type:SCStreamOutputTypeScreen sampleHandlerQueue:q error:&addErr]) {
            Logf("MacCap", "addStreamOutput failed idx=%d id=%u err=%s",
                 chosenIdx, static_cast<unsigned>(chosen.display_id),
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
            Logf("MacCap", "startCapture FAILED idx=%d id=%u err=%s",
                 chosenIdx, static_cast<unsigned>(chosen.display_id),
                 startErr ? startErr.localizedDescription.UTF8String : "timeout");
            return false;
        }

        stream = st;
        output = out;
        queue = q;

        out_index = chosenIdx;
        out_w = cap_w;
        out_h = cap_h;

        // Refresh bounds from CGDisplayBounds(chosen.display_id) right at start so mouse & video are 100% locked
        CGRect bounds = CGDisplayBounds(chosen.display_id);
        out_rect.left = static_cast<int32_t>(bounds.origin.x);
        out_rect.top = static_cast<int32_t>(bounds.origin.y);
        out_rect.width = static_cast<uint32_t>(bounds.size.width);
        out_rect.height = static_cast<uint32_t>(bounds.size.height);
        out_rect.is_primary = (chosen.display_id == CGMainDisplayID());

        Logf("MacCap", "StartStream OK req=%d -> idx=%d (Tab %d) id=%u gen=%u cap=%ux%u rect=(%d,%d,%ux%u) start_ms=%.1f",
             requested_index, chosenIdx, chosenIdx + 1, static_cast<unsigned>(chosen.display_id),
             gen, cap_w, cap_h, out_rect.left, out_rect.top, out_rect.width, out_rect.height,
             static_cast<double>(NowUs() - t0) / 1000.0);
        return true;
    }
};

MacScreenCapturer::MacScreenCapturer() : impl_(new Impl()) {}
MacScreenCapturer::~MacScreenCapturer() {
    Shutdown();
    delete impl_;
}

std::vector<DisplayRect> MacScreenCapturer::EnumerateDisplays() const {
    // Always return the EXACT same filtered & sorted display list used by StartStreamForIndex()!
    std::vector<DisplayRect> out;
    if (impl_) {
        std::lock_guard<std::mutex> lk(impl_->disp_mtx);
        out.reserve(impl_->displays.size());
        for (const auto& d : impl_->displays) {
            out.push_back(d.rect);
        }
    }
    if (!out.empty()) return out;

    // Fallback before Initialize()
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

    if (!impl_->RefreshShareableCache()) return false;
    return impl_->StartStreamForIndex(output_index, output_index_, width_, height_, active_rect_);
}

bool MacScreenCapturer::SwitchOutput(int output_index) {
    bool empty = false;
    {
        std::lock_guard<std::mutex> lk(impl_->disp_mtx);
        empty = impl_->displays.empty();
    }
    if (empty) {
        impl_->RefreshShareableCache();
    }
    if (impl_->StartStreamForIndex(output_index, output_index_, width_, height_, active_rect_)) {
        return true;
    }
    Logf("MacCap", "SwitchOutput(%d) failed on cached displays; refreshing shareable cache and retrying", output_index);
    if (impl_->RefreshShareableCache()) {
        return impl_->StartStreamForIndex(output_index, output_index_, width_, height_, active_rect_);
    }
    return false;
}

void MacScreenCapturer::Shutdown() {
    if (impl_ && impl_->stream) {
        if (impl_->output) impl_->output.frameBox = nullptr;
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        [impl_->stream stopCaptureWithCompletionHandler:^(NSError* _Nullable) {
            dispatch_semaphore_signal(sem);
        }];
        dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC));
        impl_->stream = nil;
        impl_->output = nil;
        impl_->queue = nil;
    }
    if (impl_) {
        std::lock_guard<std::mutex> lk(impl_->box.mtx);
        impl_->box.bgra.clear();
        impl_->box.width = 0;
        impl_->box.height = 0;
        impl_->box.generation++;
        impl_->last_seq = impl_->box.seq;
    }
    width_ = 0;
    height_ = 0;
}

bool MacScreenCapturer::Capture(CapturedFrame& out_frame, int timeout_ms, bool force_frame) {
    if (!impl_ || !impl_->stream) return false;

    std::unique_lock<std::mutex> lk(impl_->box.mtx);
    bool got_new = impl_->box.cv.wait_for(
        lk, std::chrono::milliseconds(timeout_ms > 0 ? timeout_ms : 16),
        [&]() { return impl_->box.seq > impl_->last_seq; });

    if (!got_new && (!force_frame || impl_->box.bgra.empty())) {
        out_frame.changed = false;
        return false;
    }
    if (impl_->box.bgra.empty()) return false;

    impl_->last_seq = impl_->box.seq;
    width_ = impl_->box.width;
    height_ = impl_->box.height;
    out_frame.width = impl_->box.width;
    out_frame.height = impl_->box.height;
    out_frame.stride = impl_->box.width * 4;
    out_frame.capture_ts_us = impl_->box.ts_us;
    out_frame.changed = got_new;
    out_frame.bgra = impl_->box.bgra;
    return true;
}

} // namespace openremote
