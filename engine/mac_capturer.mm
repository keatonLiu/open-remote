#include "mac_capturer.h"

#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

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
    uint32_t generation = 0; // Incremented on display switch to reject in-flight old-display callbacks!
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
        // Drop any stale in-flight callback belonging to a previous display before hot-swap finished
        if (self.frameBox->generation == self.expectedGeneration) {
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

struct MacScreenCapturer::Impl {
    SCStream* stream = nil;
    OpenRemoteSCStreamOutput* output = nil;
    dispatch_queue_t queue = nil;
    NSArray<SCDisplay*>* cached_displays = nil;
    NSArray<SCWindow*>* cached_excluded = nil;
    SharedFrameBox box;
    uint64_t last_seq = 0;

    bool RefreshShareableCache() {
        __block NSArray<SCDisplay*>* disps = nil;
        __block NSArray<SCWindow*>* excl = @[];
        dispatch_semaphore_t sem = dispatch_semaphore_create(0);

        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* _Nullable content, NSError* _Nullable error) {
            if (!error && content && content.displays.count > 0) {
                disps = content.displays;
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
        if (!disps || disps.count == 0) return false;
        cached_displays = disps;
        cached_excluded = excl;
        return true;
    }
};

MacScreenCapturer::MacScreenCapturer() : impl_(new Impl()) {}
MacScreenCapturer::~MacScreenCapturer() {
    Shutdown();
    delete impl_;
}

std::vector<DisplayRect> MacScreenCapturer::EnumerateDisplays() const {
    std::vector<DisplayRect> out;
    CGDirectDisplayID ids[8]{};
    uint32_t count = 0;
    CGDirectDisplayID main_id = CGMainDisplayID();
    if (CGGetActiveDisplayList(8, ids, &count) == kCGErrorSuccess) {
        for (uint32_t i = 0; i < count; ++i) {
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

static SCDisplay* FindSCDisplayForIndex(NSArray<SCDisplay*>* displays, int output_index, int& out_chosen_idx) {
    if (!displays || displays.count == 0) return nil;

    // Match strictly against CGGetActiveDisplayList order so EnumerateDisplays(), SwitchOutput(),
    // and CGDisplayBounds() for mouse injection ALWAYS refer to the exact same physical display!
    CGDirectDisplayID ids[8]{};
    uint32_t count = 0;
    if (CGGetActiveDisplayList(8, ids, &count) == kCGErrorSuccess && count > 0) {
        int clamped = (output_index >= 0 && static_cast<uint32_t>(output_index) < count) ? output_index : 0;
        CGDirectDisplayID target_id = ids[clamped];
        for (SCDisplay* d in displays) {
            if (d.displayID == target_id) {
                out_chosen_idx = clamped;
                return d;
            }
        }
    }

    NSUInteger idx = (output_index >= 0 && static_cast<NSUInteger>(output_index) < displays.count)
        ? static_cast<NSUInteger>(output_index) : 0;
    out_chosen_idx = static_cast<int>(idx);
    return displays[idx];
}

bool MacScreenCapturer::Initialize(int output_index) {
    Shutdown();

    if (!CGPreflightScreenCaptureAccess()) {
        CGRequestScreenCaptureAccess();
    }

    if (!impl_->RefreshShareableCache()) return false;

    int chosenIdx = 0;
    SCDisplay* targetDisplay = FindSCDisplayForIndex(impl_->cached_displays, output_index, chosenIdx);
    if (!targetDisplay) return false;

    output_index_ = chosenIdx;
    // Always use CGDisplayBounds(displayID) so active_rect_ is 100% identical to CGEventCreateMouseEvent space!
    CGRect bounds = CGDisplayBounds(targetDisplay.displayID);
    active_rect_.left = static_cast<int32_t>(bounds.origin.x);
    active_rect_.top = static_cast<int32_t>(bounds.origin.y);
    active_rect_.width = static_cast<uint32_t>(bounds.size.width);
    active_rect_.height = static_cast<uint32_t>(bounds.size.height);
    active_rect_.is_primary = (targetDisplay.displayID == CGMainDisplayID());

    ComputeCappedCaptureSize(static_cast<uint32_t>(targetDisplay.width),
                             static_cast<uint32_t>(targetDisplay.height),
                             width_, height_);
    if (width_ == 0 || height_ == 0) return false;

    SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:targetDisplay excludingWindows:impl_->cached_excluded];
    SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
    cfg.width = width_;
    cfg.height = height_;
    cfg.pixelFormat = kCVPixelFormatType_32BGRA;
    cfg.minimumFrameInterval = CMTimeMake(1, 60);
    cfg.showsCursor = NO;
    cfg.queueDepth = 1;

    uint32_t gen = 0;
    {
        std::lock_guard<std::mutex> lk(impl_->box.mtx);
        impl_->box.bgra.clear();
        impl_->box.width = 0;
        impl_->box.height = 0;
        impl_->box.generation++;
        gen = impl_->box.generation;
        impl_->last_seq = impl_->box.seq;
    }

    impl_->queue = dispatch_queue_create("com.openremote.screencapture", DISPATCH_QUEUE_SERIAL);
    impl_->output = [[OpenRemoteSCStreamOutput alloc] init];
    impl_->output.frameBox = &impl_->box;
    impl_->output.expectedGeneration = gen;
    impl_->stream = [[SCStream alloc] initWithFilter:filter configuration:cfg delegate:nil];

    NSError* addErr = nil;
    if (![impl_->stream addStreamOutput:impl_->output type:SCStreamOutputTypeScreen sampleHandlerQueue:impl_->queue error:&addErr]) {
        Shutdown();
        return false;
    }

    __block BOOL started = NO;
    dispatch_semaphore_t startSem = dispatch_semaphore_create(0);
    [impl_->stream startCaptureWithCompletionHandler:^(NSError* _Nullable err) {
        started = (err == nil);
        dispatch_semaphore_signal(startSem);
    }];
    dispatch_semaphore_wait(startSem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));

    if (!started) {
        Shutdown();
        return false;
    }
    return true;
}

bool MacScreenCapturer::SwitchOutput(int output_index) {
    // Fast-path (~15-30ms): hot-swap SCStream's SCContentFilter & SCStreamConfiguration in-place
    // without tearing down or restarting the stream!
    if (impl_ && impl_->stream && impl_->output) {
        if (!impl_->cached_displays || impl_->cached_displays.count == 0 || output_index == output_index_) {
            impl_->RefreshShareableCache();
        }
        int chosenIdx = 0;
        SCDisplay* targetDisplay = FindSCDisplayForIndex(impl_->cached_displays, output_index, chosenIdx);
        if (targetDisplay) {
            uint32_t new_w = 0, new_h = 0;
            ComputeCappedCaptureSize(static_cast<uint32_t>(targetDisplay.width),
                                     static_cast<uint32_t>(targetDisplay.height),
                                     new_w, new_h);
            if (new_w > 0 && new_h > 0) {
                // Bump generation & clear old frame BEFORE updating filter so old-display frames are discarded
                uint32_t next_gen = 0;
                {
                    std::lock_guard<std::mutex> lk(impl_->box.mtx);
                    impl_->box.bgra.clear();
                    impl_->box.width = 0;
                    impl_->box.height = 0;
                    impl_->box.generation++;
                    next_gen = impl_->box.generation;
                    impl_->last_seq = impl_->box.seq;
                }

                SCContentFilter* newFilter = [[SCContentFilter alloc] initWithDisplay:targetDisplay
                                                                     excludingWindows:(impl_->cached_excluded ? impl_->cached_excluded : @[])];
                SCStreamConfiguration* newCfg = [[SCStreamConfiguration alloc] init];
                newCfg.width = new_w;
                newCfg.height = new_h;
                newCfg.pixelFormat = kCVPixelFormatType_32BGRA;
                newCfg.minimumFrameInterval = CMTimeMake(1, 60);
                newCfg.showsCursor = NO;
                newCfg.queueDepth = 1;

                __block BOOL ok1 = NO;
                dispatch_semaphore_t sem1 = dispatch_semaphore_create(0);
                [impl_->stream updateContentFilter:newFilter completionHandler:^(NSError* _Nullable err) {
                    ok1 = (err == nil);
                    dispatch_semaphore_signal(sem1);
                }];
                dispatch_semaphore_wait(sem1, dispatch_time(DISPATCH_TIME_NOW, 1500 * NSEC_PER_MSEC));

                __block BOOL ok2 = NO;
                if (ok1) {
                    dispatch_semaphore_t sem2 = dispatch_semaphore_create(0);
                    [impl_->stream updateConfiguration:newCfg completionHandler:^(NSError* _Nullable err) {
                        ok2 = (err == nil);
                        dispatch_semaphore_signal(sem2);
                    }];
                    dispatch_semaphore_wait(sem2, dispatch_time(DISPATCH_TIME_NOW, 1500 * NSEC_PER_MSEC));
                }

                if (ok1 && ok2) {
                    output_index_ = chosenIdx;
                    width_ = new_w;
                    height_ = new_h;
                    CGRect bounds = CGDisplayBounds(targetDisplay.displayID);
                    active_rect_.left = static_cast<int32_t>(bounds.origin.x);
                    active_rect_.top = static_cast<int32_t>(bounds.origin.y);
                    active_rect_.width = static_cast<uint32_t>(bounds.size.width);
                    active_rect_.height = static_cast<uint32_t>(bounds.size.height);
                    active_rect_.is_primary = (targetDisplay.displayID == CGMainDisplayID());
                    impl_->output.expectedGeneration = next_gen;
                    return true;
                }
            }
        }
    }

    // Fallback to full re-init if hot-swap wasn't possible (e.g. display topology changed)
    return Initialize(output_index);
}

void MacScreenCapturer::Shutdown() {
    if (impl_ && impl_->stream) {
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
