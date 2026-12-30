#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio_stream.h"
#include "clipboard_sync.h"
#include "fec_xor.h"
#include "platform_engine.h"
#include "protocol.h"
#include "reliable_channel.h"
#include "udp_transport.h"

namespace openremote {

struct ViewerRuntimeStats {
    TransportStats transport;
    uint32_t width = 0;
    uint32_t height = 0;
    double render_fps = 0.0;
    double bitrate_mbps = 0.0;
    double encode_ms = 0.0;
    double decode_ms = 0.0;
    double frame_delay_ms = 0.0;
    double loss_rate_pct = 0.0;
    uint8_t active_codec = CODEC_H264;
    bool is_hw_decoder = false;
    uint64_t fec_recovered_frags = 0;
    uint64_t nack_sent = 0;
    uint64_t dropped_frames = 0;
};

class RemoteViewer {
public:
    using FrameCallback = std::function<void(const uint8_t* bgra, uint32_t width, uint32_t height)>;
    using ClipboardCallback = std::function<void(const std::string& utf8_text)>;
    using DisplayListCallback = std::function<void(const DisplayListPayload& list)>;
    using PrivacyStateCallback = std::function<void(bool enabled, bool supported)>;
    using CursorShapeCallback = std::function<void(const CursorShapePayload& cursor)>;
    using StreamMetaCallback = std::function<void(const StreamMetaPayload& meta)>;
    using WallpaperCallback = std::function<void(const std::vector<uint8_t>& jpeg_bytes)>;
    using ServiceCallback = std::function<void(uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data)>;

    using HostStatusCallback = std::function<void(const HostStatusPayload& status)>;
    using HostUpdateCallback = std::function<void(const HostUpdatePayload& update)>;

    RemoteViewer();
    ~RemoteViewer();

    // Set before Start()
    void SetHostStatusCallback(HostStatusCallback cb) { on_host_status_ = std::move(cb); }
    void SetHostUpdateCallback(HostUpdateCallback cb) { on_host_update_ = std::move(cb); } // before Start

    bool Start(UdpP2PTransport* transport, const PeerCandidates& peer,
               FrameCallback on_frame,
               ClipboardCallback on_clipboard = nullptr,
               DisplayListCallback on_displays = nullptr,
               PrivacyStateCallback on_privacy = nullptr,
               CursorShapeCallback on_cursor = nullptr,
               StreamMetaCallback on_meta = nullptr,
               WallpaperCallback on_wallpaper = nullptr);
    void Stop();
    bool IsRunning() const { return running_.load(); }

    void SendInputEvent(const InputEventPayload& ev, bool critical = false);
    bool SendClipboard(const std::string& utf8_text); // false: too long
    void SendQosConfig(const QosConfigPayload& cfg);
    void SwitchDisplay(uint8_t display_index, uint32_t display_id = 0, bool take_focus = false);
    void SetVirtualDisplay(bool enable, uint16_t width = 1920, uint16_t height = 1080);
    void SetPrivacyScreen(bool enable);
    void RequestKeyFrame();
    void SetViewSize(uint32_t w, uint32_t h) { decoder_.SetViewSize(w, h); } // pixels the picture is shown in

    // Sound of the remote computer. Settings may be changed any time, also before Start()
    AudioReceiver& Audio() { return audio_; }

    // Reliable multiplexed service channel (File Transfer / Terminal / Port Mapping / Quick Launch)
    void SetServiceCallback(ServiceCallback cb);
    bool SendServiceMessage(uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data);
    bool SendServiceString(uint8_t svc_id, uint8_t op, uint32_t stream_id, std::string_view text);
    size_t ServiceInFlightCount() const { return svc_channel_.InFlightCount(); }

    ViewerRuntimeStats GetStats() const;
    static bool IsHevcSupported() { return PlatformH264Decoder::IsHevcDecoderAvailable(); }

private:
    struct FrameAssembly {
        uint32_t frame_id = 0;
        uint16_t frag_count = 0;
        uint16_t received_count = 0;
        uint16_t width = 0;
        uint16_t height = 0;
        uint16_t encode_ms = 0;
        uint8_t codec_id = CODEC_H264;
        bool is_full_range = false;
        bool is_keyframe = false;
        int64_t first_rx_ms = 0;
        int64_t last_rx_ms = 0;
        uint16_t seen_end = 0; // one past the highest fragment the host has sent so far
        int64_t last_nack_ms = 0;
        std::vector<std::vector<uint8_t>> frags;
        std::vector<bool> received_mask;
        std::vector<FecParityPacket> fec_packets;

