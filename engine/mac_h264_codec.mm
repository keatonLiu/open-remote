#include "mac_h264_codec.h"

#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>
#import <dispatch/dispatch.h>
#include <dlfcn.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>

namespace openremote {

namespace {

constexpr uint8_t kStartCode[4] = {0x00, 0x00, 0x00, 0x01};

struct NalUnit {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    uint8_t type = 0;
};

std::vector<NalUnit> SplitAnnexB(const uint8_t* data, size_t len, bool is_hevc) {
    std::vector<size_t> starts;
    std::vector<size_t> sc_lens;
    for (size_t i = 0; i + 3 < len; ++i) {
        if (data[i] == 0 && data[i + 1] == 0) {
            if (data[i + 2] == 1) {
                starts.push_back(i);
                sc_lens.push_back(3);
                i += 2;
            } else if (i + 3 < len && data[i + 2] == 0 && data[i + 3] == 1) {
                starts.push_back(i);
                sc_lens.push_back(4);
                i += 3;
            }
        }
    }
    std::vector<NalUnit> out;
    for (size_t k = 0; k < starts.size(); ++k) {
        size_t nal_start = starts[k] + sc_lens[k];
        size_t nal_end = (k + 1 < starts.size()) ? starts[k + 1] : len;
        if (nal_end > nal_start) {
            NalUnit u;
            u.ptr = data + nal_start;
            u.len = nal_end - nal_start;
            u.type = is_hevc ? ((u.ptr[0] >> 1) & 0x3F) : (u.ptr[0] & 0x1F);
            out.push_back(u);
        }
    }
    return out;
}

} // namespace

// ======================= MacH264Encoder =======================

struct MacH264Encoder::Impl {
    VTCompressionSessionRef session = nullptr;
    VTPixelTransferSessionRef scaler = nullptr; // only when the picture and the encoder differ in size
    CVPixelBufferPoolRef scaled_pool = nullptr;
    bool is_hevc = false;
    std::vector<uint8_t> out_buf;
    bool out_kf = false;
    bool got_frame = false;

    static void OutputCallback(void* outputCallbackRefCon,
                               void* /*sourceFrameRefCon*/,
                               OSStatus status,
                               VTEncodeInfoFlags /*infoFlags*/,
                               CMSampleBufferRef sampleBuffer) {
        if (status != noErr || !sampleBuffer || !CMSampleBufferDataIsReady(sampleBuffer)) return;
        auto* self = reinterpret_cast<Impl*>(outputCallbackRefCon);
        self->out_buf.clear();
        self->out_kf = false;

        bool is_kf = false;
        CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
        if (attachments && CFArrayGetCount(attachments) > 0) {
            CFDictionaryRef dict = reinterpret_cast<CFDictionaryRef>(CFArrayGetValueAtIndex(attachments, 0));
            is_kf = !CFDictionaryContainsKey(dict, kCMSampleAttachmentKey_NotSync);
        }
        self->out_kf = is_kf;

        // Prepend VPS/SPS/PPS (HEVC) or SPS/PPS (H.264) in Annex-B format on keyframes
        if (is_kf) {
            CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sampleBuffer);
            if (fmt) {
                size_t param_count = 0;
                if (self->is_hevc) {
                    if (@available(macOS 10.13, *)) {
                        CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, 0, nullptr, nullptr, &param_count, nullptr);
                        for (size_t i = 0; i < param_count; ++i) {
                            const uint8_t* pset = nullptr;
                            size_t psize = 0;
                            if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, i, &pset, &psize, nullptr, nullptr) == noErr && pset && psize > 0) {
                                self->out_buf.insert(self->out_buf.end(), kStartCode, kStartCode + 4);
                                self->out_buf.insert(self->out_buf.end(), pset, pset + psize);
                            }
                        }
                    }
                } else {
                    CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, nullptr, nullptr, &param_count, nullptr);
                    for (size_t i = 0; i < param_count; ++i) {
                        const uint8_t* pset = nullptr;
                        size_t psize = 0;
                        if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, i, &pset, &psize, nullptr, nullptr) == noErr && pset && psize > 0) {
                            self->out_buf.insert(self->out_buf.end(), kStartCode, kStartCode + 4);
                            self->out_buf.insert(self->out_buf.end(), pset, pset + psize);
                        }
                    }
                }
            }
        }

        // Convert AVCC length-prefixed NALs to Annex-B
        CMBlockBufferRef bb = CMSampleBufferGetDataBuffer(sampleBuffer);
        if (!bb) return;
        size_t total_len = 0;
        char* data_ptr = nullptr;
        if (CMBlockBufferGetDataPointer(bb, 0, nullptr, &total_len, &data_ptr) != noErr || !data_ptr) return;

        size_t offset = 0;
        while (offset + 4 <= total_len) {
            uint32_t nal_len = 0;
            std::memcpy(&nal_len, data_ptr + offset, 4);
            nal_len = CFSwapInt32BigToHost(nal_len);
            offset += 4;
            if (nal_len == 0 || offset + nal_len > total_len) break;
            self->out_buf.insert(self->out_buf.end(), kStartCode, kStartCode + 4);
            const uint8_t* np = reinterpret_cast<const uint8_t*>(data_ptr + offset);
            self->out_buf.insert(self->out_buf.end(), np, np + nal_len);
            offset += nal_len;
        }
        self->got_frame = !self->out_buf.empty();
    }
};

