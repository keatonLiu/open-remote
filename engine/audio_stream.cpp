#include "audio_stream.h"

#include <opus.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "logger.h"

namespace openremote {

namespace {

constexpr size_t kFrame = 960; // 20 ms
constexpr size_t kMs = kAudioRate / 1000;
constexpr size_t kRingFrames = kAudioRate; // 1 s
constexpr size_t kMinTarget = 60 * kMs;
constexpr size_t kMaxTarget = 200 * kMs;
constexpr size_t kFade = 5 * kMs;
constexpr int kMaxOpusBytes = 560;
constexpr int kSilentFramesBeforePause = 15; // 300 ms

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// When this process last played received sound. Two computers controlling each other would otherwise send the
// same sound around in circles (Windows captures our own output too; macOS leaves it out by itself).
std::atomic<int64_t> g_last_playback_ms{0};

} // namespace

// ======================= AudioEncoderStream =======================

AudioEncoderStream::AudioEncoderStream(AudioSendFn send) : send_(std::move(send)) {
    int err = 0;
    enc_ = opus_encoder_create(kAudioRate, 2, OPUS_APPLICATION_AUDIO, &err);
    if (err != OPUS_OK) enc_ = nullptr;
    if (enc_) {
        opus_encoder_ctl(enc_, OPUS_SET_BITRATE(128000));
        opus_encoder_ctl(enc_, OPUS_SET_COMPLEXITY(5));
    }
    pcm_.reserve(kFrame * 4);
}

AudioEncoderStream::~AudioEncoderStream() {
    if (enc_) opus_encoder_destroy(enc_);
}

void AudioEncoderStream::Push(const float* pcm, size_t frames) {
    while (frames > 0) {
        const size_t n = std::min(frames, kFrame - pcm_.size() / 2);
        pcm_.insert(pcm_.end(), pcm, pcm + n * 2);
        pcm += n * 2;
        frames -= n;
        if (pcm_.size() == kFrame * 2) {
            EncodeFrame();
            pcm_.clear();
        }
    }
}

void AudioEncoderStream::EncodeFrame() {
    if (!enc_) return;
    float peak = 0.0f;
    for (float v : pcm_) peak = std::max(peak, std::fabs(v));
    if (peak < 1e-5f) {
        if (silent_frames_ >= kSilentFramesBeforePause) return;
        silent_frames_++;
    } else {
        silent_frames_ = 0;
    }

    uint8_t pkt[sizeof(AudioFrameHeader) + 2 * kMaxOpusBytes];
    uint8_t* cur = pkt + sizeof(AudioFrameHeader);
    const int len = opus_encode_float(enc_, pcm_.data(), static_cast<int>(kFrame), cur, kMaxOpusBytes);
    if (len <= 0) return;
    AudioFrameHeader h{};
    h.seq = ++seq_;
    h.flags = (silent_frames_ >= kSilentFramesBeforePause) ? AUDIO_FLAG_PAUSE : 0;
    h.cur_len = static_cast<uint16_t>(len);
    h.prev_len = static_cast<uint16_t>(prev_.size());
    std::memcpy(pkt, &h, sizeof(h));
    if (!prev_.empty()) std::memcpy(cur + len, prev_.data(), prev_.size());
    send_(PKT_AUDIO_FRAME, pkt, sizeof(h) + len + prev_.size());
    prev_.assign(cur, cur + len);
}

// ======================= AudioDecoderStream =======================

AudioDecoderStream::AudioDecoderStream() {
    int err = 0;
    dec_ = opus_decoder_create(kAudioRate, 2, &err);
    if (err != OPUS_OK) dec_ = nullptr;
    ring_.resize(kRingFrames * 2);
    Reset();
}

AudioDecoderStream::~AudioDecoderStream() {
    if (dec_) opus_decoder_destroy(dec_);
}

void AudioDecoderStream::Reset() {
    if (dec_) opus_decoder_ctl(dec_, OPUS_RESET_STATE);
    have_seq_ = false;
    std::lock_guard<std::mutex> lk(mtx_);
    head_ = count_ = 0;
    target_ = kMinTarget;
    lowest_ = kRingFrames;
    window_ = calm_ = 0;
    filling_ = true;
    ended_ = false;
}

size_t AudioDecoderStream::BufferedMs() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return count_ / kMs;
}

