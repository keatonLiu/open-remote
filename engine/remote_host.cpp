#include "remote_host.h"

#include "clock.h"
#include "fec_xor.h"
#include "input_injector.h"
#include "logger.h"
#include "version.h"
#ifdef __APPLE__
#include "mac_cursor.h"
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "secure_desktop.h"
#endif

#ifdef __APPLE__
#include <CoreVideo/CoreVideo.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iterator>
#include <optional>

namespace openremote {

RemoteHost::RemoteHost() = default;

RemoteHost::~RemoteHost() {
    Stop();
}

bool RemoteHost::ReinitEncoderForCurrentDisplay() {
    uint32_t enc_w = capturer_.Width();
    uint32_t enc_h = capturer_.Height();
    if (enc_w == 0 || enc_h == 0) return false;

    uint32_t mw = max_width_.load();
    uint32_t mh = max_height_.load();
    // Orientation-aware cap: preserve full native resolution on portrait displays (e.g. 1080x1920)!
    if (mw > 0 && mh > 0 && ((enc_h > enc_w) != (mh > mw))) {
        std::swap(mw, mh);
    }
    if (mw > 0 && enc_w > mw) {
        enc_h = static_cast<uint32_t>((static_cast<uint64_t>(enc_h) * mw) / enc_w);
        enc_w = mw;
    }
    if (mh > 0 && enc_h > mh) {
        enc_w = static_cast<uint32_t>((static_cast<uint64_t>(enc_w) * mh) / enc_h);
        enc_h = mh;
    }
    enc_w &= ~1u;
    enc_h &= ~1u;

    // Fast-path: if the new display has the exact same encode dimensions & codec as the active encoder,
    // keep the hardware encoder running (0ms switch!) and simply update active_rect_ + force an IDR keyframe!
    uint8_t want_codec = target_codec_.load();
    if (encoder_.Width() != enc_w || encoder_.Height() != enc_h || encoder_.CodecType() != want_codec) {
        if (!encoder_.Initialize(enc_w, enc_h, target_fps_.load(), target_bitrate_kbps_.load(), want_codec)) {
            return false;
        }
        target_codec_.store(encoder_.CodecType());
    }

    // Ready before it is needed: creating it in the middle of a drag would itself be a hitch
    {
        std::lock_guard<std::mutex> lk(rect_mtx_);
        active_rect_ = capturer_.ActiveDisplayRect();
    }
    Logf("Host", "ReinitEncoder: active_idx=%d id=%u enc=%ux%u rect=(%d,%d,%ux%u) primary=%d",
         capturer_.ActiveOutputIndex(), capturer_.ActiveDisplayId(), encoder_.Width(), encoder_.Height(),
         active_rect_.left, active_rect_.top, active_rect_.width, active_rect_.height,
         active_rect_.is_primary ? 1 : 0);
    {
        std::lock_guard<std::mutex> lk(stats_mtx_);
        stats_.width = encoder_.Width();
        stats_.height = encoder_.Height();
        stats_.active_display = capturer_.ActiveOutputIndex();
        stats_.display_count = static_cast<int>(capturer_.EnumerateDisplays().size());
        stats_.encoder_name = encoder_.EncoderName();
    }
    force_idr_.store(true);
    return true;
}

bool RemoteHost::Start(UdpP2PTransport* transport, const PeerCandidates& peer, const HostSessionConfig& cfg, ClipboardCallback on_clipboard) {
    Stop();
    if (!transport) return false;

    transport_ = transport;
    on_clipboard_ = std::move(on_clipboard);
    target_fps_.store(std::clamp<uint32_t>(cfg.target_fps, 10, 120));
    target_bitrate_kbps_.store(std::clamp<uint32_t>(cfg.target_bitrate_kbps, 1000, 60000));
    max_width_.store(cfg.max_width);
    max_height_.store(cfg.max_height);
    view_width_.store(0);
    view_height_.store(0);
    target_codec_.store((cfg.codec_type == CODEC_H265) ? CODEC_H265 : CODEC_H264);
    fec_enabled_.store(cfg.fec_enabled);
    allow_input_.store(cfg.allow_input);
    force_idr_.store(true);
    pending_display_switch_.store(-1);
    pending_display_switch_id_.store(0);
    pending_display_focus_.store(false);
    pending_privacy_cmd_.store(cfg.initial_privacy_screen ? 1 : -1);
    pending_virtual_disp_cmd_.store(-1);
    pending_qos_update_.store(false);
    wallpaper_jpeg_ = cfg.wallpaper_jpeg;
    wallpaper_sent_ = 0;
    wallpaper_from_ms_ = 0;

    capturer_.SetPictureLimits(Limits());
    capturer_.PrepareSession();
#ifdef _WIN32
    SecureDesktopLink::Instance().Start();
#endif

    // Capture is brought up by the stream thread (EnsureCapture), after the network session exists: a display
    // that is still waking must not kill the session, and the viewer gets told what it is waiting for.
    capture_ready_.store(false);
    wake_display_ = cfg.wake_display;
    capture_down_since_ms_ = NowMs();
    next_capture_try_ms_ = 0;
    last_wake_ms_ = 0;
    last_display_check_ms_ = 0;
    last_status_ms_ = 0;
    capture_attempts_ = 0;
    auto_virtual_tried_ = false;

    {
        std::lock_guard<std::mutex> lk(stats_mtx_);
        stats_ = HostRuntimeStats{};
        nack_rtx_sent_ = 0;
    }

    clipboard_.Reset();
    svc_channel_.Reset(transport_, [this](uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data) {
        if (svc_id != SVC_CLIPBOARD) {
            host_services_.OnMessage(svc_id, op, stream_id, data);
        } else if (const auto text = clipboard_.OnPiece(op, stream_id, data); text && on_clipboard_) {
            on_clipboard_(*text);
        }
    });
    host_services_.AttachChannel(&svc_channel_);

    if (!transport_->StartSession(ROLE_HOST, peer,
            [this](const UdpHeader& hdr, Bytes payload) { OnPacket(hdr, payload); })) {
        capturer_.Shutdown();
        return false;
    }

    audio_.Start([this, transport](uint8_t type, Bytes data) {
        transport->SendAppPacket(type, FLAG_NONE, data, pkt_seq_.fetch_add(1));
    }, cfg.allow_input);
    running_.store(true);
    cursor_resend_.store(true);
    stream_thread_ = std::thread(&RemoteHost::StreamLoop, this);
    send_thread_ = std::thread(&RemoteHost::SendLoop, this);
    cursor_thread_ = std::thread(&RemoteHost::CursorLoop, this);
    return true;
}

void RemoteHost::Stop() {
    {
        std::lock_guard lk(cache_mtx_); // or the thread about to wait would miss it
        running_.store(false);
    }
    outgoing_cv_.notify_all();
    if (stream_thread_.joinable()) {
        stream_thread_.join();
    }
    if (send_thread_.joinable()) send_thread_.join();
    if (cursor_thread_.joinable()) cursor_thread_.join();
    audio_.Stop(); // before the transport it sends through; also gives the speakers back
    // Always release held buttons/modifiers, stop remote services, restore physical monitor, and remove virtual display
    svc_channel_.Clear(); // no new service requests from here on
    host_services_.StopAll();
    InputInjector::ReleaseAll();
#ifdef _WIN32
    SecureDesktopLink::Instance().Stop();
#endif
    privacy_screen_.SetEnabled(false);
#ifdef __APPLE__
    virtual_display_.Destroy();
#endif
    if (transport_) {
        transport_->StopSession();
        transport_ = nullptr;
    }
    // Again, now that the network thread is gone: it may have been opening a terminal or tunnel meanwhile.
    // Not only here, because that thread can be blocked in a tunnel send() that the first call wakes up.
    host_services_.StopAll();
    encoder_.Shutdown();
    capturer_.Shutdown();
    capture_ready_.store(false);
    ForgetSentFrames();
}

// Pictures of another size or display must not be sent any more, or again. A key picture has to follow.
void RemoteHost::ForgetSentFrames() {
    std::lock_guard<std::mutex> lk(cache_mtx_);
    sent_cache_.clear();
    outgoing_.clear();
    ++send_epoch_;
}

void RemoteHost::SendLoop() {
    std::unique_lock lk(cache_mtx_);
    while (true) {
        outgoing_cv_.wait(lk, [this] { return !running_.load() || !outgoing_.empty(); });
        if (!running_.load()) return;
        const OutgoingFrame f = std::move(outgoing_.front());
        outgoing_.pop_front();
        lk.unlock();
        SendEncodedFrame(f);
        lk.lock();
    }
}

void RemoteHost::SetPrivacyScreen(bool enable) {
    if (running_.load()) {
        pending_privacy_cmd_.store(enable ? 1 : 0);
    } else {
        privacy_screen_.SetEnabled(enable);
    }
}

void RemoteHost::SendUpdateState(uint8_t phase, uint8_t percent) {
    if (!running_.load() || !transport_) return;
    Send(PKT_HOST_UPDATE, BytesOf(HostUpdatePayload{.phase = phase, .percent = percent}));
}

bool RemoteHost::SendClipboard(const std::string& utf8_text) {
    if (!running_.load() || !transport_ || utf8_text.empty()) return true;
    if (utf8_text.size() <= kMaxUdpPayload) Send(PKT_CLIPBOARD, BytesOf(utf8_text)); // for older viewers
    return clipboard_.Offer(utf8_text);
}

void RemoteHost::SendDisplayList() {
    if (!transport_) return;
    auto list = capturer_.EnumerateDisplays();
    DisplayListPayload pay{};
    pay.count = static_cast<uint8_t>(std::min<size_t>(list.size(), kMaxDisplays));
    pay.active_index = static_cast<uint8_t>(std::max(0, capturer_.ActiveOutputIndex()));
    pay.active_display_id = capturer_.ActiveDisplayId();
#ifdef __APPLE__
    if (virtual_display_.IsSupported()) pay.flags |= 0x01;
    if (virtual_display_.IsActive()) pay.flags |= 0x02;
#endif
    for (uint8_t i = 0; i < pay.count; ++i) {
        const DisplayRect& from = list[i];
        DisplayInfoWire& to = pay.displays[i];
        to.index = i;
        to.is_primary = from.is_primary ? 1 : 0;
        to.width = static_cast<uint16_t>(from.width);
        to.height = static_cast<uint16_t>(from.height);
        to.left = static_cast<int16_t>(std::clamp<int32_t>(from.left, -32768, 32767));
        to.top = static_cast<int16_t>(std::clamp<int32_t>(from.top, -32768, 32767));
        to.display_id = from.display_id;
        CopyText(to.name, from.name);
    }
    Send(PKT_DISPLAY_LIST, BytesOf(pay));
}

void RemoteHost::SendPrivacyState() {
    if (!transport_) return;
    PrivacyScreenPayload pay{};
    pay.enable = privacy_screen_.IsEnabled() ? 1 : 0;
    pay.supported = privacy_screen_.IsSupported() ? 1 : 0;
    Send(PKT_PRIVACY_STATE, BytesOf(pay));
}

void RemoteHost::SendStreamMeta() {
    if (!transport_) return;
    StreamMetaPayload meta{};
    meta.is_hw_encoder = encoder_.IsHardware() ? 1 : 0;
    meta.codec_type = encoder_.CodecType(); // 1=H264, 2=H265
#ifdef _WIN32
    meta.capture_type = capturer_.UsingDxgi() ? CAPTURE_DXGI : CAPTURE_GDI;
    CopyText(meta.host_os, "Windows 64-bit");
#elif defined(__APPLE__)
    meta.capture_type = CAPTURE_SCK;
    CopyText(meta.host_os, "macOS Universal");
#else
    meta.capture_type = CAPTURE_GDI;
    CopyText(meta.host_os, "Linux 64-bit");
#endif
    CopyText(meta.host_version, kOpenRemoteVersion);
    Send(PKT_STREAM_META, BytesOf(meta));
}

// A little per frame, about 2 Mbps, so that the stream does not notice
void RemoteHost::SendWallpaperPiece(int64_t now_ms) {
    if (wallpaper_from_ms_ == 0) wallpaper_from_ms_ = now_ms + 1500;
    if (now_ms < wallpaper_from_ms_ || svc_channel_.InFlightCount() > 24) return;
    const Bytes left = Bytes(wallpaper_jpeg_).subspan(wallpaper_sent_);
    const Bytes piece = left.first(std::min<size_t>(4 * 1100, left.size()));
    if (!svc_channel_.Send(SVC_WALLPAPER, 0, static_cast<uint32_t>(wallpaper_jpeg_.size()), piece)) return;
    wallpaper_sent_ += piece.size();
    if (wallpaper_sent_ == wallpaper_jpeg_.size()) Logf("Host", "Sent the wallpaper (%zu bytes)", wallpaper_sent_);
}

void RemoteHost::CursorLoop() {
    while (running_.load()) {
        PollAndSendCursorShape();
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
    }
}

void RemoteHost::PollAndSendCursorShape() {
    if (!transport_) return;
    static thread_local uint8_t last_visible = 255;
    static thread_local uint8_t last_shape = 255;
    const bool force = cursor_resend_.exchange(false);

    uint8_t visible = 1;
    uint8_t shape = CURSOR_ARROW;

#ifdef _WIN32
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (GetCursorInfo(&ci)) {
        visible = (ci.flags & CURSOR_SHOWING) ? 1 : 0;
        if (visible && ci.hCursor) {
            static const struct { LPCWSTR id; uint8_t code; } kMap[] = {
                {IDC_ARROW,    CURSOR_ARROW},
                {IDC_IBEAM,    CURSOR_IBEAM},
                {IDC_HAND,     CURSOR_HAND},
                {IDC_WAIT,     CURSOR_WAIT},
                {IDC_APPSTARTING, CURSOR_BUSY},
                {IDC_CROSS,    CURSOR_CROSS},
                {IDC_SIZEWE,   CURSOR_SIZE_HOR},
                {IDC_SIZENS,   CURSOR_SIZE_VER},
                {IDC_SIZENWSE, CURSOR_SIZE_FDIAG},
                {IDC_SIZENESW, CURSOR_SIZE_BDIAG},
                {IDC_SIZEALL,  CURSOR_SIZE_ALL},
                {IDC_NO,       CURSOR_FORBIDDEN},
            };
            for (const auto& entry : kMap) {
                if (ci.hCursor == LoadCursorW(nullptr, entry.id)) {
                    shape = entry.code;
                    break;
                }
            }
        }
    }
#elif defined(__APPLE__)
    QueryMacCursorShape(visible, shape);
#endif

    if (force || visible != last_visible || shape != last_shape) {
        last_visible = visible;
        last_shape = shape;
        Send(PKT_CURSOR_SHAPE, BytesOf(CursorShapePayload{.visible = visible, .std_shape = shape}));
    }
}

void RemoteHost::OnPacket(const UdpHeader& hdr, Bytes payload) {
    switch (hdr.type) {
    case PKT_INPUT_EVENT: {
        const auto ev = ReadAs<InputEventPayload>(payload);
        if (!ev || !allow_input_.load()) break;
        // Deduplicate redundant UDP copies of critical mouse/key edges by hdr.seq!
        if (hdr.seq != 0) {
            std::lock_guard<std::mutex> lk(input_dedup_mtx_);
            if (std::ranges::contains(recent_input_seqs_, uint32_t{hdr.seq})) return;
            recent_input_seqs_[recent_input_pos_] = hdr.seq;
            recent_input_pos_ = (recent_input_pos_ + 1) % std::size(recent_input_seqs_);
        }
        DisplayRect r{};
        {
            std::lock_guard<std::mutex> lk(rect_mtx_);
            r = active_rect_;
        }
        InputInjector::Inject(*ev, r);
        break;
    }
    case PKT_REQUEST_IDR: {
        int64_t now = NowMs();
        int64_t prev = last_idr_req_ms_.load();
        if (now - prev >= 400 && last_idr_req_ms_.compare_exchange_strong(prev, now)) {
            force_idr_.store(true);
            if (!capture_ready_.load()) break; // displays and encoder are being set up on the stream thread
            SendDisplayList();
            SendPrivacyState();
            SendStreamMeta();
            cursor_resend_.store(true);
        }
        break;
    }
    case PKT_SWITCH_DISPLAY:
        if (const auto sp = ReadAs<SwitchDisplayPayload>(payload)) {
            if (hdr.seq != 0 && last_switch_seq_.exchange(hdr.seq) == hdr.seq) break; // redundant UDP copy
            Logf("Host", "RX PKT_SWITCH_DISPLAY idx=%u id=%u seq=%u (current_idx=%d current_id=%u)",
                 sp->display_index, sp->display_id, hdr.seq,
                 capturer_.ActiveOutputIndex(), capturer_.ActiveDisplayId());
            pending_display_focus_.store(sp->take_focus != 0);
            pending_display_switch_id_.store(sp->display_id);
            pending_display_switch_.store(sp->display_index);
        }
        break;
    case PKT_VIRTUAL_DISPLAY:
        if (const auto vp = ReadAs<VirtualDisplayPayload>(payload)) {
            pending_virtual_w_.store(vp->width ? vp->width : 1920);
            pending_virtual_h_.store(vp->height ? vp->height : 1080);
            pending_virtual_disp_cmd_.store(vp->enable ? 1 : 0);
        }
        break;
    case PKT_PRIVACY_SCREEN:
        if (const auto pp = ReadAs<PrivacyScreenPayload>(payload)) pending_privacy_cmd_.store(pp->enable ? 1 : 0);
        break;
    case PKT_AUDIO_CONFIG:
        if (const auto cfg = ReadAs<AudioConfigPayload>(payload)) audio_.OnConfig(*cfg);
        break;
    case PKT_VIDEO_ACK:
        if (const auto ack = ReadAs<VideoAckPayload>(payload)) rate_ctl_.OnFrameAck(ack->frame_id, NowMs());
        break;
    case PKT_VIDEO_NACK:
        if (const auto nack = ReadAs<VideoNackHeader>(payload)) ResendFragments(*nack, payload.subspan(sizeof(*nack)));
        break;
    case PKT_QOS_CONFIG:
        if (payload.size() >= kQosConfigMinSize) { // older viewers send less than the whole struct
            QosConfigPayload qc{};
            std::memcpy(&qc, payload.data(), std::min(payload.size(), sizeof(qc)));
            {
                std::lock_guard<std::mutex> lk(qos_mtx_);
                pending_qos_ = qc;
            }
            pending_qos_update_.store(true);
            Logf("Host", "RX PKT_QOS_CONFIG bitrate=%ukbps fps=%u max=%ux%u fec=%u codec=%u",
                 qc.target_bitrate_kbps, qc.target_fps, qc.max_width, qc.max_height, qc.fec_enabled, qc.codec_type);
        }
        break;
    case PKT_CLIPBOARD:
        if (on_clipboard_ && !payload.empty() && !clipboard_.PeerSendsPieces()) on_clipboard_(std::string(TextOf(payload)));
        break;
    case PKT_SVC_DATA:
        svc_channel_.OnDataPacket(payload);
        break;
    case PKT_SVC_ACK:
        svc_channel_.OnAckPacket(payload);
        break;
    default:
        break;
    }
}

void RemoteHost::ResendFragments(const VideoNackHeader& nack, Bytes indices) {
    std::vector<std::vector<uint8_t>> resend;
    uint8_t flags = FLAG_RTX;
    {
        std::lock_guard<std::mutex> lk(cache_mtx_);
        const auto frame = std::ranges::find(sent_cache_, uint32_t{nack.frame_id}, &SentFrameCache::frame_id);
        if (frame == sent_cache_.end()) return;
        if (frame->is_keyframe) flags |= FLAG_KEYFRAME;
        for (size_t i = 0; i < nack.missing_count; ++i) {
            const auto idx = ReadAs<uint16_t>(indices, i * sizeof(uint16_t));
            if (!idx) break;
            if (*idx < frame->raw_frag_payloads.size()) resend.push_back(frame->raw_frag_payloads[*idx]);
        }
    }
    for (const auto& pkt : resend) Send(PKT_VIDEO_FRAG, pkt, flags);
    std::lock_guard<std::mutex> lk(stats_mtx_);
    nack_rtx_sent_ += resend.size();
}

bool RemoteHost::EncodeCaptured(const CapturedFrame& cap, bool force_keyframe,
                                std::vector<uint8_t>& out, bool& is_keyframe) {
#ifdef __APPLE__
    return encoder_.EncodePixelBuffer(cap.native.get(), force_keyframe, out, is_keyframe);
#else
    return encoder_.EncodeBgra(cap.bgra.data(), cap.width, cap.height, cap.stride, force_keyframe, out, is_keyframe);
#endif
}

double RemoteHost::ChangedShare(const CapturedFrame& cap) {
    constexpr uint32_t kStep = 12;
#ifdef __APPLE__
    auto pb = static_cast<CVPixelBufferRef>(cap.native.get());
    if (CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return 1.0;
    const auto* base = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 0)); // luma
    const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
    constexpr size_t kPixel = 1;
#else
    const uint8_t* base = cap.bgra.data() + 1; // green
    const size_t stride = cap.stride;
    constexpr size_t kPixel = 4;
#endif
    const size_t cols = cap.width / kStep;
    const size_t rows = cap.height / kStep;
    const bool comparable = change_samples_.size() == cols * rows;
    if (!comparable) change_samples_.assign(cols * rows, 0);
    size_t changed = 0;
    for (size_t r = 0; base && r < rows; ++r) {
        const size_t shift = (r * 5) % kStep; // no straight columns: thin vertical content is seen too
        const uint8_t* src = base + r * kStep * stride + shift * kPixel;
        uint8_t* old = change_samples_.data() + r * cols;
        for (size_t c = 0; c < cols; ++c) {
            const uint8_t v = src[c * kStep * kPixel];
            changed += (v != old[c]);
            old[c] = v;
        }
    }
#ifdef __APPLE__
    CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
#endif
    return (comparable && cols * rows > 0) ? static_cast<double>(changed) / static_cast<double>(cols * rows) : 1.0;
}

