#include "remote_viewer.h"
#include "clock.h"
#include "logger.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>

namespace openremote {

RemoteViewer::RemoteViewer() = default;

RemoteViewer::~RemoteViewer() {
    Stop();
}

bool RemoteViewer::Start(UdpP2PTransport* transport, const PeerCandidates& peer,
                         FrameCallback on_frame,
                         ClipboardCallback on_clipboard,
                         DisplayListCallback on_displays,
                         PrivacyStateCallback on_privacy,
                         CursorShapeCallback on_cursor,
                         StreamMetaCallback on_meta,
                         WallpaperCallback on_wallpaper) {
    Stop();
    if (!transport) return false;

    transport_ = transport;
    on_frame_ = std::move(on_frame);
    on_clipboard_ = std::move(on_clipboard);
    on_displays_ = std::move(on_displays);
    on_privacy_ = std::move(on_privacy);
    on_cursor_ = std::move(on_cursor);
    on_meta_ = std::move(on_meta);
    on_wallpaper_ = std::move(on_wallpaper);

    {
        std::lock_guard<std::mutex> lk(wp_mtx_);
        wp_total_size_ = 0;
        wp_chunk_count_ = 0;
        wp_received_ = 0;
        wp_chunks_.clear();
        wp_mask_.clear();
    }

    if (!decoder_.Initialize(1920, 1080)) {
        return false;
    }
    last_in_w_ = last_in_h_ = 0;
    to_decode_.clear();
    to_show_.clear();

    {
        std::lock_guard<std::mutex> lk(rx_mtx_);
        assemblies_.clear();
        last_delivered_frame_id_ = 0;
        got_first_keyframe_ = false;
        last_idr_req_ms_ = 0;
    }
    {
        std::lock_guard<std::mutex> lk(stats_mtx_);
        stats_ = ViewerRuntimeStats{};
        stat_window_start_ms_ = NowMs();
        stat_frames_ = 0;
        stat_bytes_ = 0;
        stat_rx_frags_ = 0;
        stat_lost_frags_ = 0;
        fec_recovered_ = 0;
        nack_sent_ = 0;
        dropped_frames_ = 0;
    }

    wp_jpeg_.clear();
    clipboard_.Reset();
    svc_channel_.Reset(transport_, [this](uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data) {
        if (svc_id == SVC_WALLPAPER) {
            if (wp_jpeg_.size() + data.size() > stream_id || stream_id > 4 * 1024 * 1024) return;
            Append(wp_jpeg_, data);
            if (wp_jpeg_.size() == stream_id && on_wallpaper_) {
                Logf("Viewer", "Received the wallpaper (%zu bytes)", wp_jpeg_.size());
                on_wallpaper_(wp_jpeg_);
            }
            return;
        }
        if (svc_id == SVC_CLIPBOARD && op != CLIP_TOO_LONG) {
            if (const auto text = clipboard_.OnPiece(op, stream_id, data); text && on_clipboard_) on_clipboard_(*text);
            return;
        }
        ServiceCallback cb;
        {
            std::lock_guard<std::mutex> lk(svc_cb_mtx_);
            cb = on_svc_;
        }
        if (cb) cb(svc_id, op, stream_id, data);
    });

    if (!transport_->StartSession(ROLE_VIEWER, peer,
            [this](const UdpHeader& hdr, Bytes payload) { OnPacket(hdr, payload); })) {
        decoder_.Shutdown();
        return false;
    }

    audio_.Start([this, transport](uint8_t type, Bytes data) {
        transport->SendAppPacket(type, FLAG_NONE, data, pkt_seq_.fetch_add(1));
    });
    running_.store(true);
    watchdog_thread_ = std::thread(&RemoteViewer::WatchdogLoop, this);
    decode_thread_ = std::thread(&RemoteViewer::DecodeLoop, this);
    show_thread_ = std::thread(&RemoteViewer::ShowLoop, this);
    return true;
}

void RemoteViewer::Stop() {
    {
        std::lock_guard lk(work_mtx_); // or a thread about to wait would miss it
        running_.store(false);
    }
    work_cv_.notify_all();
    audio_.Stop();
    svc_channel_.Clear();
    if (watchdog_thread_.joinable()) {
        watchdog_thread_.join();
    }
    if (decode_thread_.joinable()) decode_thread_.join();
    if (show_thread_.joinable()) show_thread_.join();
    if (transport_) {
        transport_->StopSession();
        transport_ = nullptr;
    }
    to_decode_.clear();
    to_show_.clear();
    decoder_.Shutdown();
}

uint32_t RemoteViewer::SendTwice(uint8_t type, Bytes payload) {
    const uint32_t seq = pkt_seq_.fetch_add(1);
    transport_->SendAppPacket(type, FLAG_NONE, payload, seq);
    transport_->SendAppPacket(type, FLAG_NONE, payload, seq);
    return seq;
}

void RemoteViewer::SendInputEvent(const InputEventPayload& ev, bool critical) {
    if (!running_.load() || !transport_) return;
    if (critical) SendTwice(PKT_INPUT_EVENT, BytesOf(ev));
    else Send(PKT_INPUT_EVENT, BytesOf(ev));
}

bool RemoteViewer::SendClipboard(const std::string& utf8_text) {
    if (!running_.load() || !transport_ || utf8_text.empty()) return true;
    if (utf8_text.size() <= kMaxUdpPayload) Send(PKT_CLIPBOARD, BytesOf(utf8_text)); // for older hosts
    return clipboard_.Offer(utf8_text);
}

void RemoteViewer::SendQosConfig(const QosConfigPayload& cfg) {
    if (!running_.load() || !transport_) return;
    const uint32_t seq = SendTwice(PKT_QOS_CONFIG, BytesOf(cfg));
    Logf("Viewer", "TX PKT_QOS_CONFIG bitrate=%ukbps fps=%u max=%ux%u seq=%u",
         cfg.target_bitrate_kbps, cfg.target_fps, cfg.max_width, cfg.max_height, seq);
}

void RemoteViewer::SwitchDisplay(uint8_t display_index, uint32_t display_id, bool take_focus) {
    if (!running_.load() || !transport_) return;
    const SwitchDisplayPayload sp{
        .display_index = display_index,
        .take_focus = static_cast<uint8_t>(take_focus ? 1 : 0),
        .display_id = display_id,
    };
    const uint32_t seq = SendTwice(PKT_SWITCH_DISPLAY, BytesOf(sp));
    Logf("Viewer", "TX PKT_SWITCH_DISPLAY idx=%u id=%u seq=%u", display_index, display_id, seq);
}

void RemoteViewer::SetVirtualDisplay(bool enable, uint16_t width, uint16_t height) {
    if (!running_.load() || !transport_) return;
    const VirtualDisplayPayload vp{.enable = static_cast<uint8_t>(enable ? 1 : 0), .width = width, .height = height};
    const uint32_t seq = SendTwice(PKT_VIRTUAL_DISPLAY, BytesOf(vp));
    Logf("Viewer", "TX PKT_VIRTUAL_DISPLAY enable=%u %ux%u seq=%u", vp.enable, width, height, seq);
}

void RemoteViewer::SetPrivacyScreen(bool enable) {
    if (!running_.load() || !transport_) return;
    SendTwice(PKT_PRIVACY_SCREEN, BytesOf(PrivacyScreenPayload{.enable = static_cast<uint8_t>(enable ? 1 : 0)}));
}

void RemoteViewer::RequestKeyFrame() {
    if (!running_.load() || !transport_) return;
    Send(PKT_REQUEST_IDR, BytesOf(uint32_t{1}));
}

void RemoteViewer::SetServiceCallback(ServiceCallback cb) {
    std::lock_guard<std::mutex> lk(svc_cb_mtx_);
    on_svc_ = std::move(cb);
}

bool RemoteViewer::SendServiceMessage(uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data) {
    if (!running_.load()) return false;
    return svc_channel_.Send(svc_id, op, stream_id, data);
}

bool RemoteViewer::SendServiceString(uint8_t svc_id, uint8_t op, uint32_t stream_id, std::string_view text) {
    if (!running_.load()) return false;
    return svc_channel_.SendString(svc_id, op, stream_id, text);
}

void RemoteViewer::TryFecRecovery(FrameAssembly& fa) {
    bool progressed = true;
    while (progressed && fa.received_count < fa.frag_count) {
        progressed = false;
        for (const auto& parity : fa.fec_packets) {
            uint16_t rec_idx = 0;
            std::vector<uint8_t> rec_data;
            if (TryRecoverMissingFrag(parity, fa.frags, fa.received_mask, rec_idx, rec_data)) {
                fa.frags[rec_idx] = std::move(rec_data);
                fa.received_mask[rec_idx] = true;
                fa.received_count++;
                progressed = true;
                std::lock_guard<std::mutex> lk(stats_mtx_);
                fec_recovered_++;
            }
        }
    }
}

std::vector<RemoteViewer::FrameAssembly> RemoteViewer::TakeReadyFrames() {
    // A complete keyframe makes everything before it unnecessary
    uint32_t newest_key = 0;
    for (const auto& [id, fa] : assemblies_) {
        if (fa.is_keyframe && fa.Complete()) newest_key = id;
    }
    while (!assemblies_.empty() && assemblies_.begin()->first < newest_key) {
        assemblies_.erase(assemblies_.begin());
        std::lock_guard<std::mutex> slk(stats_mtx_);
        dropped_frames_++;
    }
    // Otherwise each frame builds on the one before: wait for a missing piece (resent within a round trip, given
    // up by the watchdog) rather than decode a broken picture
    std::vector<FrameAssembly> ready;
    while (!assemblies_.empty() && assemblies_.begin()->second.Complete()) {
        last_delivered_frame_id_ = std::max(last_delivered_frame_id_, assemblies_.begin()->first);
        ready.push_back(std::move(assemblies_.begin()->second));
        assemblies_.erase(assemblies_.begin());
    }
    return ready;
}

void RemoteViewer::Enqueue(std::vector<FrameAssembly> frames) {
    if (frames.empty()) return;
    {
        std::lock_guard lk(work_mtx_);
        for (auto& f : frames) to_decode_.push_back(std::move(f));
    }
    work_cv_.notify_all();
}

void RemoteViewer::DecodeLoop() {
    std::unique_lock lk(work_mtx_);
    while (true) {
        work_cv_.wait(lk, [this] { return !running_.load() || (!to_decode_.empty() && to_show_.size() < 2); });
        if (!running_.load()) return;
        const FrameAssembly fa = std::move(to_decode_.front());
        to_decode_.pop_front();
        lk.unlock();
        // Only now, not when it arrived: the host sends less if the decoder falls behind
        Send(PKT_VIDEO_ACK, BytesOf(VideoAckPayload{.frame_id = fa.frame_id}));
        Decoded d;
        const bool ok = Decode(fa, d);
        lk.lock();
        if (!ok) continue;
        to_show_.push_back(std::move(d));
        work_cv_.notify_all();
    }
}

void RemoteViewer::ShowLoop() {
    std::unique_lock lk(work_mtx_);
    while (true) {
        work_cv_.wait(lk, [this] { return !running_.load() || !to_show_.empty(); });
        if (!running_.load()) return;
        Decoded d = std::move(to_show_.front());
        to_show_.pop_front();
        lk.unlock();
        work_cv_.notify_all();
        Show(d);
        lk.lock();
    }
}

bool RemoteViewer::Decode(const FrameAssembly& fa, Decoded& out) {
    if (!got_first_keyframe_ && !fa.is_keyframe) {
        {
            const int64_t now = NowMs();
            std::lock_guard<std::mutex> lk(rx_mtx_);
            if (now - last_idr_req_ms_ <= 500) return false;
            last_idr_req_ms_ = now;
        }
        RequestKeyFrame();
        return false;
    }
    if (fa.is_keyframe) got_first_keyframe_ = true;

    size_t total_len = 0;
    for (const auto& f : fa.frags) total_len += f.size();
    std::vector<uint8_t> annexb;
    annexb.reserve(total_len);
    for (const auto& f : fa.frags) Append(annexb, f);

    out.started = std::chrono::steady_clock::now();
    const uint8_t incoming_codec = (fa.codec_id == CODEC_H265) ? CODEC_H265 : CODEC_H264;
    if (incoming_codec != decoder_.CodecType()) {
        const uint32_t init_w = fa.width ? fa.width : 1920;
        const uint32_t init_h = fa.height ? fa.height : 1080;
        Logf("Viewer", "Switching decoder codec %u -> %u (%ux%u)", decoder_.CodecType(), incoming_codec, init_w, init_h);
        decoder_.Initialize(init_w, init_h, incoming_codec);
        last_in_w_ = fa.width;
        last_in_h_ = fa.height;
        if (!fa.is_keyframe) {
            RequestKeyFrame();
            return false;
        }
    } else if (fa.width > 0 && fa.height > 0 && (fa.width != last_in_w_ || fa.height != last_in_h_)) {
        if (last_in_w_ != 0) decoder_.ResetForStreamChange();
        last_in_w_ = fa.width;
        last_in_h_ = fa.height;
    }
    if (!decoder_.Begin(annexb.data(), annexb.size(), out.picture, fa.is_keyframe, fa.is_full_range)) return false;
    out.frame_id = fa.frame_id;
    out.width = fa.width;
    out.height = fa.height;
    out.encode_ms = fa.encode_ms;
    out.codec = decoder_.CodecType();
    out.hw = decoder_.IsHardware();
    out.is_keyframe = fa.is_keyframe;
    out.bytes = total_len;
    return true;
}

void RemoteViewer::Show(Decoded& d) {
    const uint32_t out_w = d.picture.width, out_h = d.picture.height; // the decoder may have fitted it to the window
    if (!PlatformH264Decoder::Finish(d.picture, shown_bgra_) || out_w == 0 || out_h == 0) return;
    const double dec_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - d.started).count();
    const uint32_t pic_w = d.width ? d.width : out_w, pic_h = d.height ? d.height : out_h;
    if (on_frame_) on_frame_(shown_bgra_.data(), out_w, out_h);