MacH264Encoder::MacH264Encoder() : impl_(new Impl()) {}
MacH264Encoder::~MacH264Encoder() {
    Shutdown();
    delete impl_;
}

void MacH264Encoder::Shutdown() {
    if (impl_ && impl_->session) {
        VTCompressionSessionInvalidate(impl_->session);
        CFRelease(impl_->session);
        impl_->session = nullptr;
    }
    if (impl_ && impl_->scaler) {
        VTPixelTransferSessionInvalidate(impl_->scaler);
        CFRelease(impl_->scaler);
        impl_->scaler = nullptr;
    }
    if (impl_ && impl_->scaled_pool) {
        CVPixelBufferPoolRelease(impl_->scaled_pool);
        impl_->scaled_pool = nullptr;
    }
    width_ = 0;
    height_ = 0;
}

bool MacH264Encoder::Initialize(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrate_kbps, uint8_t codec_type) {
    Shutdown();
    width_ = (width & ~1u);
    height_ = (height & ~1u);
    if (width_ < 64 || height_ < 64) return false;
    fps_ = std::clamp<uint32_t>(fps, 10, 120);
    bitrate_kbps_ = std::clamp<uint32_t>(bitrate_kbps, 500, 80000);
    codec_type_ = (codec_type == 2) ? 2 : 1;
    impl_->is_hevc = (codec_type_ == 2);

    // "Low latency" rate control is the slower one here: measured on an M4 Pro with a 3456x2234 desktop sliding by, it
    // takes 23 ms a picture (40 a second at most, and 13 at 8 Mbps, where it skips the rest). The normal one with the
    // frame rate hint below takes 10 ms. So it is only the fallback.
    auto create = [&](bool hevc, bool low_latency) {
        const void* keys[] = {kVTVideoEncoderSpecification_EnableLowLatencyRateControl};
        const void* vals[] = {kCFBooleanTrue};
        CFDictionaryRef spec = low_latency
            ? CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
                                 &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks)
            : nullptr;
        OSStatus err = VTCompressionSessionCreate(
            kCFAllocatorDefault, static_cast<int32_t>(width_), static_cast<int32_t>(height_),
            hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264, spec, nullptr, kCFAllocatorDefault,
            &Impl::OutputCallback, impl_, &impl_->session);
        if (spec) CFRelease(spec);
        if (err != noErr) impl_->session = nullptr;
        if (!impl_->session) return false;
        impl_->is_hevc = hevc;
        codec_type_ = hevc ? 2 : 1;
        low_latency_rc_ = low_latency;
        return true;
    };
    const bool want_hevc = impl_->is_hevc;
    if (!create(want_hevc, false) && !create(want_hevc, true) &&
        !(want_hevc && (create(false, false) || create(false, true)))) {
        return false;
    }

    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue);
    if (impl_->is_hevc) {
        VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_HEVC_Main_AutoLevel);
    } else {
        // High Profile (CABAC + 8x8 DCT) with AllowFrameReordering=false gives ~30% sharper text at identical bitrate
        VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_High_AutoLevel);
        VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_H264EntropyMode, kVTH264EntropyMode_CABAC);
    }

    // Tag BT.709 primaries + sRGB transfer (NEVER Apple's 1.96 ITU_R_709_2 gamma which lifts blacks/washes out!)
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_709_2);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_sRGB);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2);

    int32_t max_delay = 0;
    CFNumberRef delayRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &max_delay);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_MaxFrameDelayCount, delayRef);
    CFRelease(delayRef);

    // Only when asked for (first picture, lost data): a key picture every few seconds is a hitch every few seconds
    int32_t gop = 10000000;
    CFNumberRef gopRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &gop);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_MaxKeyFrameInterval, gopRef);
    CFRelease(gopRef);

    int32_t fps_i = static_cast<int32_t>(fps_);
    CFNumberRef fpsRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fps_i);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_ExpectedFrameRate, fpsRef);
    CFRelease(fpsRef);

    // macOS 15: as if up to 144 pictures a second were to come. The encoder then runs at the speed for that instead of
    // just fast enough for the average, and each picture is ready sooner.
    if (const auto* key = static_cast<const CFStringRef*>(dlsym(RTLD_DEFAULT, "kVTCompressionPropertyKey_MaximumRealTimeFrameRate"))) {
        int32_t max_fps = 144;
        CFNumberRef maxRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &max_fps);
        VTSessionSetProperty(impl_->session, *key, maxRef);
        CFRelease(maxRef);
    }

    SetDynamicRate(bitrate_kbps_, 0);
    VTCompressionSessionPrepareToEncodeFrames(impl_->session);
    return true;
}