        bool Complete() const { return frag_count > 0 && received_count == frag_count; }
    };

    bool Send(uint8_t type, Bytes payload) { return transport_->SendAppPacket(type, FLAG_NONE, payload, pkt_seq_.fetch_add(1)); }
    uint32_t SendTwice(uint8_t type, Bytes payload); // one of them may get lost; the host tells them by their common number

    void OnPacket(const UdpHeader& hdr, Bytes payload);
    void OnVideoFrag(const UdpHeader& hdr, const VideoFragHeader& fh, Bytes data);
    void OnVideoFec(const UdpHeader& hdr, const VideoFecHeader& fh, Bytes data);
    void OnWallpaperChunk(const WallpaperChunkHeader& wh, Bytes data);
    void OnHostPerf(HostPerfPayload hp);
    template <class Header>
    FrameAssembly* AssemblyFor(const UdpHeader& hdr, const Header& h); // rx_mtx_ held
    void TryFecRecovery(FrameAssembly& fa);
    std::vector<FrameAssembly> TakeReadyFrames(); // rx_mtx_ held
    // Network thread -> decode thread -> show thread. The network never waits for the decoder, and the decoder starts
    // the next picture while the graphics card finishes the last one: together they keep up with 60 a second where
    // one after the other would not.
    struct Decoded {
        PlatformH264Decoder::Pending picture;
        uint32_t frame_id = 0, width = 0, height = 0; // as sent by the host
        uint16_t encode_ms = 0;
        uint8_t codec = 0;
        bool hw = false, is_keyframe = false;
        size_t bytes = 0;
        std::chrono::steady_clock::time_point started;
    };
    void Enqueue(std::vector<FrameAssembly> frames);
    void DecodeLoop();
    void ShowLoop();
    bool Decode(const FrameAssembly& fa, Decoded& out);
    void Show(Decoded& d);
    void WatchdogLoop();

    UdpP2PTransport* transport_ = nullptr;
    AudioReceiver audio_;
    PlatformH264Decoder decoder_;
    FrameCallback on_frame_;
    ClipboardCallback on_clipboard_;
    ClipboardSync clipboard_;
    DisplayListCallback on_displays_;
    PrivacyStateCallback on_privacy_;
    CursorShapeCallback on_cursor_;
    StreamMetaCallback on_meta_;
    WallpaperCallback on_wallpaper_;
    HostStatusCallback on_host_status_;
    HostUpdateCallback on_host_update_;
    std::mutex svc_cb_mtx_;
    ServiceCallback on_svc_;
    ReliableChannel svc_channel_;

    std::vector<uint8_t> wp_jpeg_; // as far as received
    std::mutex wp_mtx_; // the rest: from older hosts
    uint32_t wp_total_size_ = 0;
    uint16_t wp_chunk_count_ = 0;
    uint16_t wp_received_ = 0;
    std::vector<std::vector<uint8_t>> wp_chunks_;
    std::vector<bool> wp_mask_;

    std::atomic<bool> running_{false};
    std::atomic<uint32_t> pkt_seq_{1};
    std::thread watchdog_thread_;

    std::mutex rx_mtx_;
    std::map<uint32_t, FrameAssembly> assemblies_;
    uint32_t last_delivered_frame_id_ = 0;
    bool got_first_keyframe_ = false;
    int64_t last_idr_req_ms_ = 0;

    std::mutex work_mtx_;
    std::condition_variable work_cv_;
    std::deque<FrameAssembly> to_decode_;
    std::deque<Decoded> to_show_;
    std::thread decode_thread_;
    std::thread show_thread_;
    std::vector<uint8_t> shown_bgra_; // show thread
    uint16_t last_in_w_ = 0;
    uint16_t last_in_h_ = 0;
    int64_t last_stats_log_ms_ = 0;
    int64_t last_perf_log_ms_ = 0; // network thread

    mutable std::mutex stats_mtx_;
    ViewerRuntimeStats stats_;
    int64_t stat_window_start_ms_ = 0;
    uint32_t stat_frames_ = 0;
    uint64_t stat_bytes_ = 0;
    uint64_t stat_rx_frags_ = 0;
    uint64_t stat_lost_frags_ = 0;
    uint64_t fec_recovered_ = 0;
    uint64_t nack_sent_ = 0;
    uint64_t dropped_frames_ = 0;
};

} // namespace openremote
