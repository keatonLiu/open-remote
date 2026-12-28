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
    std::vector<uint8_t> bgra;
};

} // namespace

@interface OpenRemoteSCStreamOutput : NSObject <SCStreamOutput>
@property (nonatomic, assign) SharedFrameBox* frameBox;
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
    CVPixelBufferUnlockBaseAddress(imgBuf, kCVPixelBufferLock_ReadOnly);
}

@end

namespace openremote {

struct MacScreenCapturer::Impl {
    SCStream* stream = nil;
    OpenRemoteSCStreamOutput* output = nil;
    dispatch_queue_t queue = nil;
    SharedFrameBox box;
    uint64_t last_seq = 0;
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

bool MacScreenCapturer::Initialize(int output_index) {
    Shutdown();

    if (!CGPreflightScreenCaptureAccess()) {
        CGRequestScreenCaptureAccess();
    }

    __block SCDisplay* targetDisplay = nil;
    __block NSArray<SCWindow*>* excludedWins = @[];
    __block int chosenIdx = 0;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);

    [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent* _Nullable content, NSError* _Nullable error) {
        if (!error && content && content.displays.count > 0) {
            NSUInteger idx = (output_index >= 0 && static_cast<NSUInteger>(output_index) < content.displays.count)
                ? static_cast<NSUInteger>(output_index) : 0;
            targetDisplay = content.displays[idx];
            chosenIdx = static_cast<int>(idx);

            // Exclude our own Privacy Screen overlay windows from ScreenCaptureKit!
            NSMutableArray<SCWindow*>* excl = [NSMutableArray array];
            for (SCWindow* w in content.windows) {
                if (w.title && [w.title isEqualToString:@"OpenRemotePrivacyOverlay"]) {
                    [excl addObject:w];
                }
            }
            excludedWins = excl;
        }
        dispatch_semaphore_signal(sem);
    }];

    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
    if (!targetDisplay) return false;

    output_index_ = chosenIdx;
    CGRect frame = targetDisplay.frame;
    active_rect_.left = static_cast<int32_t>(frame.origin.x);
    active_rect_.top = static_cast<int32_t>(frame.origin.y);
    active_rect_.width = static_cast<uint32_t>(frame.size.width);
    active_rect_.height = static_cast<uint32_t>(frame.size.height);
    active_rect_.is_primary = (targetDisplay.displayID == CGMainDisplayID());

    // Let Apple Silicon GPU hardware scaler cap capture resolution to <=1920x1080 BEFORE CPU readback.
    // This eliminates expensive CPU downscaling on Retina displays and cuts capture latency by 10-20ms!
    uint32_t cap_w = static_cast<uint32_t>(targetDisplay.width);
    uint32_t cap_h = static_cast<uint32_t>(targetDisplay.height);
    if (cap_w > 1920) {
        cap_h = static_cast<uint32_t>((static_cast<uint64_t>(cap_h) * 1920) / cap_w);
        cap_w = 1920;
    }
    if (cap_h > 1080) {
        cap_w = static_cast<uint32_t>((static_cast<uint64_t>(cap_w) * 1080) / cap_h);
        cap_h = 1080;
    }
    cap_w &= ~1u;
    cap_h &= ~1u;
    width_ = cap_w;
    height_ = cap_h;
    if (width_ == 0 || height_ == 0) return false;

    SCContentFilter* filter = [[SCContentFilter alloc] initWithDisplay:targetDisplay excludingWindows:excludedWins];
    SCStreamConfiguration* cfg = [[SCStreamConfiguration alloc] init];
    cfg.width = width_;
    cfg.height = height_;
    cfg.pixelFormat = kCVPixelFormatType_32BGRA;
    cfg.minimumFrameInterval = CMTimeMake(1, 60);
    cfg.showsCursor = NO; // Use 0ms local hardware cursor on controller to eliminate cursor lag/ghosting
    cfg.queueDepth = 1;   // Minimum 1-frame depth to eliminate capture queue buffering lag!

    impl_->queue = dispatch_queue_create("com.openremote.screencapture", DISPATCH_QUEUE_SERIAL);
    impl_->output = [[OpenRemoteSCStreamOutput alloc] init];
    impl_->output.frameBox = &impl_->box;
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