void RemoteHost::SendEncodedFrame(const OutgoingFrame& f) {
    const Bytes annexb = f.annexb;
    constexpr size_t kMaxChunk = kMaxUdpPayload - sizeof(VideoFragHeader);
    const auto frag_count = static_cast<uint16_t>((annexb.size() + kMaxChunk - 1) / kMaxChunk);
    if (frag_count == 0) return;
    rate_ctl_.OnFrameSent(f.frame_id, annexb.size(), NowMs());

    SentFrameCache cache_entry{.frame_id = f.frame_id, .is_keyframe = f.is_keyframe};
    cache_entry.raw_frag_payloads.reserve(frag_count);
    std::vector<Bytes> chunks;
    chunks.reserve(frag_count);

    const uint8_t base_flags = f.is_keyframe ? FLAG_KEYFRAME : FLAG_NONE;
    const auto pace_start = std::chrono::steady_clock::now();

    for (uint16_t i = 0; i < frag_count; ++i) {
        const size_t offset = i * kMaxChunk;
        const Bytes chunk = annexb.subspan(offset, std::min(kMaxChunk, annexb.size() - offset));
        chunks.push_back(chunk);

        std::vector<uint8_t> pkt;
        pkt.reserve(sizeof(VideoFragHeader) + chunk.size());
        Append(pkt, VideoFragHeader{
            .frame_id = f.frame_id,
            .frag_idx = i,
            .frag_count = frag_count,
            .width = static_cast<uint16_t>(f.width),
            .height = static_cast<uint16_t>(f.height),
            .frame_size = static_cast<uint32_t>(annexb.size()),
            .capture_ts_us = f.capture_ts_us,
            .encode_ms = f.encode_ms,
            .codec_id = f.codec_id,
        });
        Append(pkt, chunk);
        Send(PKT_VIDEO_FRAG, pkt, base_flags);
        cache_entry.raw_frag_payloads.push_back(std::move(pkt));

        // Pace large frames at 2.5x the current rate (at least 30 Mbps): a burst overflows router queues
        if (frag_count > 16 && ((i + 1) & 7) == 0 && (i + 1) < frag_count) {
            const double kbps = std::max(30000.0, rate_ctl_.RateKbps() * 2.5);
            const auto due = pace_start + std::chrono::microseconds(
                static_cast<int64_t>((offset + chunk.size()) * 8000.0 / kbps));
            if (due - std::chrono::steady_clock::now() > std::chrono::microseconds(1500)) {
                std::this_thread::sleep_until(due);
            }
        }
    }

    if (fec_enabled_.load()) {
        for (size_t start = 0; start + 1 < chunks.size(); start += kFecGroupSize) { // no parity for a single one
            const auto group = std::span(chunks).subspan(start, std::min<size_t>(kFecGroupSize, chunks.size() - start));
            const FecParityPacket parity = BuildXorFecParity(group, static_cast<uint16_t>(start));

            std::vector<uint8_t> pkt;
            pkt.reserve(sizeof(VideoFecHeader) + sizeof(parity.xor_len) + parity.parity_data.size());
            Append(pkt, VideoFecHeader{
                .frame_id = f.frame_id,
                .group_start_idx = parity.group_start_idx,
                .group_count = parity.group_count,
                .frag_count = frag_count,
                .max_frag_len = parity.max_frag_len,
                .width = static_cast<uint16_t>(f.width),
                .height = static_cast<uint16_t>(f.height),
                .frame_size = static_cast<uint32_t>(annexb.size()),
                .capture_ts_us = f.capture_ts_us,
                .encode_ms = f.encode_ms,
                .codec_id = f.codec_id,
            });
            Append(pkt, parity.xor_len);
            Append(pkt, parity.parity_data);
            if (pkt.size() <= 1450) Send(PKT_VIDEO_FEC, pkt, base_flags);
        }
    }

    std::lock_guard<std::mutex> lk(cache_mtx_);
    if (f.epoch != send_epoch_) return;
    sent_cache_.push_back(std::move(cache_entry));
    while (sent_cache_.size() > 64) sent_cache_.pop_front();
}

