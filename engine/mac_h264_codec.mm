#include "mac_h264_codec.h"

#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <VideoToolbox/VideoToolbox.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace openremote {

namespace {

constexpr uint8_t kStartCode[4] = {0x00, 0x00, 0x00, 0x01};

void ScaleBgraBilinear(
    const uint8_t* src, uint32_t sw, uint32_t sh, uint32_t sstride,
    uint8_t* dst, uint32_t dw, uint32_t dh, uint32_t dstride)
{
    if (sw == dw && sh == dh) {
        size_t row = static_cast<size_t>(dw) * 4;
        for (uint32_t y = 0; y < dh; ++y) {
            std::memcpy(dst + y * dstride, src + y * sstride, row);
        }
        return;
    }
    const uint64_t x_step = (static_cast<uint64_t>(sw) << 16) / dw;
    const uint64_t y_step = (static_cast<uint64_t>(sh) << 16) / dh;
    for (uint32_t y = 0; y < dh; ++y) {
        uint64_t fy = y * y_step;
        uint32_t y0 = static_cast<uint32_t>(fy >> 16);
        uint32_t y1 = std::min(y0 + 1, sh - 1);
        uint32_t wy = static_cast<uint32_t>((fy >> 8) & 0xFF);
        uint32_t iwy = 256 - wy;
        const uint8_t* r0 = src + y0 * sstride;
        const uint8_t* r1 = src + y1 * sstride;
        uint8_t* drow = dst + y * dstride;
        for (uint32_t x = 0; x < dw; ++x) {
            uint64_t fx = x * x_step;
            uint32_t x0 = static_cast<uint32_t>(fx >> 16);
            uint32_t x1 = std::min(x0 + 1, sw - 1);
            uint32_t wx = static_cast<uint32_t>((fx >> 8) & 0xFF);
            uint32_t iwx = 256 - wx;
            const uint8_t* p00 = r0 + x0 * 4;
            const uint8_t* p01 = r0 + x1 * 4;
            const uint8_t* p10 = r1 + x0 * 4;
            const uint8_t* p11 = r1 + x1 * 4;
            uint8_t* out = drow + x * 4;
            for (int c = 0; c < 3; ++c) {
                uint32_t top = (p00[c] * iwx + p01[c] * wx) >> 8;
                uint32_t bot = (p10[c] * iwx + p11[c] * wx) >> 8;
                out[c] = static_cast<uint8_t>((top * iwy + bot * wy + 128) >> 8);
            }
            out[3] = 255;
        }
    }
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

    // Explicitly lock BT.709 color pipeline so vivid desktop sRGB colors match Windows BT.709 decoder 1:1
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_709_2);
    VTSessionSetProperty(impl_->session, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_ITU_R_709_2);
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

    // Pre-allocate reusable CVPixelBufferPool to eliminate per-frame GPU/CPU surface allocations
    uint32_t pix_fmt = kCVPixelFormatType_32BGRA;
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
    } else if (CVPixelBufferCreate(kCFAllocatorDefault, width_, height_, kCVPixelFormatType_32BGRA, nullptr, &pb) != kCVReturnSuccess || !pb) {
        return false;
    }

    // Tag input pixel buffer explicitly as BT.709 / sRGB so VideoToolbox BGRA->NV12 conversion is exact
    CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);

    CVPixelBufferLockBaseAddress(pb, 0);
    uint8_t* dst = reinterpret_cast<uint8_t*>(CVPixelBufferGetBaseAddress(pb));
    uint32_t dstride = static_cast<uint32_t>(CVPixelBufferGetBytesPerRow(pb));
    ScaleBgraBilinear(bgra, src_w, src_h, src_stride, dst, width_, height_, dstride);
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
    bool /*is_keyframe*/)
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
