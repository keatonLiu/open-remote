#include "mac_h264_codec.h"

#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>
#import <dispatch/dispatch.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace openremote {

namespace {

constexpr uint8_t kStartCode[4] = {0x00, 0x00, 0x00, 0x01};

inline uint8_t ClampU8(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// Zero-gamma-shift ITU-R BT.709 Full-Range (0..255) BGRA -> NV12 (420f) converter.
// Eliminates Apple VideoToolbox's hidden BGRA->YUV 1.96-gamma washout and preserves full 0..255 black/white levels!
void BgraToNv12FullRangeBT709(
    const uint8_t* src, uint32_t sw, uint32_t sh, uint32_t sstride,
    uint8_t* y_plane, uint32_t y_stride,
    uint8_t* uv_plane, uint32_t uv_stride,
    uint32_t dw, uint32_t dh)
{
    const bool same_size = (sw == dw && sh == dh);
    const uint32_t pairs = dh >> 1;
    const uint32_t strips = (pairs >= 128) ? 4u : 1u;
    const uint32_t strip_pairs = (pairs + strips - 1) / strips;

    dispatch_apply(strips, dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^(size_t sidx) {
        uint32_t p_begin = static_cast<uint32_t>(sidx) * strip_pairs;
        uint32_t p_end = std::min(pairs, p_begin + strip_pairs);
        if (same_size) {
            for (uint32_t p = p_begin; p < p_end; ++p) {
                uint32_t y = p << 1;
                const uint8_t* row0 = src + static_cast<size_t>(y) * sstride;
                const uint8_t* row1 = src + static_cast<size_t>(y + 1) * sstride;
                uint8_t* yd0 = y_plane + static_cast<size_t>(y) * y_stride;
                uint8_t* yd1 = y_plane + static_cast<size_t>(y + 1) * y_stride;
                uint8_t* uvd = uv_plane + static_cast<size_t>(p) * uv_stride;

                for (uint32_t x = 0; x < dw; x += 2) {
                    const uint8_t* a0 = row0 + x * 4;
                    const uint8_t* a1 = a0 + 4;
                    const uint8_t* b0 = row1 + x * 4;
                    const uint8_t* b1 = b0 + 4;

                    int r0 = a0[2], g0 = a0[1], bl0 = a0[0];
                    int r1 = a1[2], g1 = a1[1], bl1 = a1[0];
                    int r2 = b0[2], g2 = b0[1], bl2 = b0[0];
                    int r3 = b1[2], g3 = b1[1], bl3 = b1[0];

                    yd0[x]     = ClampU8((54 * r0 + 183 * g0 + 19 * bl0 + 128) >> 8);
                    yd0[x + 1] = ClampU8((54 * r1 + 183 * g1 + 19 * bl1 + 128) >> 8);
                    yd1[x]     = ClampU8((54 * r2 + 183 * g2 + 19 * bl2 + 128) >> 8);
                    yd1[x + 1] = ClampU8((54 * r3 + 183 * g3 + 19 * bl3 + 128) >> 8);

                    int r = (r0 + r1 + r2 + r3 + 2) >> 2;
                    int g = (g0 + g1 + g2 + g3 + 2) >> 2;
                    int b = (bl0 + bl1 + bl2 + bl3 + 2) >> 2;
                    uvd[x]     = ClampU8(((-29 * r - 99 * g + 128 * b + 128) >> 8) + 128);
                    uvd[x + 1] = ClampU8(((128 * r - 116 * g - 12 * b + 128) >> 8) + 128);
                }
            }
        } else {
            for (uint32_t p = p_begin; p < p_end; ++p) {
                uint32_t y0 = p << 1;
                uint32_t y1 = y0 + 1;
                uint32_t sy0 = static_cast<uint32_t>((static_cast<uint64_t>(y0) * sh) / dh);
                uint32_t sy1 = static_cast<uint32_t>((static_cast<uint64_t>(y1) * sh) / dh);
                const uint8_t* row0 = src + static_cast<size_t>(sy0) * sstride;
                const uint8_t* row1 = src + static_cast<size_t>(sy1) * sstride;
                uint8_t* yd0 = y_plane + static_cast<size_t>(y0) * y_stride;
                uint8_t* yd1 = y_plane + static_cast<size_t>(y1) * y_stride;
                uint8_t* uvd = uv_plane + static_cast<size_t>(p) * uv_stride;

                for (uint32_t x = 0; x < dw; x += 2) {
                    uint32_t sx0 = static_cast<uint32_t>((static_cast<uint64_t>(x) * sw) / dw);
                    uint32_t sx1 = static_cast<uint32_t>((static_cast<uint64_t>(x + 1) * sw) / dw);
                    const uint8_t* a0 = row0 + sx0 * 4;
                    const uint8_t* a1 = row0 + sx1 * 4;
                    const uint8_t* b0 = row1 + sx0 * 4;
                    const uint8_t* b1 = row1 + sx1 * 4;

                    int r0 = a0[2], g0 = a0[1], bl0 = a0[0];
                    int r1 = a1[2], g1 = a1[1], bl1 = a1[0];
                    int r2 = b0[2], g2 = b0[1], bl2 = b0[0];
                    int r3 = b1[2], g3 = b1[1], bl3 = b1[0];

                    yd0[x]     = ClampU8((54 * r0 + 183 * g0 + 19 * bl0 + 128) >> 8);
                    yd0[x + 1] = ClampU8((54 * r1 + 183 * g1 + 19 * bl1 + 128) >> 8);
                    yd1[x]     = ClampU8((54 * r2 + 183 * g2 + 19 * bl2 + 128) >> 8);
                    yd1[x + 1] = ClampU8((54 * r3 + 183 * g3 + 19 * bl3 + 128) >> 8);

                    int r = (r0 + r1 + r2 + r3 + 2) >> 2;
                    int g = (g0 + g1 + g2 + g3 + 2) >> 2;
                    int b = (bl0 + bl1 + bl2 + bl3 + 2) >> 2;
                    uvd[x]     = ClampU8(((-29 * r - 99 * g + 128 * b + 128) >> 8) + 128);
                    uvd[x + 1] = ClampU8(((128 * r - 116 * g - 12 * b + 128) >> 8) + 128);
                }
            }
        }
    });
}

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
    CVPixelBufferPoolRef pixel_pool = nullptr;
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
    if (impl_ && impl_->pixel_pool) {
        CVPixelBufferPoolRelease(impl_->pixel_pool);
        impl_->pixel_pool = nullptr;
    }
    width_ = 0;
    height_ = 0;
    frame_index_ = 0;
}

bool MacH264Encoder::Initialize(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrate_kbps, uint8_t codec_type) {
    Shutdown();
    width_ = (width & ~1u);
    height_ = (height & ~1u);
    if (width_ < 64 || height_ < 64) return false;
    fps_ = std::max<uint32_t>(10, std::min<uint32_t>(120, fps));
    bitrate_kbps_ = std::max<uint32_t>(500, std::min<uint32_t>(80000, bitrate_kbps));
    codec_type_ = (codec_type == 2) ? 2 : 1;
    impl_->is_hevc = (codec_type_ == 2);

    CMVideoCodecType vt_codec = impl_->is_hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264;
    OSStatus st = VTCompressionSessionCreate(
        kCFAllocatorDefault,
        static_cast<int32_t>(width_),
        static_cast<int32_t>(height_),
        vt_codec,
        nullptr,
        nullptr,
        kCFAllocatorDefault,
        &Impl::OutputCallback,
        impl_,
        &impl_->session);
    if ((st != noErr || !impl_->session) && impl_->is_hevc) {
        // Automatic fallback to H.264 if hardware HEVC session creation fails
        codec_type_ = 1;
        impl_->is_hevc = false;
        st = VTCompressionSessionCreate(
            kCFAllocatorDefault,
            static_cast<int32_t>(width_),
            static_cast<int32_t>(height_),
            kCMVideoCodecType_H264,
            nullptr,
            nullptr,
            kCFAllocatorDefault,
            &Impl::OutputCallback,
            impl_,
            &impl_->session);
    }
    if (st != noErr || !impl_->session) return false;

    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
    // Keep hardware RDO quality high on Apple Silicon (~5-8ms encode, dramatically sharper desktop text!)
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanFalse);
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