    const double half_rtt = transport_->GetStats().rtt_ms * 0.5;
    std::lock_guard<std::mutex> lk(stats_mtx_);
    if (stats_.width != pic_w || stats_.height != pic_h || stats_.active_codec != d.codec) {
        Logf("Viewer", "Decoded stream changed: %ux%u -> %ux%u codec=%s (%s) frame_id=%u kf=%d",
             stats_.width, stats_.height, pic_w, pic_h, d.codec == CODEC_H265 ? "H265" : "H264", d.hw ? "HW" : "SW",
             d.frame_id, d.is_keyframe ? 1 : 0);
    }
    stat_frames_++;
    stat_bytes_ += d.bytes;
    stats_.width = pic_w;
    stats_.height = pic_h;
    stats_.active_codec = d.codec;
    stats_.is_hw_decoder = d.hw;
    stats_.encode_ms = d.encode_ms;
    stats_.decode_ms = dec_ms;
    stats_.frame_delay_ms = d.encode_ms + half_rtt + dec_ms;
}

void RemoteViewer::OnPacket(const UdpHeader& hdr, Bytes payload) {
    switch (hdr.type) {
    case PKT_VIDEO_FRAG:
        if (const auto fh = ReadAs<VideoFragHeader>(payload)) OnVideoFrag(hdr, *fh, payload.subspan(sizeof(*fh)));
        break;
    case PKT_VIDEO_FEC:
        if (const auto fh = ReadAs<VideoFecHeader>(payload)) OnVideoFec(hdr, *fh, payload.subspan(sizeof(*fh)));
        break;
    case PKT_AUDIO_FRAME:
        audio_.OnFrame(payload);
        break;
    case PKT_AUDIO_STATE:
        if (const auto st = ReadAs<AudioStatePayload>(payload)) audio_.OnState(*st);
        break;
    case PKT_SVC_DATA:
        svc_channel_.OnDataPacket(payload);
        break;
    case PKT_SVC_ACK:
        svc_channel_.OnAckPacket(payload);
        break;
    case PKT_CLIPBOARD:
        if (on_clipboard_ && !payload.empty() && !clipboard_.PeerSendsPieces()) on_clipboard_(std::string(TextOf(payload)));
        break;
    case PKT_DISPLAY_LIST:
        if (!on_displays_) break;
        if (const auto list = ReadAs<DisplayListPayload>(payload)) {
            on_displays_(*list);
        } else if (constexpr size_t kOldEntry = offsetof(DisplayInfoWire, name);
                   payload.size() >= 8 + kMaxDisplays * kOldEntry) {
            // Hosts from before DisplayInfoWire::name
            DisplayListPayload dl{};
            std::memcpy(&dl, payload.data(), 8);
            for (size_t i = 0; i < std::min(dl.count, kMaxDisplays); ++i) {
                std::memcpy(&dl.displays[i], payload.data() + 8 + i * kOldEntry, kOldEntry);
            }
            on_displays_(dl);
        }
        break;
    case PKT_PRIVACY_STATE:
        if (const auto ps = ReadAs<PrivacyScreenPayload>(payload); ps && on_privacy_) on_privacy_(ps->enable != 0, ps->supported != 0);
        break;
    case PKT_CURSOR_SHAPE:
        if (const auto cp = ReadAs<CursorShapePayload>(payload); cp && on_cursor_) on_cursor_(*cp);
        break;
    case PKT_STREAM_META:
        if (const auto sm = ReadAs<StreamMetaPayload>(payload); sm && on_meta_) on_meta_(*sm);
        break;
    case PKT_HOST_STATUS:
        if (const auto hs = ReadAs<HostStatusPayload>(payload); hs && on_host_status_) on_host_status_(*hs);
        break;
    case PKT_HOST_UPDATE:
        if (const auto hu = ReadAs<HostUpdatePayload>(payload); hu && on_host_update_) on_host_update_(*hu);
        break;
    case PKT_HOST_PERF:
        if (const auto hp = ReadAs<HostPerfPayload>(payload)) OnHostPerf(*hp);
        break;
    case PKT_WALLPAPER_CHUNK:
        if (const auto wh = ReadAs<WallpaperChunkHeader>(payload)) OnWallpaperChunk(*wh, payload.subspan(sizeof(*wh)));
        break;
    default:
        break;
    }
}