void MacH264Encoder::UpdateBitrate(uint32_t bitrate_kbps) {
    SetDynamicRate(bitrate_kbps, 0);
}

void MacH264Encoder::SetDynamicRate(uint32_t bitrate_kbps, uint32_t quality_0_100) {
    bitrate_kbps_ = std::clamp<uint32_t>(bitrate_kbps, 500, 80000);
    if (!impl_ || !impl_->session) return;

    // Once the picture stands still (see RemoteHost::StreamLoop) the encoder may spend more on each pass, or a page of
    // text stays soft for a second. The host leaves so much time between the passes that the link carries them.
    const bool still = quality_0_100 >= 88;
    const double real_bps = bitrate_kbps_ * 1000.0;
    int32_t bps = static_cast<int32_t>(real_bps * (still ? 4.0 : 1.0));
    CFNumberRef bpsRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &bps);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_AverageBitRate, bpsRef);
    CFRelease(bpsRef);

    // A second, not less: with a shorter window the encoder skips pictures after a big change
    double window_sec = 1.0;
    double bytes_per_window = (real_bps / 8.0) * window_sec * 1.5 * (still ? 8.0 : 1.0);
    CFNumberRef bytesRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &bytes_per_window);
    CFNumberRef secRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &window_sec);
    const void* lims[2] = {bytesRef, secRef};
    CFArrayRef limArr = CFArrayCreate(kCFAllocatorDefault, lims, 2, &kCFTypeArrayCallBacks);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_DataRateLimits, limArr);
    CFRelease(limArr);
    CFRelease(bytesRef);
    CFRelease(secRef);
}