void AudioDecoderStream::OnPacket(const uint8_t* data, size_t len) {
    AudioFrameHeader h{};
    if (!dec_ || len < sizeof(h)) return;
    std::memcpy(&h, data, sizeof(h));
    if (h.cur_len == 0 || sizeof(h) + size_t(h.cur_len) + h.prev_len > len) return;
    const uint8_t* cur = data + sizeof(h);
    const uint8_t* prev = cur + h.cur_len;

    if (have_seq_) {
        const int32_t ahead = static_cast<int32_t>(h.seq - last_seq_);
        if (ahead <= 0 && ahead > -50) return; // duplicate, or already concealed
        if (ahead <= 0 || ahead > 25) {
            Reset(); // the host started over, or a long outage
        } else {
            for (int32_t missing = ahead - 1; missing > 0; --missing) {
                if (missing == 1 && h.prev_len > 0) Decode(prev, h.prev_len);
                else if (missing <= 5) Decode(nullptr, 0);
            }
        }
    }
    have_seq_ = true;
    last_seq_ = h.seq;
    Decode(cur, h.cur_len);
    std::lock_guard<std::mutex> lk(mtx_);
    ended_ = (h.flags & AUDIO_FLAG_PAUSE) != 0;
}

void AudioDecoderStream::Decode(const uint8_t* data, int len) {
    float pcm[kFrame * 2];
    const int n = opus_decode_float(dec_, data, len, pcm, static_cast<int>(kFrame), 0);
    if (n <= 0) return;
    std::lock_guard<std::mutex> lk(mtx_);
    for (int i = 0; i < n; ++i) {
        if (count_ == kRingFrames) { // nobody is reading: keep the newest
            head_ = (head_ + 1) % kRingFrames;
            count_--;
        }
        const size_t at = (head_ + count_) % kRingFrames;
        ring_[at * 2] = pcm[i * 2];
        ring_[at * 2 + 1] = pcm[i * 2 + 1];
        count_++;
    }
}

// If the buffer never got near empty for a while, the surplus is pure delay: skip it with a short crossfade
void AudioDecoderStream::TrimExcess() {
    if (lowest_ > target_ + 20 * kMs && lowest_ != kRingFrames && count_ > lowest_) {
        const size_t skip = std::min(lowest_ - target_ / 2, count_ - kFade);
        for (size_t i = 0; i < kFade; ++i) {
            const float t = static_cast<float>(i) / kFade;
            const size_t from = (head_ + i) % kRingFrames;
            const size_t to = (head_ + skip + i) % kRingFrames;
            for (int c = 0; c < 2; ++c) ring_[to * 2 + c] = ring_[from * 2 + c] * (1 - t) + ring_[to * 2 + c] * t;
        }
        head_ = (head_ + skip) % kRingFrames;
        count_ -= skip;
    }
    lowest_ = kRingFrames;
}