void RemoteViewer::OnHostPerf(HostPerfPayload hp) {
    hp.host_version[sizeof(hp.host_version) - 1] = 0;
    // The seconds with real motion matter; an idle one only now and then
    const int64_t now = NowMs();
    const bool motion = hp.changed_permille >= 20;
    if (now - last_perf_log_ms_ < (motion ? 900 : 10000)) return;
    last_perf_log_ms_ = now;
    Logf("Viewer", "HostPerf v%s capture=%ufps sent=%ufps enc=%.1fms held=%ums gap=%ums changed=%.1f%% rate=%ukbps width=%u",
         hp.host_version, hp.capture_fps, hp.sent_fps, hp.encode_ms_x10 / 10.0, hp.held_ms, hp.longest_gap_ms,
         hp.changed_permille / 10.0, hp.rate_kbps, hp.width);
}

void RemoteViewer::OnWallpaperChunk(const WallpaperChunkHeader& wh, Bytes data) {
    if (wh.chunk_count == 0 || wh.chunk_idx >= wh.chunk_count || wh.total_size == 0 || wh.total_size > 512 * 1024) return;
    std::vector<uint8_t> complete_jpeg;
    {
        std::lock_guard<std::mutex> lk(wp_mtx_);
        if (wp_total_size_ != wh.total_size || wp_chunk_count_ != wh.chunk_count) {
            wp_total_size_ = wh.total_size;
            wp_chunk_count_ = wh.chunk_count;
            wp_received_ = 0;
            wp_chunks_.assign(wh.chunk_count, {});
            wp_mask_.assign(wh.chunk_count, false);
        }
        if (wh.chunk_idx < wp_mask_.size() && !wp_mask_[wh.chunk_idx]) { // empty once complete
            wp_chunks_[wh.chunk_idx].assign(data.begin(), data.end());
            wp_mask_[wh.chunk_idx] = true;
            wp_received_++;
        }
        if (wp_received_ == wp_chunk_count_ && !wp_chunks_.empty()) {
            complete_jpeg.reserve(wp_total_size_);
            for (const auto& c : wp_chunks_) Append(complete_jpeg, c);
            wp_chunks_.clear();
            wp_mask_.clear();
        }
    }
    if (!complete_jpeg.empty() && on_wallpaper_) {
        Logf("Viewer", "Received remote desktop wallpaper JPEG (%zu bytes)", complete_jpeg.size());
        on_wallpaper_(complete_jpeg);
    }
}