void RemoteHost::SendHostStatus(uint8_t state) {
    if (!transport_) return;
    HostStatusPayload pay{};
    pay.capture_state = state;
    if (capture_down_since_ms_ > 0) {
        pay.down_seconds = static_cast<uint16_t>(
            std::min<int64_t>(65535, (NowMs() - capture_down_since_ms_) / 1000));
    }
    Send(PKT_HOST_STATUS, BytesOf(pay));
}

// Brings capture up, and back up after any failure, for as long as the session lives. Returns true when the
// stream loop can capture and encode.
bool RemoteHost::EnsureCapture() {
    int64_t now = NowMs();
    if (last_display_check_ms_ == 0 || now - last_display_check_ms_ >= 400) {
        last_display_check_ms_ = now;
        display_unavailable_ = PlatformCapturer::IsDisplayUnavailable();
    }
    const bool unavailable = display_unavailable_;
    if (unavailable && wake_display_ && (last_wake_ms_ == 0 || now - last_wake_ms_ >= 2000)) {
        last_wake_ms_ = now;
        wake_display_();
    }

    if (capture_ready_.load()) {
        if (!capturer_.NeedsRecovery()) return true;
        Logf("Host", "Capture lost (display_unavailable=%d); recovering", unavailable ? 1 : 0);
        capture_ready_.store(false);
        if (capture_down_since_ms_ == 0) {
            capture_down_since_ms_ = now;
            capture_attempts_ = 0;
        }
        next_capture_try_ms_ = 0;
    }

    if (now - last_status_ms_ >= 500) {
        last_status_ms_ = now;
        SendHostStatus(!PlatformCapturer::HasPermission() ? HOST_CAPTURE_NO_PERMISSION
                       : unavailable                      ? HOST_CAPTURE_WAKING
                                                          : HOST_CAPTURE_RETRYING);
    }
    if (now < next_capture_try_ms_) return false;

    uint32_t preferred = 0;
#ifdef __APPLE__
    // Waking did not help (lid closed, no monitor attached): give the viewer a virtual screen instead
    if (unavailable && !auto_virtual_tried_ && now - capture_down_since_ms_ >= 8000 &&
        PlatformCapturer::HasPermission() && virtual_display_.IsSupported()) {
        auto_virtual_tried_ = true;
        if (!virtual_display_.IsActive() && virtual_display_.Create(1920, 1080)) {
            Logf("Host", "No usable display after 8s; created a virtual display");
            std::this_thread::sleep_for(std::chrono::milliseconds(600)); // let WindowServer publish it
        }
    }
    // Prefer it only while the real displays stay unusable
    if (unavailable && auto_virtual_tried_ && virtual_display_.IsActive()) preferred = virtual_display_.DisplayId();
#endif

    ++capture_attempts_;
    const bool cap_ok = capturer_.Recover(preferred);
    const bool ok = cap_ok && ReinitEncoderForCurrentDisplay();
    if (!ok) {
        if (capture_attempts_ <= 5 || capture_attempts_ % 10 == 0) {
            Logf("Host", "Capture attempt %d failed (capture=%d display_unavailable=%d permission=%d)",
                 capture_attempts_, cap_ok ? 1 : 0, unavailable ? 1 : 0,
                 PlatformCapturer::HasPermission() ? 1 : 0);
        }
        next_capture_try_ms_ = NowMs() + (capture_attempts_ < 10 ? 500 : 2000);
        return false;
    }

    Logf("Host", "Capture ready after %d attempt(s), %lld ms", capture_attempts_,
         static_cast<long long>(NowMs() - capture_down_since_ms_));
    ForgetSentFrames();
    capture_ready_.store(true);
    force_idr_.store(true);
    SendDisplayList();
    SendStreamMeta();
    return true;
}