void AudioDecoderStream::Read(float* out, size_t frames) {
    bool played = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (filling_ && (count_ >= target_ || (ended_ && count_ > 0))) {
            filling_ = false;
            fade_in_ = 0;
        }
        for (size_t i = 0; i < frames; ++i) {
            if (!filling_ && count_ == 0) {
                filling_ = true;
                if (!ended_) {
                    underruns_.fetch_add(1);
                    target_ = std::min(kMaxTarget, target_ + 20 * kMs);
                    calm_ = 0;
                }
            }
            if (filling_) { // let the last sample die away instead of clicking
                last_l_ *= 0.98f;
                last_r_ *= 0.98f;
            } else {
                last_l_ = ring_[head_ * 2];
                last_r_ = ring_[head_ * 2 + 1];
                if (fade_in_ < kFade) {
                    const float t = static_cast<float>(fade_in_++) / kFade;
                    last_l_ *= t;
                    last_r_ *= t;
                }
                head_ = (head_ + 1) % kRingFrames;
                count_--;
                played = true;
            }
            out[i * 2] = last_l_;
            out[i * 2 + 1] = last_r_;
        }
        if (!filling_) {
            lowest_ = std::min(lowest_, count_);
            window_ += frames;
            calm_ += frames;
            if (window_ >= size_t(kAudioRate)) {
                window_ = 0;
                TrimExcess();
            }
            if (calm_ >= size_t(kAudioRate) * 15) { // no gap for 15 s: try a little less delay
                calm_ = 0;
                target_ = std::max(kMinTarget, target_ - 20 * kMs);
            }
        }
    }
    const float want = volume_.load();
    bool audible = false;
    for (size_t i = 0; i < frames; ++i) {
        gain_ += (want - gain_) * 0.002f;
        out[i * 2] *= gain_;
        out[i * 2 + 1] *= gain_;
        audible = audible || std::fabs(out[i * 2]) > 1e-5f || std::fabs(out[i * 2 + 1]) > 1e-5f;
    }
    if (played && audible) g_last_playback_ms.store(NowMs());
}

// ======================= AudioSender =======================

void AudioSender::Start(AudioSendFn send, bool allow_mute) {
    Stop();
    send_ = std::move(send);
    allow_mute_ = allow_mute;
    std::lock_guard<std::mutex> lk(mtx_);
    cfg_ = AudioConfigPayload{};
    cfg_ms_ = 0;
    running_ = true;
    thread_ = std::thread(&AudioSender::Loop, this);
}

void AudioSender::Stop() {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        running_ = false;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void AudioSender::OnConfig(const AudioConfigPayload& cfg) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_ = cfg;
        cfg_ms_ = NowMs();
        wake_ = true;
    }
    cv_.notify_all();
}

void AudioSender::Loop() {
    std::unique_ptr<AudioCapturer> capturer;
    std::unique_ptr<SpeakerMuter> muter;
    std::unique_ptr<AudioEncoderStream> encoder;
    int64_t started_ms = 0, retry_ms = 0, state_ms = 0, mute_ms = 0;
    int last_state = -1;
    bool muted = false;

    std::unique_lock<std::mutex> lk(mtx_);
    while (running_) {
        cv_.wait_for(lk, std::chrono::milliseconds(250), [&] { return !running_ || wake_; });
        if (!running_) break;
        wake_ = false;
        const AudioConfigPayload cfg = cfg_;
        const int64_t now = NowMs();
        // The viewer repeats its wish every 2 s; silence from it means it is gone
        const bool asked = cfg_ms_ != 0 && now - cfg_ms_ < 15000;
        lk.unlock();

        const bool want = asked && cfg.enable && AudioCaptureSupported();
        if (capturer && (!want || capturer->State() == AudioDeviceState::Failed ||
                         (capturer->State() == AudioDeviceState::Starting && now - started_ms > 10000))) {
            capturer->Stop();
            capturer.reset();
            encoder.reset();
            if (want) retry_ms = now + 1000;
            Logf("Audio", want ? "Capture lost, restarting" : "Capture stopped");
        }
        if (want && !capturer && now >= retry_ms) {
            retry_ms = now + 3000;
            started_ms = now;
            encoder = std::make_unique<AudioEncoderStream>(send_);
            capturer = CreateAudioCapturer();
            AudioEncoderStream* enc = encoder.get();
            if (!capturer || !capturer->Start([enc](const float* pcm, size_t frames) {
#ifdef _WIN32
                    if (NowMs() - g_last_playback_ms.load() < 300) return;
#endif
                    enc->Push(pcm, frames);
                })) {
                capturer.reset();
                encoder.reset();
                if (last_state != AUDIO_HOST_UNAVAILABLE) Logf("Audio", "Capture could not start");
            } else {
                Logf("Audio", "Capture starting");
            }
        }
        const bool capturing = capturer && capturer->State() == AudioDeviceState::Running;

        const bool want_mute = asked && cfg.mute_host && allow_mute_;
        if (want_mute && (!muted || now >= mute_ms)) {
            mute_ms = now + 1000;
            if (!muter) muter = CreateSpeakerMuter();
            const bool ok = muter && muter->Mute();
            if (ok != muted) Logf("Audio", ok ? "Speakers muted for this session" : "Speakers cannot be muted");
            muted = ok;
        } else if (!want_mute && muter) {
            muter->Restore();
            muter.reset();
            muted = false;
            Logf("Audio", "Speakers restored");
        }

        const int state = capturing ? AUDIO_HOST_PLAYING
            : !AudioCaptureSupported() ? AUDIO_HOST_UNSUPPORTED
            : want ? AUDIO_HOST_UNAVAILABLE : AUDIO_HOST_OFF;
        const int combined = state | (muted ? 0x100 : 0);
        if (asked && (combined != last_state || now - state_ms >= 2000)) {
            last_state = combined;
            state_ms = now;
            AudioStatePayload st{};
            st.state = static_cast<uint8_t>(state);
            st.host_muted = muted ? 1 : 0;
            send_(PKT_AUDIO_STATE, &st, sizeof(st));
        }
        lk.lock();
    }
    lk.unlock();
    if (capturer) capturer->Stop();
    if (muter) muter->Restore();
}