// The frame that a fragment or parity packet belongs to, set up from whichever arrives first. Null if the frame has
// been shown or given up already, or if the packet does not fit to it.
template <class Header>
RemoteViewer::FrameAssembly* RemoteViewer::AssemblyFor(const UdpHeader& hdr, const Header& h) {
    const uint32_t frame_id = h.frame_id;
    const uint16_t frag_count = h.frag_count;
    if (frag_count == 0 || frame_id <= last_delivered_frame_id_) return nullptr;
    const auto [it, added] = assemblies_.try_emplace(frame_id);
    FrameAssembly& fa = it->second;
    const int64_t now = NowMs();
    if (added) {
        const auto codec = static_cast<uint8_t>(h.codec_id & 0xFFu);
        fa.frame_id = frame_id;
        fa.frag_count = frag_count;
        fa.width = h.width;
        fa.height = h.height;
        fa.encode_ms = h.encode_ms;
        fa.codec_id = codec ? codec : CODEC_H264;
        fa.is_full_range = (h.codec_id & 0x0100u) != 0;
        fa.is_keyframe = (hdr.flags & FLAG_KEYFRAME) != 0;
        fa.first_rx_ms = now;
        fa.frags.resize(frag_count);
        fa.received_mask.assign(frag_count, false);
    }
    if (frag_count != fa.frag_count) return nullptr;
    fa.last_rx_ms = now;
    return &fa;
}