void RemoteHost::StreamLoop() {
    uint32_t frame_id = 1;
    int64_t stat_window_start = NowMs();
    int64_t last_meta_sync_ms = 0;
    uint32_t stat_frames = 0;
    uint64_t stat_bytes = 0;
    double stat_encode_ms_sum = 0.0;
    int64_t last_sent_ms = 0;

    CapturedFrame cap;
    CapturedFrame last_static_cap;
    std::vector<uint8_t> encoded;

    // Fluid first, sharp second: every frame is kept within what the preset and the link carry. Unchanged areas cost
    // next to nothing and stay sharp, so the whole budget goes to what moves, and only that looks soft if it is not
    // enough. The size never changes for motion: that would blur everything. Once the picture stands still, it is
    // encoded again and again, each pass sharper, until another pass has nothing left to add.
    constexpr int kMaxRefinePasses = 30;
    int refine_passes_left = 0;
    int converged_passes = 0;
    int64_t next_refine_ms = 0;
    uint32_t applied_kbps = 0;
    uint32_t applied_quality = 0;
    bool rate_ctl_ready = false;

    // Numbers for PKT_HOST_PERF
    uint64_t perf_seq = 0;
    int64_t perf_held_ms = 0;
    int64_t perf_gap_ms = 0;
    int64_t perf_last_frame_ms = 0;
    double perf_share = 0.0;
    uint32_t perf_changed = 0;
    auto apply_rate = [&](uint32_t kbps, uint32_t quality) {
        const uint32_t diff = kbps > applied_kbps ? kbps - applied_kbps : applied_kbps - kbps;
        if (quality == applied_quality && diff * 20 < applied_kbps) return; // ignore changes below 5%
        applied_kbps = kbps;
        applied_quality = quality;
        encoder_.SetDynamicRate(kbps, quality);
    };
    // Returns how long encoding took in ms, or nothing if the encoder skipped the picture
    auto send_picture = [&](const CapturedFrame& picture, bool force_keyframe) -> std::optional<uint16_t> {
        const int64_t t0 = NowMs();
        bool is_kf = false;
        if (!EncodeCaptured(picture, force_keyframe, encoded, is_kf)) return std::nullopt;
        const auto enc_ms = static_cast<uint16_t>(std::clamp<int64_t>(NowMs() - t0, 0, 65535));
        {
            std::lock_guard lk(cache_mtx_);
            outgoing_.push_back({
                .frame_id = frame_id++,
                .width = encoder_.Width(),
                .height = encoder_.Height(),
                .epoch = send_epoch_,
                .annexb = encoded,
                .is_keyframe = is_kf,
                .capture_ts_us = picture.capture_ts_us,
                .encode_ms = enc_ms,
                .codec_id = static_cast<uint16_t>(encoder_.CodecType() | (encoder_.IsFullRange() ? 0x0100u : 0u)),
            });
        }
        outgoing_cv_.notify_all();
        last_sent_ms = NowMs();
        return enc_ms;
    };
    auto count_picture = [&](uint16_t enc_ms) {
        stat_frames++;
        stat_bytes += encoded.size();
        stat_encode_ms_sum += enc_ms;
    };

    while (running_.load()) {
        if (!EnsureCapture()) {
            // No picture yet, but files, terminal and port mapping keep working
            last_static_cap.Clear();
            cap.Clear();
            refine_passes_left = 0;
            svc_channel_.TickRetransmit();
            clipboard_.SendPiece(svc_channel_);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        // Handle macOS display hot-plug / resolution / wake reconfiguration
        if (capturer_.ConsumeTopologyChanged()) {
            last_static_cap.Clear();
            cap.Clear();
            refine_passes_left = 0;
            ForgetSentFrames();
            ReinitEncoderForCurrentDisplay();
            applied_kbps = 0;
            SendDisplayList();
            force_idr_.store(true);
        }

        // Handle pending QoS (quality / resolution / bitrate / FPS) update cleanly on stream thread
        bool qos_changed = pending_qos_update_.exchange(false);
        if (qos_changed) {
            QosConfigPayload qc{};
            {
                std::lock_guard<std::mutex> lk(qos_mtx_);
                qc = pending_qos_;
            }
            // Only the viewer's window was resized? Then nothing happens unless that changes the picture's size
            const bool resize_only = capture_ready_.load() && qc.target_bitrate_kbps == target_bitrate_kbps_.load() &&
                qc.target_fps == target_fps_.load() && qc.max_width == max_width_.load() &&
                qc.max_height == max_height_.load() && (qc.codec_type == 0 || qc.codec_type == target_codec_.load()) &&
                (qc.fec_enabled != 0) == fec_enabled_.load();
            const uint32_t old_w = capturer_.Width(), old_h = capturer_.Height();
            if (qc.target_bitrate_kbps >= 500) {
                target_bitrate_kbps_.store(std::min<uint32_t>(60000, qc.target_bitrate_kbps));
            }
            if (qc.target_fps >= 10 && qc.target_fps <= 120) {
                target_fps_.store(qc.target_fps);
            }
            if (qc.max_width > 0 && qc.max_height > 0) {
                max_width_.store(qc.max_width);
                max_height_.store(qc.max_height);
            }
            view_width_.store(qc.view_width);
            view_height_.store(qc.view_height);
            if (qc.codec_type == CODEC_H264 || qc.codec_type == CODEC_H265) {
                target_codec_.store(qc.codec_type);
            }
            fec_enabled_.store(qc.fec_enabled != 0);

            capturer_.SetPictureLimits(Limits());
            qos_changed = !resize_only || capturer_.Width() != old_w || capturer_.Height() != old_h;
        }
        if (qos_changed) {
            uint32_t new_kbps = target_bitrate_kbps_.load();
            uint32_t new_quality = (new_kbps <= 4500) ? 56 : (new_kbps <= 9000) ? 74 : (new_kbps <= 18000) ? 86 : 94;

            ReinitEncoderForCurrentDisplay();
            rate_ctl_.SetMax(new_kbps);
            applied_kbps = 0;
            apply_rate(std::min(new_kbps, rate_ctl_.RateKbps()), new_quality);
            SendDisplayList();
            SendStreamMeta();
            Logf("Host", "Applied QoS: bitrate=%ukbps fps=%u max=%ux%u codec=%u -> enc=%ux%u (%s) quality=%u",
                 new_kbps, target_fps_.load(), max_width_.load(), max_height_.load(), encoder_.CodecType(),
                 encoder_.Width(), encoder_.Height(), encoder_.EncoderName().c_str(), new_quality);

            last_static_cap.Clear();
            refine_passes_left = 0;
            ForgetSentFrames();
            force_idr_.store(true);

            // Push an immediate IDR keyframe at the new resolution & quality even if screen is static!
            if (capturer_.Capture(cap, 200, true) && !cap.Empty()) {
                last_static_cap = cap;
                if (send_picture(cap, true)) force_idr_.store(false);
            }
        }

        // Handle pending macOS Virtual Display create/destroy command
        int vcmd = pending_virtual_disp_cmd_.exchange(-1);
        if (vcmd >= 0) {
#ifdef __APPLE__
            if (vcmd == 1) {
                virtual_display_.Create(pending_virtual_w_.load(), pending_virtual_h_.load());
            } else {
                virtual_display_.Destroy();
            }
            SendDisplayList();
#endif
        }

        // Handle pending Privacy Screen toggle on stream thread
        int pcmd = pending_privacy_cmd_.exchange(-1);
        if (pcmd >= 0) {
            privacy_screen_.SetEnabled(pcmd == 1);
#ifdef __APPLE__
            // Update SCContentFilter excluded windows ONLY (keeps every stream pinned to its displayID!)
            capturer_.RefreshPrivacyFilter();
#endif
            SendPrivacyState();
            force_idr_.store(true);
        }

        // Handle pending Multi-Display switch by immutable hardware display_id (fallback to index)
        int sw_disp = pending_display_switch_.exchange(-1);
        uint32_t sw_id = pending_display_switch_id_.exchange(0);
        bool diff_target = (sw_id != 0)
            ? (sw_id != capturer_.ActiveDisplayId())
            : (sw_disp >= 0 && sw_disp != capturer_.ActiveOutputIndex());
        if ((sw_disp >= 0 || sw_id != 0) && diff_target) {
            Logf("Host", "Executing display switch: idx %d->%d id %u->%u",
                 capturer_.ActiveOutputIndex(), sw_disp, capturer_.ActiveDisplayId(), sw_id);
            InputInjector::ReleaseAll();
            // Immediately clear cached old-display frame, NACK cache, and refinement state so old screen NEVER cross-bleeds!
            last_static_cap.Clear();
            cap.Clear();
            refine_passes_left = 0;
            applied_kbps = 0;
            ForgetSentFrames();

            if (capturer_.SwitchOutputById(sw_id, sw_disp >= 0 ? sw_disp : 0)) {
                ReinitEncoderForCurrentDisplay();
                if (pending_display_focus_.exchange(false) && allow_input_.load()) {
                    DisplayRect rect{};
                    {
                        std::lock_guard<std::mutex> lk(rect_mtx_);
                        rect = active_rect_;
                    }
                    InputInjector::FocusDisplay(rect);
                }
                SendDisplayList();
                force_idr_.store(true);
                // Grab & push the first keyframe of the new display immediately (wait up to 250ms for fresh SCStream frame)
                if (capturer_.Capture(cap, 250, true) && !cap.Empty()) {
                    last_static_cap = cap;
                    if (const auto enc_ms = send_picture(cap, true)) {
                        force_idr_.store(false);
                        Logf("Host", "Sent immediate new-display keyframe frame_id=%u id=%u %ux%u bytes=%zu enc_ms=%u",
                             frame_id - 1, capturer_.ActiveDisplayId(), encoder_.Width(), encoder_.Height(), encoded.size(), *enc_ms);
                    }
                } else {
                    Logf("Host", "New-display first frame did not arrive within 250ms; will send IDR on next frame");
                }
            } else {
                Logf("Host", "SwitchOutputById(id=%u, idx=%d) FAILED!", sw_id, sw_disp);
            }
        }

        auto tr_stats = transport_->GetStats();
        if (tr_stats.mode == LinkMode::DISCONNECTED || tr_stats.mode == LinkMode::PUNCHING) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            force_idr_.store(true);
            continue;
        }

        if (!rate_ctl_ready) {
            rate_ctl_ready = true;
            rate_ctl_.Reset(target_bitrate_kbps_.load(), tr_stats.mode == LinkMode::RELAY);
        }

        int64_t loop_start = NowMs();
        svc_channel_.TickRetransmit();
        clipboard_.SendPiece(svc_channel_);
        if (wallpaper_sent_ < wallpaper_jpeg_.size()) SendWallpaperPiece(loop_start);
        if (loop_start - last_meta_sync_ms >= 3000) {
            last_meta_sync_ms = loop_start;
            SendDisplayList();
            SendPrivacyState();
            SendStreamMeta();
        }

        uint32_t fps = target_fps_.load();
        uint32_t base_kbps = target_bitrate_kbps_.load();
        int64_t frame_interval_ms = std::max<int64_t>(8, 1000 / std::max<uint32_t>(1, fps));

        const uint32_t live_kbps = std::min(base_kbps, rate_ctl_.RateKbps());

        bool still_sending;
        {
            std::lock_guard lk(cache_mtx_);
            still_sending = !outgoing_.empty(); // one on its way out and one waiting is enough
        }
        if (still_sending || rate_ctl_.ShouldHold(loop_start)) {
            // The link is still busy with earlier frames; the capturer keeps the newest picture for us
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            perf_held_ms += NowMs() - loop_start;
            continue;
        }

        bool need_idr = force_idr_.exchange(false);
        bool periodic_refresh = (loop_start - last_sent_ms >= 1500);
        bool got_cap = capturer_.Capture(cap, static_cast<int>(frame_interval_ms), need_idr || periodic_refresh);

        if (got_cap && !cap.Empty()) {
            if (capture_down_since_ms_ != 0) {
                capture_down_since_ms_ = 0;
                capture_attempts_ = 0;
                SendHostStatus(HOST_CAPTURE_READY);
            }
            if (cap.changed) {
                last_static_cap = cap;
                refine_passes_left = kMaxRefinePasses;
                converged_passes = 0;
                next_refine_ms = NowMs() + 40;
                perf_share = std::max(perf_share, ChangedShare(cap));
                perf_changed++;
            }
            apply_rate(live_kbps, cap.changed ? 64 : 88);

            if (const auto enc_ms = send_picture(cap, need_idr)) {
                count_picture(*enc_ms);
                if (cap.changed) {
                    if (perf_last_frame_ms != 0 && last_sent_ms - perf_last_frame_ms < 500) {
                        perf_gap_ms = std::max(perf_gap_ms, last_sent_ms - perf_last_frame_ms);
                    }
                    perf_last_frame_ms = last_sent_ms;
                }
            } else if (need_idr) {
                force_idr_.store(true); // the encoder skipped this frame; the viewer still waits for a keyframe
            }
        } else if (need_idr) {
            force_idr_.store(true);
        } else if (refine_passes_left > 0 && !last_static_cap.Empty() && NowMs() >= next_refine_ms) {
            apply_rate(live_kbps, refine_passes_left > kMaxRefinePasses / 2 ? 88 : 96);
            refine_passes_left--;
            next_refine_ms = NowMs() + 33;
            if (const auto enc_ms = send_picture(last_static_cap, false)) {
                count_picture(*enc_ms);
                // No faster than the link carries it
                next_refine_ms = std::max(next_refine_ms, NowMs() + static_cast<int64_t>(encoded.size() * 8 / std::max<uint32_t>(1, live_kbps)));
                converged_passes = (encoded.size() < 3000) ? converged_passes + 1 : 0;
                if (converged_passes >= 2) refine_passes_left = 0;
            }
        }

        int64_t now = NowMs();
        if (now - stat_window_start >= 1000) {
            double dt = static_cast<double>(now - stat_window_start) / 1000.0;
            std::lock_guard<std::mutex> lk(stats_mtx_);
            stats_.transport = transport_->GetStats();
            stats_.privacy_enabled = privacy_screen_.IsEnabled();
            stats_.encode_fps = stat_frames / dt;
            stats_.bitrate_mbps = (stat_bytes * 8.0) / (dt * 1000000.0);
            stats_.avg_encode_ms = stat_frames > 0 ? (stat_encode_ms_sum / stat_frames) : 0.0;
            stats_.nack_rtx_sent = nack_rtx_sent_;
            HostPerfPayload hp{};
            hp.capture_fps = static_cast<uint16_t>(
                (cap.source_seq >= perf_seq && cap.source_seq != 0 ? cap.source_seq - perf_seq : perf_changed) / dt + 0.5);
            hp.sent_fps = static_cast<uint16_t>(stat_frames / dt + 0.5);
            hp.encode_ms_x10 = static_cast<uint16_t>(stats_.avg_encode_ms * 10.0);
            hp.held_ms = static_cast<uint16_t>(std::min<int64_t>(perf_held_ms, 9999));
            hp.longest_gap_ms = static_cast<uint16_t>(perf_gap_ms);
            hp.changed_permille = static_cast<uint16_t>(perf_share * 1000.0);
            hp.rate_kbps = rate_ctl_.RateKbps();
            hp.width = static_cast<uint16_t>(encoder_.Width());
            CopyText(hp.host_version, kOpenRemoteVersion);
            Send(PKT_HOST_PERF, BytesOf(hp));
            perf_seq = cap.source_seq;
            perf_held_ms = perf_gap_ms = 0;
            perf_share = 0.0;
            perf_changed = 0;
            stat_window_start = now;
            stat_frames = 0;
            stat_bytes = 0;
            stat_encode_ms_sum = 0.0;
        }

        // Event-driven zero-wait pacing: only sleep remainder if we actually produced a frame faster than target FPS
        if (got_cap) {
            int64_t elapsed = NowMs() - loop_start;
            if (elapsed < frame_interval_ms) {
                std::this_thread::sleep_for(std::chrono::milliseconds(frame_interval_ms - elapsed));
            }
        }
    }
}

HostRuntimeStats RemoteHost::GetStats() const {
    std::lock_guard<std::mutex> lk(stats_mtx_);
    HostRuntimeStats s = stats_;
    s.privacy_enabled = privacy_screen_.IsEnabled();
    if (transport_) s.transport = transport_->GetStats();
    return s;
}

} // namespace openremote
