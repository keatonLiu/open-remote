#include "remote_viewer.h"
#include "logger.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace openremote {

namespace {

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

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
    svc_channel_.Reset(transport_, [this](uint8_t svc_id, uint8_t op, uint32_t stream_id,
                                          const uint8_t* data, size_t len) {
        if (svc_id == SVC_WALLPAPER) {
            if (wp_jpeg_.size() + len > stream_id || stream_id > 4 * 1024 * 1024) return;
            wp_jpeg_.insert(wp_jpeg_.end(), data, data + len);
            if (wp_jpeg_.size() == stream_id && on_wallpaper_) {
                Logf("Viewer", "Received the wallpaper (%zu bytes)", wp_jpeg_.size());
                on_wallpaper_(wp_jpeg_);
            }
            return;
        }
        ServiceCallback cb;
        {
            std::lock_guard<std::mutex> lk(svc_cb_mtx_);
            cb = on_svc_;
        }
        if (cb) cb(svc_id, op, stream_id, data, len);
    });

    if (!transport_->StartSession(ROLE_VIEWER, peer,
            [this](const UdpHeader& hdr, const uint8_t* payload, size_t len) {
                OnPacket(hdr, payload, len);
            })) {
        decoder_.Shutdown();
        return false;
    }

    audio_.Start([this, transport](uint8_t type, const void* data, size_t len) {
        transport->SendAppPacket(type, FLAG_NONE, data, static_cast<uint16_t>(len), pkt_seq_.fetch_add(1));
    });
    running_.store(true);
    watchdog_thread_ = std::thread(&RemoteViewer::WatchdogLoop, this);
    return true;
}

void RemoteViewer::Stop() {
    running_.store(false);
    audio_.Stop();
    svc_channel_.Clear();
    if (watchdog_thread_.joinable()) {
        watchdog_thread_.join();
    }
    if (transport_) {
        transport_->StopSession();
        transport_ = nullptr;
    }
    std::lock_guard<std::mutex> lk(dec_mtx_);
    decoder_.Shutdown();
}

void RemoteViewer::SendInputEvent(const InputEventPayload& ev, bool critical) {
    if (!running_.load() || !transport_) return;
    // Reuse identical seq on redundant duplicate so RemoteHost deduplicates cleanly (zero double clicks!)
    uint32_t seq = pkt_seq_.fetch_add(1);
    transport_->SendAppPacket(PKT_INPUT_EVENT, FLAG_NONE, &ev, sizeof(ev), seq);
    if (critical) {
        transport_->SendAppPacket(PKT_INPUT_EVENT, FLAG_NONE, &ev, sizeof(ev), seq);
    }
}

void RemoteViewer::SendClipboard(const std::string& utf8_text) {
    if (!running_.load() || !transport_ || utf8_text.empty()) return;
    uint16_t len = static_cast<uint16_t>(std::min<size_t>(utf8_text.size(), kMaxUdpPayload));
    transport_->SendAppPacket(PKT_CLIPBOARD, FLAG_NONE, utf8_text.data(), len, pkt_seq_.fetch_add(1));
}

void RemoteViewer::SendQosConfig(const QosConfigPayload& cfg) {
    if (!running_.load() || !transport_) return;
    uint32_t seq = pkt_seq_.fetch_add(1);
    Logf("Viewer", "TX PKT_QOS_CONFIG bitrate=%ukbps fps=%u max=%ux%u seq=%u",
         cfg.target_bitrate_kbps, cfg.target_fps, cfg.max_width, cfg.max_height, seq);
    transport_->SendAppPacket(PKT_QOS_CONFIG, FLAG_NONE, &cfg, sizeof(cfg), seq);
    transport_->SendAppPacket(PKT_QOS_CONFIG, FLAG_NONE, &cfg, sizeof(cfg), seq);
}

void RemoteViewer::SwitchDisplay(uint8_t display_index, uint32_t display_id, bool take_focus) {
    if (!running_.load() || !transport_) return;
    SwitchDisplayPayload sp{};
    sp.display_index = display_index;
    sp.display_id = display_id;
    sp.take_focus = take_focus ? 1 : 0;
    uint32_t seq = pkt_seq_.fetch_add(1);
    Logf("Viewer", "TX PKT_SWITCH_DISPLAY idx=%u id=%u seq=%u", display_index, display_id, seq);
    transport_->SendAppPacket(PKT_SWITCH_DISPLAY, FLAG_NONE, &sp, sizeof(sp), seq);
    transport_->SendAppPacket(PKT_SWITCH_DISPLAY, FLAG_NONE, &sp, sizeof(sp), seq);
}