void RemoteViewer::OnVideoFrag(const UdpHeader& hdr, const VideoFragHeader& fh, Bytes data) {
    if (fh.frag_idx >= fh.frag_count) return;

    std::vector<FrameAssembly> ready;
    {
        std::lock_guard<std::mutex> lk(rx_mtx_);
        FrameAssembly* fa = AssemblyFor(hdr, fh);
        if (!fa) return;
        fa->seen_end = std::max<uint16_t>(fa->seen_end, fh.frag_idx + 1);
        if (!fa->received_mask[fh.frag_idx]) {
            fa->frags[fh.frag_idx].assign(data.begin(), data.end());
            fa->received_mask[fh.frag_idx] = true;
            fa->received_count++;
            std::lock_guard<std::mutex> slk(stats_mtx_);
            stat_rx_frags_++;
        }
        if (!fa->fec_packets.empty()) TryFecRecovery(*fa);
        if (fa->Complete()) ready = TakeReadyFrames();
    }
    Enqueue(std::move(ready));
}

void RemoteViewer::OnVideoFec(const UdpHeader& hdr, const VideoFecHeader& fh, Bytes data) {
    const auto xor_len = ReadAs<uint16_t>(data);
    if (!xor_len || fh.group_count == 0) return;
    const Bytes parity = data.subspan(sizeof(*xor_len));
    if (parity.size() < fh.max_frag_len) return;

    std::vector<FrameAssembly> ready;
    {
        std::lock_guard<std::mutex> lk(rx_mtx_);
        FrameAssembly* fa = AssemblyFor(hdr, fh);
        if (!fa) return;
        fa->seen_end = fa->frag_count; // parity follows the last fragment
        fa->fec_packets.push_back({
            .group_start_idx = fh.group_start_idx,
            .group_count = fh.group_count,
            .max_frag_len = fh.max_frag_len,
            .xor_len = *xor_len,
            .parity_data = {parity.begin(), parity.begin() + fh.max_frag_len},
        });
        TryFecRecovery(*fa);
        if (fa->Complete()) ready = TakeReadyFrames();
    }
    Enqueue(std::move(ready));
}