bool MacH264Encoder::EncodePixelBuffer(
    void* pixel_buffer,
    bool force_keyframe,
    std::vector<uint8_t>& out_annexb,
    bool& out_is_keyframe)
{
    if (!impl_ || !impl_->session || !pixel_buffer) return false;
    auto pb = static_cast<CVPixelBufferRef>(pixel_buffer);
    CVPixelBufferRef scaled = nullptr;
    if (CVPixelBufferGetWidth(pb) != width_ || CVPixelBufferGetHeight(pb) != height_) {
        if (!impl_->scaler) {
            if (VTPixelTransferSessionCreate(kCFAllocatorDefault, &impl_->scaler) != noErr) return false;
            VTSessionSetProperty(impl_->scaler, kVTPixelTransferPropertyKey_ScalingMode, kVTScalingMode_Normal);
        }
        if (!impl_->scaled_pool) {
            int32_t fmt = static_cast<int32_t>(kCVPixelFormatType_420YpCbCr8BiPlanarFullRange);
            int32_t pw = static_cast<int32_t>(width_);
            int32_t ph = static_cast<int32_t>(height_);
            CFNumberRef nums[] = {CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fmt),
                                  CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pw),
                                  CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &ph)};
            CFDictionaryRef surface = CFDictionaryCreate(kCFAllocatorDefault, nullptr, nullptr, 0,
                                                         &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            const void* keys[] = {kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey,
                                  kCVPixelBufferIOSurfacePropertiesKey};
            const void* vals[] = {nums[0], nums[1], nums[2], surface};
            CFDictionaryRef attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 4,
                                                       &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            CVPixelBufferPoolCreate(kCFAllocatorDefault, nullptr, attrs, &impl_->scaled_pool);
            CFRelease(attrs);
            CFRelease(surface);
            for (CFNumberRef n : nums) CFRelease(n);
            if (!impl_->scaled_pool) return false;
        }
        if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, impl_->scaled_pool, &scaled) != kCVReturnSuccess ||
            !scaled) {
            return false;
        }
        if (VTPixelTransferSessionTransferImage(impl_->scaler, pb, scaled) != noErr) {
            CVPixelBufferRelease(scaled);
            return false;
        }
        pb = scaled;
    }

    // Tag 420f Full-Range BT.709 / sRGB explicitly so HEVC/H.264 VUI writes video_full_range_flag=1
    CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_sRGB, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);

    CFDictionaryRef props = nullptr;
    if (force_keyframe) {
        const void* keys[] = {kVTEncodeFrameOptionKey_ForceKeyFrame};
        const void* vals[] = {kCFBooleanTrue};
        props = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
                                   &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    }

    impl_->got_frame = false;
    // Real time, not a frame count: the rate control must know how much time each frame has to be sent
    const int64_t now_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    last_pts_us_ = std::max(last_pts_us_ + 1000, now_us);
    CMTime pts = CMTimeMake(last_pts_us_, 1000000);
    CMTime dur = CMTimeMake(1, static_cast<int32_t>(fps_));
    OSStatus st = VTCompressionSessionEncodeFrame(impl_->session, pb, pts, dur, props, nullptr, nullptr);
    if (props) CFRelease(props);
    if (scaled) CVPixelBufferRelease(scaled);
    if (st != noErr) return false;

    VTCompressionSessionCompleteFrames(impl_->session, pts);
    if (!impl_->got_frame) return false;

    out_annexb = impl_->out_buf;
    out_is_keyframe = impl_->out_kf;
    return true;
}

// ======================= MacH264Decoder =======================

struct MacH264Decoder::Impl {
    VTDecompressionSessionRef session = nullptr;
    CMVideoFormatDescriptionRef fmt = nullptr;
    bool is_hevc = false;
    std::vector<uint8_t> vps;
    std::vector<uint8_t> sps;
    std::vector<uint8_t> pps;

    std::vector<uint8_t> out_bgra;
    uint32_t out_w = 0;
    uint32_t out_h = 0;
    bool got_frame = false;

    void ResetSession() {
        if (session) {
            VTDecompressionSessionInvalidate(session);
            CFRelease(session);
            session = nullptr;
        }
        if (fmt) {
            CFRelease(fmt);
            fmt = nullptr;
        }
    }

