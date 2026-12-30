#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "audio_device.h"
#include "protocol.h"

struct OpusEncoder;
struct OpusDecoder;

namespace openremote {

using AudioSendFn = std::function<void(uint8_t packet_type, const void* data, size_t len)>;

// PCM -> packets of 20 ms Opus. Every packet repeats the previous frame, so one lost packet costs nothing.
// Sends nothing while it is silent.
class AudioEncoderStream {
public:
    explicit AudioEncoderStream(AudioSendFn send);
    ~AudioEncoderStream();
    void Push(const float* pcm, size_t frames);

private:
    void EncodeFrame();

    AudioSendFn send_;
    OpusEncoder* enc_ = nullptr;
    std::vector<float> pcm_;
    std::vector<uint8_t> prev_;
    uint32_t seq_ = 0;
    int silent_frames_ = 1000;
};

// Packets -> PCM with a small buffer that grows when the network jitters and shrinks again
class AudioDecoderStream {
public:
    AudioDecoderStream();
    ~AudioDecoderStream();
    void Reset();
    void OnPacket(const uint8_t* data, size_t len); // network thread
    void Read(float* out, size_t frames);           // audio thread
    void SetVolume(float v) { volume_.store(v); }
    size_t BufferedMs() const;
    uint64_t Underruns() const { return underruns_.load(); }

private:
    void Decode(const uint8_t* data, int len); // data == nullptr conceals a lost frame
    void TrimExcess();

    OpusDecoder* dec_ = nullptr;
    bool have_seq_ = false;
    uint32_t last_seq_ = 0;

    mutable std::mutex mtx_; // everything below
    std::vector<float> ring_;
    size_t head_ = 0;  // frames
    size_t count_ = 0; // frames
    size_t target_ = 0;
    size_t lowest_ = 0; // lowest fill level in the current window
    size_t window_ = 0;
    size_t calm_ = 0;
    bool filling_ = true;
    bool ended_ = false;
    size_t fade_in_ = 0;
    float last_l_ = 0.0f, last_r_ = 0.0f;

    float gain_ = 1.0f; // audio thread
    std::atomic<float> volume_{1.0f};
    std::atomic<uint64_t> underruns_{0};
};

// Host side: captures while a viewer keeps asking for sound. Devices are only touched on its own thread.
class AudioSender {
public:
    ~AudioSender() { Stop(); }
    void Start(AudioSendFn send, bool allow_mute);
    void Stop(); // restores the speakers
    void OnConfig(const AudioConfigPayload& cfg);

private:
    void Loop();

    AudioSendFn send_;
    bool allow_mute_ = false;
    std::thread thread_;
    std::mutex mtx_;
    std::condition_variable cv_;
    bool running_ = false;
    bool wake_ = false;
    AudioConfigPayload cfg_{};
    int64_t cfg_ms_ = 0;
};

// Viewer side: asks the host for sound and plays it
class AudioReceiver {
public:
    ~AudioReceiver() { Stop(); }
    void Start(AudioSendFn send);
    void Stop();
    void Configure(bool enable, int volume_percent, bool mute_host); // any time, also before Start()
    void OnFrame(const uint8_t* data, size_t len);
    void OnState(const AudioStatePayload& st) { host_state_.store(st.state); host_muted_.store(st.host_muted != 0); }
    // AudioHostState, or -1 while the host has not said anything (older versions never do)
    int HostState() const { return host_state_.load(); }
    bool HostMuted() const { return host_muted_.load(); }

private:
    void Loop();

    AudioSendFn send_;
    AudioDecoderStream stream_;
    std::thread thread_;
    std::mutex mtx_;
    std::condition_variable cv_;
    bool running_ = false;
    bool wake_ = false;
    bool mute_host_ = false;
    std::atomic<bool> enable_{false};
    std::atomic<bool> got_audio_{false};
    std::atomic<int> host_state_{-1};
    std::atomic<bool> host_muted_{false};
};

} // namespace openremote