// ======================= AudioReceiver =======================

void AudioReceiver::Start(AudioSendFn send) {
    Stop();
    send_ = std::move(send);
    stream_.Reset();
    got_audio_.store(false);
    host_state_.store(-1);
    host_muted_.store(false);
    std::lock_guard<std::mutex> lk(mtx_);
    running_ = true;
    thread_ = std::thread(&AudioReceiver::Loop, this);
}

void AudioReceiver::Stop() {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        running_ = false;
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void AudioReceiver::Configure(bool enable, int volume_percent, bool mute_host) {
    const float v = std::clamp(volume_percent, 0, 100) / 100.0f;
    stream_.SetVolume(v * v); // closer to how loudness is heard
    {
        std::lock_guard<std::mutex> lk(mtx_);
        enable_.store(enable);
        mute_host_ = mute_host;
        wake_ = true;
    }
    cv_.notify_all();
}

void AudioReceiver::OnFrame(const uint8_t* data, size_t len) {
    if (!enable_.load()) return;
    stream_.OnPacket(data, len);
    if (!got_audio_.exchange(true)) cv_.notify_all();
}

void AudioReceiver::Loop() {
    std::unique_ptr<AudioPlayer> player;
    int64_t sent_ms = 0, retry_ms = 0;
    std::unique_lock<std::mutex> lk(mtx_);
    while (running_) {
        cv_.wait_for(lk, std::chrono::milliseconds(250),
                     [&] { return !running_ || wake_ || (!player && got_audio_.load() && NowMs() >= retry_ms); });
        if (!running_) break;
        const bool changed = wake_;
        wake_ = false;
        AudioConfigPayload cfg{};
        cfg.enable = enable_.load() ? 1 : 0;
        cfg.mute_host = mute_host_ ? 1 : 0;
        lk.unlock();

        const int64_t now = NowMs();
        if (changed || now - sent_ms >= 2000) {
            sent_ms = now;
            send_(PKT_AUDIO_CONFIG, &cfg, sizeof(cfg));
        }
        if (player && (!cfg.enable || player->State() == AudioDeviceState::Failed)) {
            player->Stop();
            player.reset();
            retry_ms = now + 500;
        }
        if (!cfg.enable) got_audio_.store(false);
        if (cfg.enable && got_audio_.load() && !player && now >= retry_ms) {
            retry_ms = now + 3000;
            player = CreateAudioPlayer();
            if (!player || !player->Start([this](float* out, size_t frames) { stream_.Read(out, frames); })) {
                player.reset();
                Logf("Audio", "No output device to play the remote sound");
            } else {
                Logf("Audio", "Playing the remote sound");
            }
        }
        lk.lock();
    }
    lk.unlock();
    if (player) player->Stop();
}

} // namespace openremote