void RemoteViewer::SetVirtualDisplay(bool enable, uint16_t width, uint16_t height) {
    if (!running_.load() || !transport_) return;
    VirtualDisplayPayload vp{};
    vp.enable = enable ? 1 : 0;
    vp.width = width;
    vp.height = height;
    uint32_t seq = pkt_seq_.fetch_add(1);
    Logf("Viewer", "TX PKT_VIRTUAL_DISPLAY enable=%u %ux%u seq=%u", vp.enable, width, height, seq);
    transport_->SendAppPacket(PKT_VIRTUAL_DISPLAY, FLAG_NONE, &vp, sizeof(vp), seq);
    transport_->SendAppPacket(PKT_VIRTUAL_DISPLAY, FLAG_NONE, &vp, sizeof(vp), seq);
}

void RemoteViewer::SetPrivacyScreen(bool enable) {
    if (!running_.load() || !transport_) return;
    PrivacyScreenPayload pp{};
    pp.enable = enable ? 1 : 0;
    transport_->SendAppPacket(PKT_PRIVACY_SCREEN, FLAG_NONE, &pp, sizeof(pp), pkt_seq_.fetch_add(1));
    transport_->SendAppPacket(PKT_PRIVACY_SCREEN, FLAG_NONE, &pp, sizeof(pp), pkt_seq_.fetch_add(1));
}

void RemoteViewer::RequestKeyFrame() {
    if (!running_.load() || !transport_) return;
    uint32_t dummy = 1;
    transport_->SendAppPacket(PKT_REQUEST_IDR, FLAG_NONE, &dummy, sizeof(dummy), pkt_seq_.fetch_add(1));
}

void RemoteViewer::SetServiceCallback(ServiceCallback cb) {
    std::lock_guard<std::mutex> lk(svc_cb_mtx_);
    on_svc_ = std::move(cb);
}

bool RemoteViewer::SendServiceMessage(uint8_t svc_id, uint8_t op, uint32_t stream_id, const void* data, size_t len) {
    if (!running_.load()) return false;
    return svc_channel_.Send(svc_id, op, stream_id, data, len);
}