    int32_t gop = static_cast<int32_t>(fps_ * 4);
    CFNumberRef gopRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &gop);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_MaxKeyFrameInterval, gopRef);
    CFRelease(gopRef);

    int32_t fps_i = static_cast<int32_t>(fps_);
    CFNumberRef fpsRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fps_i);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_ExpectedFrameRate, fpsRef);
    CFRelease(fpsRef);

    // Pre-allocate native NV12 Full-Range (420f, 0..255) CVPixelBufferPool so VideoToolbox encodes our exact
    // Y/Cb/Cr planes directly with ZERO hidden RGB->YUV gamma/range washout!
    uint32_t pix_fmt = kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
    int32_t pw = static_cast<int32_t>(width_);
    int32_t ph = static_cast<int32_t>(height_);
    CFNumberRef fmtNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pix_fmt);
    CFNumberRef wNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &pw);
    CFNumberRef hNum = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &ph);
    const void* pkeys[] = {kCVPixelBufferPixelFormatTypeKey, kCVPixelBufferWidthKey, kCVPixelBufferHeightKey};
    const void* pvals[] = {fmtNum, wNum, hNum};
    CFDictionaryRef poolAttrs = CFDictionaryCreate(
        kCFAllocatorDefault, pkeys, pvals, 3,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CVPixelBufferPoolCreate(kCFAllocatorDefault, nullptr, poolAttrs, &impl_->pixel_pool);
    CFRelease(poolAttrs);
    CFRelease(fmtNum);
    CFRelease(wNum);
    CFRelease(hNum);

    uint32_t init_q = (bitrate_kbps_ <= 4500) ? 56 : (bitrate_kbps_ <= 9000) ? 74 : (bitrate_kbps_ <= 18000) ? 86 : 94;
    SetDynamicRate(bitrate_kbps_, init_q);
    VTCompressionSessionPrepareToEncodeFrames(impl_->session);
    return true;
}