    static void DecodeCallback(void* decompressionOutputRefCon,
                               void* /*sourceFrameRefCon*/,
                               OSStatus status,
                               VTDecodeInfoFlags /*infoFlags*/,
                               CVImageBufferRef imageBuffer,
                               CMTime /*pts*/,
                               CMTime /*dur*/) {
        if (status != noErr || !imageBuffer) return;
        auto* self = reinterpret_cast<Impl*>(decompressionOutputRefCon);
        CVPixelBufferLockBaseAddress(imageBuffer, kCVPixelBufferLock_ReadOnly);
        uint32_t w = static_cast<uint32_t>(CVPixelBufferGetWidth(imageBuffer));
        uint32_t h = static_cast<uint32_t>(CVPixelBufferGetHeight(imageBuffer));
        size_t stride = CVPixelBufferGetBytesPerRow(imageBuffer);
        const uint8_t* src = reinterpret_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(imageBuffer));
        if (src && w > 0 && h > 0) {
            self->out_w = w;
            self->out_h = h;
            self->out_bgra.resize(static_cast<size_t>(w) * h * 4);
            size_t row = static_cast<size_t>(w) * 4;
            for (uint32_t y = 0; y < h; ++y) {
                std::memcpy(self->out_bgra.data() + y * row, src + y * stride, row);
            }
            self->got_frame = true;
        }
        CVPixelBufferUnlockBaseAddress(imageBuffer, kCVPixelBufferLock_ReadOnly);
    }

    bool EnsureSession() {
        if (session && fmt) return true;
        if (is_hevc) {
            if (vps.empty() || sps.empty() || pps.empty()) return false;
            if (@available(macOS 10.13, *)) {
                const uint8_t* param_ptrs[3] = {vps.data(), sps.data(), pps.data()};
                size_t param_sizes[3] = {vps.size(), sps.size(), pps.size()};
                if (CMVideoFormatDescriptionCreateFromHEVCParameterSets(
                        kCFAllocatorDefault, 3, param_ptrs, param_sizes, 4, nullptr, &fmt) != noErr || !fmt) {
                    return false;
                }
            } else {
                return false;
            }
        } else {
            if (sps.empty() || pps.empty()) return false;
            const uint8_t* param_ptrs[2] = {sps.data(), pps.data()};
            size_t param_sizes[2] = {sps.size(), pps.size()};
            if (CMVideoFormatDescriptionCreateFromH264ParameterSets(
                    kCFAllocatorDefault, 2, param_ptrs, param_sizes, 4, &fmt) != noErr || !fmt) {
                return false;
            }
        }

        uint32_t pix_fmt = kCVPixelFormatType_32BGRA;
        CFNumberRef pfNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pix_fmt);
        const void* keys[] = {kCVPixelBufferPixelFormatTypeKey};
        const void* vals[] = {pfNum};
        CFDictionaryRef dst_attrs = CFDictionaryCreate(
            kCFAllocatorDefault, keys, vals, 1,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFRelease(pfNum);

        VTDecompressionOutputCallbackRecord cb{};
        cb.decompressionOutputCallback = &Impl::DecodeCallback;
        cb.decompressionOutputRefCon = this;

        OSStatus st = VTDecompressionSessionCreate(
            kCFAllocatorDefault, fmt, nullptr, dst_attrs, &cb, &session);
        CFRelease(dst_attrs);
        if (st == noErr && session) {
            VTSessionSetProperty(session, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
            return true;
        }
        return false;
    }
};

MacH264Decoder::MacH264Decoder() : impl_(new Impl()) {}
MacH264Decoder::~MacH264Decoder() {
    Shutdown();
    delete impl_;
}

bool MacH264Decoder::Initialize(uint32_t /*init_width*/, uint32_t /*init_height*/, uint8_t codec_type) {
    Shutdown();
    codec_type_ = (codec_type == 2) ? 2 : 1;
    if (impl_) impl_->is_hevc = (codec_type_ == 2);
    return true; // Session lazily initialized upon first parameter sets
}

void MacH264Decoder::Shutdown() {
    if (impl_) {
        impl_->ResetSession();
        impl_->vps.clear();
        impl_->sps.clear();
        impl_->pps.clear();
    }
}