bool RemoteViewer::SendServiceString(uint8_t svc_id, uint8_t op, uint32_t stream_id, const std::string& str) {
    if (!running_.load()) return false;
    return svc_channel_.SendString(svc_id, op, stream_id, str);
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
    for (const auto& kv : assemblies_) {
        if (kv.second.is_keyframe && kv.second.Complete()) newest_key = kv.first;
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

void RemoteViewer::DeliverCompleteFrame(const FrameAssembly& fa) {
    if (transport_) {
        VideoAckPayload ack{};
        ack.frame_id = fa.frame_id;
        transport_->SendAppPacket(PKT_VIDEO_ACK, FLAG_NONE, &ack, sizeof(ack), pkt_seq_.fetch_add(1));
    }
    if (!got_first_keyframe_ && !fa.is_keyframe) {
        int64_t now = NowMs();
        if (now - last_idr_req_ms_ > 500) {
            last_idr_req_ms_ = now;
            RequestKeyFrame();
        }
        return;
    }
    if (fa.is_keyframe) {
        got_first_keyframe_ = true;
    }

    size_t total_len = 0;
    for (const auto& f : fa.frags) total_len += f.size();
    std::vector<uint8_t> annexb;
    annexb.reserve(total_len);
    for (const auto& f : fa.frags) {
        annexb.insert(annexb.end(), f.begin(), f.end());
    }

    uint32_t out_w = 0, out_h = 0;
    int64_t t0 = NowMs();
    bool decoded = false;
    uint8_t active_codec = CODEC_H264;
    bool hw_dec = false;
    {
        std::lock_guard<std::mutex> lk(dec_mtx_);
        uint8_t incoming_codec = (fa.codec_id == CODEC_H265) ? CODEC_H265 : CODEC_H264;
        if (incoming_codec != decoder_.CodecType()) {
            uint32_t init_w = fa.width ? fa.width : 1920;
            uint32_t init_h = fa.height ? fa.height : 1080;
            Logf("Viewer", "Switching decoder codec %u -> %u (%ux%u)",
                 decoder_.CodecType(), incoming_codec, init_w, init_h);
            decoder_.Initialize(init_w, init_h, incoming_codec);
            last_in_w_ = fa.width;
            last_in_h_ = fa.height;
            if (!fa.is_keyframe) {
                RequestKeyFrame();
                return;
            }
        } else if (fa.width > 0 && fa.height > 0 && (fa.width != last_in_w_ || fa.height != last_in_h_)) {
            if (last_in_w_ != 0) {
                decoder_.ResetForStreamChange();
            }
            last_in_w_ = fa.width;
            last_in_h_ = fa.height;
        }
        decoded = decoder_.DecodeAnnexB(annexb.data(), annexb.size(), decode_bgra_, out_w, out_h,
                                        fa.is_keyframe, fa.is_full_range);
        active_codec = decoder_.CodecType();
        hw_dec = decoder_.IsHardware();
    }
    double dec_ms = static_cast<double>(std::max<int64_t>(0, NowMs() - t0));

    if (decoded && out_w > 0 && out_h > 0) {
        // What the host sent; the decoder may have fitted it to the window
        const uint32_t pic_w = fa.width ? fa.width : out_w, pic_h = fa.height ? fa.height : out_h;
        if (stats_.width != pic_w || stats_.height != pic_h || stats_.active_codec != active_codec) {
            Logf("Viewer", "Decoded stream changed: %ux%u -> %ux%u codec=%s (%s) frame_id=%u kf=%d",
                 stats_.width, stats_.height, pic_w, pic_h,
                 active_codec == CODEC_H265 ? "H265" : "H264",
                 hw_dec ? "HW" : "SW",
                 fa.frame_id, fa.is_keyframe ? 1 : 0);
        }
        if (on_frame_) {
            on_frame_(decode_bgra_.data(), out_w, out_h);
        }
        std::lock_guard<std::mutex> lk(stats_mtx_);
        stat_frames_++;
        stat_bytes_ += total_len;
        stats_.width = pic_w;
        stats_.height = pic_h;
        stats_.active_codec = active_codec;
        stats_.is_hw_decoder = hw_dec;
        stats_.encode_ms = fa.encode_ms;
        stats_.decode_ms = dec_ms;
        double half_rtt = transport_ ? (transport_->GetStats().rtt_ms * 0.5) : 0.0;
        stats_.frame_delay_ms = fa.encode_ms + half_rtt + dec_ms;
    }
}

void RemoteViewer::OnPacket(const UdpHeader& hdr, const uint8_t* payload, size_t len) {
    if (hdr.type == PKT_HOST_PERF && len >= sizeof(HostPerfPayload)) {
        HostPerfPayload hp{};
        std::memcpy(&hp, payload, sizeof(hp));
        hp.host_version[sizeof(hp.host_version) - 1] = 0;
        // The seconds with real motion matter; an idle one only now and then
        const int64_t now = NowMs();
        const bool motion = hp.changed_permille >= 20;
        if (now - last_perf_log_ms_ >= (motion ? 900 : 10000)) {
            last_perf_log_ms_ = now;
            Logf("Viewer", "HostPerf v%s capture=%ufps sent=%ufps enc=%.1fms held=%ums gap=%ums changed=%.1f%% rate=%ukbps width=%u",
                 hp.host_version, hp.capture_fps, hp.sent_fps, hp.encode_ms_x10 / 10.0, hp.held_ms, hp.longest_gap_ms,
                 hp.changed_permille / 10.0, hp.rate_kbps, hp.width);
        }
        return;
    }
    if (hdr.type == PKT_AUDIO_FRAME) {
        audio_.OnFrame(payload, len);
        return;
    }
    if (hdr.type == PKT_AUDIO_STATE && len >= sizeof(AudioStatePayload)) {
        AudioStatePayload st{};
        std::memcpy(&st, payload, sizeof(st));
        audio_.OnState(st);
        return;
    }
    if (hdr.type == PKT_CLIPBOARD) {
        if (on_clipboard_ && len > 0) {
            on_clipboard_(std::string(reinterpret_cast<const char*>(payload), len));
        }
        return;
    }
    if (hdr.type == PKT_SVC_DATA) {
        svc_channel_.OnDataPacket(payload, len);
        return;
    }
    if (hdr.type == PKT_SVC_ACK) {
        svc_channel_.OnAckPacket(payload, len);
        return;
    }
    if (hdr.type == PKT_DISPLAY_LIST) {
        if (on_displays_) {
            DisplayListPayload dl{};
            if (len >= sizeof(DisplayListPayload)) {
                std::memcpy(&dl, payload, sizeof(dl));
                on_displays_(dl);
            } else if (len >= 8 + kMaxDisplays * 14) {
                // Backward-compatible parse for hosts without DisplayInfoWire::name[32] (120-byte legacy payload)
                std::memcpy(&dl.count, payload, 8);
                uint8_t cnt = std::min<uint8_t>(dl.count, kMaxDisplays);
                for (uint8_t i = 0; i < cnt; ++i) {
                    std::memcpy(&dl.displays[i], payload + 8 + i * 14, 14);
                }
                on_displays_(dl);
            }
        }
        return;
    }
    if (hdr.type == PKT_PRIVACY_STATE && len >= sizeof(PrivacyScreenPayload)) {
        if (on_privacy_) {
            PrivacyScreenPayload ps{};
            std::memcpy(&ps, payload, sizeof(ps));
            on_privacy_(ps.enable != 0, ps.supported != 0);
        }
        return;
    }
    if (hdr.type == PKT_CURSOR_SHAPE && len >= sizeof(CursorShapePayload)) {
        if (on_cursor_) {
            CursorShapePayload cp{};
            std::memcpy(&cp, payload, sizeof(cp));
            on_cursor_(cp);
        }
        return;
    }
    if (hdr.type == PKT_STREAM_META && len >= sizeof(StreamMetaPayload)) {
        if (on_meta_) {
            StreamMetaPayload sm{};
            std::memcpy(&sm, payload, sizeof(sm));
            on_meta_(sm);
        }
        return;
    }
    if (hdr.type == PKT_HOST_STATUS && len >= sizeof(HostStatusPayload)) {
        if (on_host_status_) {
            HostStatusPayload hs{};
            std::memcpy(&hs, payload, sizeof(hs));
            on_host_status_(hs);
        }
        return;
    }
    if (hdr.type == PKT_HOST_UPDATE && len >= sizeof(HostUpdatePayload)) {
        if (on_host_update_) {
            HostUpdatePayload hu{};
            std::memcpy(&hu, payload, sizeof(hu));
            on_host_update_(hu);
        }
        return;
    }
    if (hdr.type == PKT_WALLPAPER_CHUNK && len >= sizeof(WallpaperChunkHeader)) {
        WallpaperChunkHeader wh{};
        std::memcpy(&wh, payload, sizeof(wh));
        if (wh.chunk_count == 0 || wh.chunk_idx >= wh.chunk_count || wh.total_size == 0 || wh.total_size > 512 * 1024) {
            return;
        }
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
                const uint8_t* chunk = payload + sizeof(WallpaperChunkHeader);
                size_t clen = len - sizeof(WallpaperChunkHeader);
                wp_chunks_[wh.chunk_idx].assign(chunk, chunk + clen);
                wp_mask_[wh.chunk_idx] = true;
                wp_received_++;
            }
            if (wp_received_ == wp_chunk_count_ && !wp_chunks_.empty()) {
                complete_jpeg.reserve(wp_total_size_);
                for (const auto& c : wp_chunks_) {
                    complete_jpeg.insert(complete_jpeg.end(), c.begin(), c.end());
                }
                wp_chunks_.clear();
                wp_mask_.clear();
            }
        }
        if (!complete_jpeg.empty() && on_wallpaper_) {
            Logf("Viewer", "Received remote desktop wallpaper JPEG (%zu bytes)", complete_jpeg.size());
            on_wallpaper_(complete_jpeg);
        }
        return;
    }

    if (hdr.type == PKT_VIDEO_FRAG && len >= sizeof(VideoFragHeader)) {
        VideoFragHeader fh{};
        std::memcpy(&fh, payload, sizeof(fh));
        if (fh.frag_count == 0 || fh.frag_idx >= fh.frag_count) return;

        std::vector<FrameAssembly> ready;
        {
            std::lock_guard<std::mutex> lk(rx_mtx_);
            if (fh.frame_id <= last_delivered_frame_id_) return; // Already rendered/skipped

            auto& fa = assemblies_[fh.frame_id];
            if (fa.frag_count == 0) {
                fa.frame_id = fh.frame_id;
                fa.frag_count = fh.frag_count;
                fa.width = fh.width;
                fa.height = fh.height;
                fa.encode_ms = fh.encode_ms;
                uint8_t cid = static_cast<uint8_t>(fh.codec_id & 0xFFu);
                fa.codec_id = cid ? cid : CODEC_H264;
                fa.is_full_range = (fh.codec_id & 0x0100u) != 0;
                fa.is_keyframe = (hdr.flags & FLAG_KEYFRAME) != 0;
                fa.first_rx_ms = NowMs();
                fa.frags.resize(fh.frag_count);
                fa.received_mask.assign(fh.frag_count, false);
            }

            if (fh.frag_count != fa.frag_count) return;
            fa.last_rx_ms = NowMs();
            fa.seen_end = std::max<uint16_t>(fa.seen_end, fh.frag_idx + 1);
            if (!fa.received_mask[fh.frag_idx]) {
                const uint8_t* chunk = payload + sizeof(VideoFragHeader);
                size_t clen = len - sizeof(VideoFragHeader);
                fa.frags[fh.frag_idx].assign(chunk, chunk + clen);
                fa.received_mask[fh.frag_idx] = true;
                fa.received_count++;
                std::lock_guard<std::mutex> slk(stats_mtx_);
                stat_rx_frags_++;
            }

            if (fa.received_count < fa.frag_count && !fa.fec_packets.empty()) {
                TryFecRecovery(fa);
            }

            if (fa.Complete()) ready = TakeReadyFrames();
        }
        for (const auto& f : ready) DeliverCompleteFrame(f);
        return;
    }

    if (hdr.type == PKT_VIDEO_FEC && len >= sizeof(VideoFecHeader) + sizeof(uint16_t)) {
        VideoFecHeader fech{};
        std::memcpy(&fech, payload, sizeof(fech));
        if (fech.frag_count == 0 || fech.group_count == 0) return;

        uint16_t xor_len = 0;
        std::memcpy(&xor_len, payload + sizeof(VideoFecHeader), sizeof(uint16_t));
        const uint8_t* pdata = payload + sizeof(VideoFecHeader) + sizeof(uint16_t);
        size_t plen = len - sizeof(VideoFecHeader) - sizeof(uint16_t);
        if (plen < fech.max_frag_len) return;

        std::vector<FrameAssembly> ready;
        {
            std::lock_guard<std::mutex> lk(rx_mtx_);
            if (fech.frame_id <= last_delivered_frame_id_) return;

            auto& fa = assemblies_[fech.frame_id];
            if (fa.frag_count == 0) {
                fa.frame_id = fech.frame_id;
                fa.frag_count = fech.frag_count;
                fa.width = fech.width;
                fa.height = fech.height;
                fa.encode_ms = fech.encode_ms;
                uint8_t cid = static_cast<uint8_t>(fech.codec_id & 0xFFu);
                fa.codec_id = cid ? cid : CODEC_H264;
                fa.is_full_range = (fech.codec_id & 0x0100u) != 0;
                fa.is_keyframe = (hdr.flags & FLAG_KEYFRAME) != 0;
                fa.first_rx_ms = NowMs();
                fa.frags.resize(fech.frag_count);
                fa.received_mask.assign(fech.frag_count, false);
            }

            fa.last_rx_ms = NowMs();
            fa.seen_end = fa.frag_count; // parity follows the last fragment
            FecParityPacket fp;
            fp.group_start_idx = fech.group_start_idx;
            fp.group_count = fech.group_count;
            fp.max_frag_len = fech.max_frag_len;
            fp.xor_len = xor_len;
            fp.parity_data.assign(pdata, pdata + fech.max_frag_len);
            fa.fec_packets.push_back(std::move(fp));

            TryFecRecovery(fa);
            if (fa.Complete()) ready = TakeReadyFrames();
        }
        for (const auto& f : ready) DeliverCompleteFrame(f);
    }
}

void RemoteViewer::WatchdogLoop() {
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        if (!running_.load()) break;
        svc_channel_.TickRetransmit();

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
                    if (fa.frame_id > last_delivered_frame_id_) {
                        last_delivered_frame_id_ = fa.frame_id;
                    }
                        it = assemblies_.erase(it);
                        need_idr = true;
                        std::lock_guard<std::mutex> slk(stats_mtx_);
                        dropped_frames_++;
                        stat_lost_frags_ += (fa.frag_count > fa.received_count) ? (fa.frag_count - fa.received_count) : 1;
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
                        std::vector<uint8_t> np(sizeof(VideoNackHeader) + missing.size() * sizeof(uint16_t));
                        VideoNackHeader nh{};
                        nh.frame_id = fa.frame_id;
                        nh.missing_count = static_cast<uint16_t>(missing.size());
                        std::memcpy(np.data(), &nh, sizeof(nh));
                        std::memcpy(np.data() + sizeof(nh), missing.data(), missing.size() * sizeof(uint16_t));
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
            transport_->SendAppPacket(PKT_VIDEO_NACK, FLAG_NONE, np.data(), static_cast<uint16_t>(np.size()), pkt_seq_.fetch_add(1));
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