void MacH264Encoder::UpdateBitrate(uint32_t bitrate_kbps) {
    uint32_t q = (bitrate_kbps <= 4500) ? 56 : (bitrate_kbps <= 9000) ? 74 : (bitrate_kbps <= 18000) ? 86 : 94;
    SetDynamicRate(bitrate_kbps, q);
}

void MacH264Encoder::SetDynamicRate(uint32_t bitrate_kbps, uint32_t quality_0_100) {
    bitrate_kbps_ = std::max<uint32_t>(500, std::min<uint32_t>(80000, bitrate_kbps));
    if (!impl_ || !impl_->session) return;

    int32_t bps = static_cast<int32_t>(bitrate_kbps_ * 1000u);
    CFNumberRef bpsRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &bps);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_AverageBitRate, bpsRef);
    CFRelease(bpsRef);

    // Allow clean 1.6x burst headroom over 0.5s so Blu-ray 30M IDR & text-sharpening frames use full bitrate
    double bytes_per_window = (static_cast<double>(bps) / 8.0) * 0.5 * 1.6;
    double window_sec = 0.5;
    CFNumberRef bytesRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &bytes_per_window);
    CFNumberRef secRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &window_sec);
    const void* lims[2] = {bytesRef, secRef};
    CFArrayRef limArr = CFArrayCreate(kCFAllocatorDefault, lims, 2, &kCFTypeArrayCallBacks);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_DataRateLimits, limArr);
    CFRelease(limArr);
    CFRelease(bytesRef);
    CFRelease(secRef);

    float q = std::max(0.25f, std::min(0.98f, static_cast<float>(quality_0_100) / 100.0f));
    CFNumberRef qRef = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat32Type, &q);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_Quality, qRef);
    CFRelease(qRef);
}

bool MacH264Encoder::EncodeBgra(
    const uint8_t* bgra, uint32_t src_w, uint32_t src_h, uint32_t src_stride,
    bool force_keyframe,
    std::vector<uint8_t>& out_annexb,
    bool& out_is_keyframe)
{
    if (!impl_ || !impl_->session || !bgra) return false;

    CVPixelBufferRef pb = nullptr;
    if (impl_->pixel_pool) {
        if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, impl_->pixel_pool, &pb) != kCVReturnSuccess || !pb) {
            return false;
        }
    } else if (CVPixelBufferCreate(kCFAllocatorDefault, width_, height_, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, nullptr, &pb) != kCVReturnSuccess || !pb) {
        return false;
    }

    // Tag 420f Full-Range BT.709 / sRGB explicitly so HEVC/H.264 VUI writes video_full_range_flag=1
    CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_sRGB, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);

    CVPixelBufferLockBaseAddress(pb, 0);
    uint8_t* y_dst = reinterpret_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
    uint32_t y_stride = static_cast<uint32_t>(CVPixelBufferGetBytesPerRowOfPlane(pb, 0));
    uint8_t* uv_dst = reinterpret_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
    uint32_t uv_stride = static_cast<uint32_t>(CVPixelBufferGetBytesPerRowOfPlane(pb, 1));
    BgraToNv12FullRangeBT709(bgra, src_w, src_h, src_stride, y_dst, y_stride, uv_dst, uv_stride, width_, height_);
    CVPixelBufferUnlockBaseAddress(pb, 0);

    CFDictionaryRef props = nullptr;
    if (force_keyframe) {
        const void* keys[] = {kVTEncodeFrameOptionKey_ForceKeyFrame};
        const void* vals[] = {kCFBooleanTrue};
        props = CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1,
                                   &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    }

    impl_->got_frame = false;
    CMTime pts = CMTimeMake(static_cast<int64_t>(frame_index_++), static_cast<int32_t>(fps_));
    CMTime dur = CMTimeMake(1, static_cast<int32_t>(fps_));
    OSStatus st = VTCompressionSessionEncodeFrame(impl_->session, pb, pts, dur, props, nullptr, nullptr);
    if (props) CFRelease(props);
    CVPixelBufferRelease(pb);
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