bool MacH264Decoder::DecodeAnnexB(
    const uint8_t* data, size_t len,
    std::vector<uint8_t>& out_bgra,
    uint32_t& out_width, uint32_t& out_height,
    bool /*is_keyframe*/,
    bool /*is_full_range*/)
{
    if (!impl_ || !data || len == 0) return false;

    auto nals = SplitAnnexB(data, len, impl_->is_hevc);
    bool params_changed = false;
    std::vector<uint8_t> avcc;
    avcc.reserve(len + 32);

    for (const auto& n : nals) {
        if (impl_->is_hevc) {
            if (n.type == 32) { // VPS
                if (impl_->vps.size() != n.len || std::memcmp(impl_->vps.data(), n.ptr, n.len) != 0) {
                    impl_->vps.assign(n.ptr, n.ptr + n.len);
                    params_changed = true;
                }
            } else if (n.type == 33) { // SPS
                if (impl_->sps.size() != n.len || std::memcmp(impl_->sps.data(), n.ptr, n.len) != 0) {
                    impl_->sps.assign(n.ptr, n.ptr + n.len);
                    params_changed = true;
                }
            } else if (n.type == 34) { // PPS
                if (impl_->pps.size() != n.len || std::memcmp(impl_->pps.data(), n.ptr, n.len) != 0) {
                    impl_->pps.assign(n.ptr, n.ptr + n.len);
                    params_changed = true;
                }
            } else if (n.type <= 21) { // VCL slice (TRAIL / IDR / CRA)
                uint32_t be_len = CFSwapInt32HostToBig(static_cast<uint32_t>(n.len));
                const uint8_t* lp = reinterpret_cast<const uint8_t*>(&be_len);
                avcc.insert(avcc.end(), lp, lp + 4);
                avcc.insert(avcc.end(), n.ptr, n.ptr + n.len);
            }
        } else {
            if (n.type == 7) { // SPS
                if (impl_->sps.size() != n.len || std::memcmp(impl_->sps.data(), n.ptr, n.len) != 0) {
                    impl_->sps.assign(n.ptr, n.ptr + n.len);
                    params_changed = true;
                }
            } else if (n.type == 8) { // PPS
                if (impl_->pps.size() != n.len || std::memcmp(impl_->pps.data(), n.ptr, n.len) != 0) {
                    impl_->pps.assign(n.ptr, n.ptr + n.len);
                    params_changed = true;
                }
            } else if (n.type == 1 || n.type == 5) { // Slice / IDR
                uint32_t be_len = CFSwapInt32HostToBig(static_cast<uint32_t>(n.len));
                const uint8_t* lp = reinterpret_cast<const uint8_t*>(&be_len);
                avcc.insert(avcc.end(), lp, lp + 4);
                avcc.insert(avcc.end(), n.ptr, n.ptr + n.len);
            }
        }
    }

    if (params_changed) {
        impl_->ResetSession();
    }
    if (avcc.empty() || !impl_->EnsureSession()) return false;

    CMBlockBufferRef bb = nullptr;
    if (CMBlockBufferCreateWithMemoryBlock(
            kCFAllocatorDefault, avcc.data(), avcc.size(), kCFAllocatorNull,
            nullptr, 0, avcc.size(), 0, &bb) != kCMBlockBufferNoErr || !bb) {
        return false;
    }

    CMSampleBufferRef sb = nullptr;
    const size_t sample_size = avcc.size();
    OSStatus st = CMSampleBufferCreateReady(
        kCFAllocatorDefault, bb, impl_->fmt, 1, 0, nullptr, 1, &sample_size, &sb);
    CFRelease(bb);
    if (st != noErr || !sb) return false;

    impl_->got_frame = false;
    VTDecodeInfoFlags flags_out = 0;
    // Synchronous decode (flags = 0) for 0-buffer immediate display
    st = VTDecompressionSessionDecodeFrame(impl_->session, sb, 0, nullptr, &flags_out);
    CFRelease(sb);
    if (st != noErr || !impl_->got_frame) return false;

    out_bgra = impl_->out_bgra;
    out_width = impl_->out_w;
    out_height = impl_->out_h;
    return true;
}

} // namespace openremote