void RemoteViewer::WatchdogLoop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        if (!running_.load()) break;
        svc_channel_.TickRetransmit();
        clipboard_.SendPiece(svc_channel_);

        int64_t now = NowMs();
        std::vector<std::vector<uint8_t>> nack_pkts;
        bool need_idr = false;

        {
            std::lock_guard<std::mutex> lk(rx_mtx_);
            for (auto it = assemblies_.begin(); it != assemblies_.end();) {
                auto& fa = it->second;
                int64_t age = now - fa.first_rx_ms;
                if (fa.Complete()) { // waiting for an earlier frame
                    ++it;
                    continue;
                }
                // Large frames may take long on a slow link: only give up when nothing arrives any more
                const int64_t silent = now - fa.last_rx_ms;
                if (silent > 220 || age > 3000) {
                    // Frame timed out -> drop and ask for IDR if needed
                    last_delivered_frame_id_ = std::max(last_delivered_frame_id_, fa.frame_id);
                    const uint32_t lost = fa.frag_count - fa.received_count; // before fa is gone
                    it = assemblies_.erase(it);
                    need_idr = true;
                    std::lock_guard<std::mutex> slk(stats_mtx_);
                    dropped_frames_++;
                    stat_lost_frags_ += lost;
                    continue;
                }
                if (age >= 20 && (now - fa.last_nack_ms >= 35)) {
                    std::vector<uint16_t> missing;
                    // Fragments behind the newest one are probably still on their way
                    const uint16_t end = silent >= 30 ? fa.frag_count : fa.seen_end;
                    for (uint16_t i = 0; i < end && missing.size() < 32; ++i) {
                        if (!fa.received_mask[i]) missing.push_back(i);
                    }
                    if (!missing.empty()) {
                        fa.last_nack_ms = now;
                        std::vector<uint8_t> np;
                        Append(np, VideoNackHeader{.frame_id = fa.frame_id, .missing_count = static_cast<uint16_t>(missing.size())});
                        for (const uint16_t idx : missing) Append(np, idx);
                        nack_pkts.push_back(std::move(np));
                    }
                }
                ++it;
            }
            if (need_idr && (now - last_idr_req_ms_ >= 500)) {
                last_idr_req_ms_ = now;
            } else {
                need_idr = false;
            }
        }

        for (const auto& np : nack_pkts) {
            Send(PKT_VIDEO_NACK, np);
            std::lock_guard<std::mutex> slk(stats_mtx_);
            nack_sent_++;
        }
        if (need_idr) {
            RequestKeyFrame();
        }

        // Update 1-second rolling stats
        {
            std::lock_guard<std::mutex> lk(stats_mtx_);
            if (now - stat_window_start_ms_ >= 1000) {
                double dt = static_cast<double>(now - stat_window_start_ms_) / 1000.0;
                stats_.render_fps = stat_frames_ / dt;
                stats_.bitrate_mbps = (stat_bytes_ * 8.0) / (dt * 1000000.0);
                uint64_t denom = stat_rx_frags_ + stat_lost_frags_;
                stats_.loss_rate_pct = (denom > 0) ? (100.0 * static_cast<double>(stat_lost_frags_) / static_cast<double>(denom)) : 0.0;
                stats_.fec_recovered_frags = fec_recovered_;
                stats_.nack_sent = nack_sent_;
                stats_.dropped_frames = dropped_frames_;
                stat_window_start_ms_ = now;
                stat_frames_ = 0;
                stat_bytes_ = 0;
                stat_rx_frags_ = 0;
                stat_lost_frags_ = 0;

                if (now - last_stats_log_ms_ >= 3000) {
                    last_stats_log_ms_ = now;
                    auto ts = transport_ ? transport_->GetStats() : TransportStats{};
                    Logf("Viewer", "Stats mode=%d addr=%s rtt=%.1fms fps=%.1f bw=%.2fMbps loss=%.1f%% enc=%.0fms dec=%.1fms drop=%llu nack=%llu",
                         static_cast<int>(ts.mode), ts.active_remote_addr.c_str(), ts.rtt_ms,
                         stats_.render_fps, stats_.bitrate_mbps, stats_.loss_rate_pct,
                         stats_.encode_ms, stats_.decode_ms,
                         static_cast<unsigned long long>(stats_.dropped_frames),
                         static_cast<unsigned long long>(stats_.nack_sent));
                }
            }
        }
    }
}

ViewerRuntimeStats RemoteViewer::GetStats() const {
    std::lock_guard<std::mutex> lk(stats_mtx_);
    ViewerRuntimeStats s = stats_;
    if (transport_) s.transport = transport_->GetStats();
    return s;
}

} // namespace openremote
