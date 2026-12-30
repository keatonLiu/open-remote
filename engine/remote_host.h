#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio_stream.h"
#include "host_services.h"
#include "link_rate_controller.h"
#include "platform_engine.h"
#include "privacy_screen.h"
#include "protocol.h"
#include "reliable_channel.h"
#include "udp_transport.h"
#ifdef __APPLE__
#include "mac_virtual_display.h"
#endif

namespace openremote {

struct HostSessionConfig {
    uint32_t target_fps = 60;
    uint32_t target_bitrate_kbps = 8000;
    uint32_t max_width = 1920;
    uint32_t max_height = 1080;
    uint32_t motion_width = 0;  // size for motion if the picture is larger, see QosConfigPayload
    uint32_t motion_height = 0;
    uint32_t motion_above_pixels = 4500000; // up to here encoders keep 60 fps in full size
    uint8_t  codec_type = CODEC_H264; // 1 = H.264, 2 = H.265 (HEVC)
    bool fec_enabled = true;
    bool allow_input = true;
    bool initial_privacy_screen = false;
    std::vector<uint8_t> wallpaper_jpeg;
    std::function<void()> wake_display; // called from the stream thread whenever the display is asleep
};

struct HostRuntimeStats {
    TransportStats transport;
    uint32_t width = 0;
    uint32_t height = 0;
    int active_display = 0;
    int display_count = 1;
    bool privacy_enabled = false;
    double encode_fps = 0.0;
    double bitrate_mbps = 0.0;
    double avg_encode_ms = 0.0;
    uint64_t nack_rtx_sent = 0;
    std::string encoder_name;
};

class RemoteHost {
public:
    using ClipboardCallback = std::function<void(const std::string& utf8_text)>;

    RemoteHost();
    ~RemoteHost();

    bool Start(UdpP2PTransport* transport, const PeerCandidates& peer, const HostSessionConfig& cfg, ClipboardCallback on_clipboard = nullptr);
    void Stop();
    bool IsRunning() const { return running_.load(); }

    void SetAllowInput(bool allow) { allow_input_.store(allow); }
    void SetPrivacyScreen(bool enable);
    bool IsPrivacyScreenEnabled() const { return privacy_screen_.IsEnabled(); }
    void SendClipboard(const std::string& utf8_text);
    void SendUpdateState(uint8_t phase, uint8_t percent); // HostUpdatePhase
    HostRuntimeStats GetStats() const;

    // The displays just woke up: restart capture, since the old stream may be dead or frozen.
    void NotifyDisplayWoke() { if (running_.load()) capturer_.RequestRestart(); }

private:
    bool EnsureCapture();
    void SendHostStatus(uint8_t state);
    void StreamLoop();
    void OnPacket(const UdpHeader& hdr, const uint8_t* payload, size_t len);
    bool ReinitEncoderForCurrentDisplay();
    bool EncodeCaptured(const CapturedFrame& cap, bool force_keyframe, std::vector<uint8_t>& out, bool& is_keyframe);
    void SendDisplayList();
    void SendPrivacyState();
    void SendStreamMeta();
    void SendWallpaperIfPending();
    void PollAndSendCursorShape();
    void CursorLoop();
    void SendEncodedFrame(uint32_t frame_id, const std::vector<uint8_t>& annexb,
                          bool is_keyframe, uint32_t width, uint32_t height,
                          uint64_t capture_ts_us, uint16_t encode_ms);

    struct SentFrameCache {
        uint32_t frame_id = 0;
        std::vector<std::vector<uint8_t>> raw_frag_payloads;
        bool is_keyframe = false;
    };

    UdpP2PTransport* transport_ = nullptr;
    PlatformCapturer capturer_;
    AudioSender audio_;
    std::thread cursor_thread_;                 // reading the cursor can take several ms: never between frames
    std::atomic<bool> cursor_resend_{false};
    PlatformH264Encoder encoder_;
    PlatformH264Encoder motion_encoder_; // reduced size, for motion the link cannot carry in full resolution
    // 1 = full size, 2 = the viewer's screen size (if that is smaller), 3 = half, 4 = a third; stream thread only
    uint32_t shrink_ = 1;
    uint32_t fit_w_ = 0, fit_h_ = 0;     // size of step 2, 0 = there is none
    bool ReducedSize(uint32_t step, uint32_t& w, uint32_t& h) const;
    std::atomic<uint32_t> motion_width_{0};
    std::atomic<uint32_t> motion_height_{0};
    uint32_t motion_above_pixels_ = 4500000;
    std::vector<uint8_t> change_samples_; // stream thread only
    // Share of the picture (0..1) that differs from the previous call, from a grid of sample points
    double ChangedShare(const CapturedFrame& cap);
    PlatformH264Encoder& ActiveEncoder() { return shrink_ > 1 ? motion_encoder_ : encoder_; }
    PrivacyScreenController privacy_screen_;
    ReliableChannel svc_channel_;
    HostServices host_services_;
#ifdef __APPLE__
    MacVirtualDisplayController virtual_display_;
#endif
    ClipboardCallback on_clipboard_;

    std::atomic<bool> running_{false};
    std::atomic<bool> allow_input_{true};
    std::atomic<bool> force_idr_{true};
    std::atomic<bool> capture_ready_{false}; // capturer and encoder are both usable

    // Capture bring-up / recovery state (stream thread only)
    std::function<void()> wake_display_;
    int64_t capture_down_since_ms_ = 0; // 0 once a frame has been captured
    int64_t next_capture_try_ms_ = 0;
    int64_t last_wake_ms_ = 0;
    int64_t last_display_check_ms_ = 0;
    bool display_unavailable_ = false;
    int64_t last_status_ms_ = 0;
    int capture_attempts_ = 0;
    bool auto_virtual_tried_ = false;
    std::atomic<int> pending_display_switch_{-1};
    std::atomic<uint32_t> pending_display_switch_id_{0};
    std::atomic<bool> pending_display_focus_{false};
    std::atomic<int> pending_privacy_cmd_{-1}; // -1=none, 0=off, 1=on
    std::atomic<int> pending_virtual_disp_cmd_{-1}; // -1=none, 0=destroy, 1=create
    std::atomic<uint16_t> pending_virtual_w_{1920};
    std::atomic<uint16_t> pending_virtual_h_{1080};
    std::atomic<bool> pending_qos_update_{false};
    std::mutex qos_mtx_;
    QosConfigPayload pending_qos_{};
    std::vector<uint8_t> wallpaper_jpeg_;
    bool wallpaper_sent_ = false;
    std::atomic<uint32_t> target_fps_{60};
    std::atomic<uint32_t> target_bitrate_kbps_{8000};
    std::atomic<uint32_t> max_width_{1920};
    std::atomic<uint32_t> max_height_{1080};
    std::atomic<uint8_t>  target_codec_{CODEC_H264};
    std::atomic<bool> fec_enabled_{true};
    LinkRateController rate_ctl_;
    std::atomic<int64_t> last_idr_req_ms_{0};

    std::mutex rect_mtx_;
    DisplayRect active_rect_{};

    std::thread stream_thread_;
    std::atomic<uint32_t> pkt_seq_{1};

    std::mutex cache_mtx_;
    std::deque<SentFrameCache> sent_cache_;

    std::mutex input_dedup_mtx_;
    uint32_t recent_input_seqs_[32]{};
    size_t recent_input_pos_ = 0;
    std::atomic<uint32_t> last_switch_seq_{0};

    mutable std::mutex stats_mtx_;
    HostRuntimeStats stats_;
    uint64_t nack_rtx_sent_ = 0;
};

} // namespace openremote
