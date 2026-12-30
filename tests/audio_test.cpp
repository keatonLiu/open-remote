// Sound path test: a tone through encoder -> bad network -> decoder must arrive clean and without growing delay,
// and starting/stopping the sender and receiver must never hang. "devices" also tries this computer's real devices
// (with a barely audible tone); "mute" also
// silences the speakers for a few seconds.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "audio_stream.h"

using namespace openremote;
using Clock = std::chrono::steady_clock;

static int g_fail = 0;
static void Check(bool ok, const char* name, const std::string& detail) {
    std::printf("%s %-34s %s\n", ok ? "ok  " : "FAIL", name, detail.c_str());
    if (!ok) g_fail = 1;
}

// Simulated time in steps of 10 ms. burst: every Nth packet is followed by a loss of `burst` packets.
static void Network(const char* name, int loss_pct, int jitter_ms, double clock_drift, double max_gap_pct, size_t max_delay_ms) {
    std::mt19937 rng(7);
    AudioDecoderStream dec;
    std::multimap<int, std::vector<uint8_t>> wire;
    int now = 0, packets = 0;
    AudioEncoderStream enc([&](uint8_t, const void* d, size_t n) {
        packets++;
        if (static_cast<int>(rng() % 100) < loss_pct) return;
        const auto* p = static_cast<const uint8_t*>(d);
        wire.emplace(now + 20 + (jitter_ms ? static_cast<int>(rng() % jitter_ms) : 0), std::vector<uint8_t>(p, p + n));
    });
    double phase = 0, owed = 0;
    const double step = 2 * 3.14159265358979 * 440 / kAudioRate;
    size_t blocks = 0, bad = 0, max_delay = 0;
    std::vector<float> out(480 * 2);
    for (now = 0; now < 30000; now += 10) {
        owed += 480 * clock_drift; // the host's sound clock is never exactly ours
        std::vector<float> in(static_cast<size_t>(owed) * 2);
        owed -= static_cast<double>(in.size() / 2);
        for (size_t i = 0; i < in.size() / 2; ++i, phase += step) in[i * 2] = in[i * 2 + 1] = 0.5f * static_cast<float>(std::sin(phase));
        enc.Push(in.data(), in.size() / 2);
        while (!wire.empty() && wire.begin()->first <= now) {
            dec.OnPacket(wire.begin()->second.data(), wire.begin()->second.size());
            wire.erase(wire.begin());
        }
        dec.Read(out.data(), 480);
        if (now < 2000) continue;
        double sum = 0;
        for (float v : out) sum += v * v;
        const double rms = std::sqrt(sum / out.size()); // clean tone: 0.354
        blocks++;
        if (rms < 0.28 || rms > 0.42) bad++;
        max_delay = std::max(max_delay, dec.BufferedMs());
    }
    char d[160];
    const double gap = 100.0 * bad / blocks;
    std::snprintf(d, sizeof(d), "damaged %.2f%%  largest buffer %zu ms  underruns %llu", gap, max_delay,
                  static_cast<unsigned long long>(dec.Underruns()));
    Check(gap <= max_gap_pct && max_delay <= max_delay_ms && packets > 1400, name, d);
}

static void Silence() {
    int sent = 0;
    bool paused = false;
    AudioEncoderStream enc([&](uint8_t, const void* d, size_t) {
        sent++;
        AudioFrameHeader h{};
        std::memcpy(&h, d, sizeof(h));
        paused = (h.flags & AUDIO_FLAG_PAUSE) != 0;
    });
    std::vector<float> loud(960 * 2, 0.1f), quiet(960 * 2, 0.0f);
    for (int i = 0; i < 50; ++i) enc.Push(quiet.data(), 960);
    const int before = sent;
    for (int i = 0; i < 10; ++i) enc.Push(loud.data(), 960);
    for (int i = 0; i < 500; ++i) enc.Push(quiet.data(), 960);
    Check(before == 0 && sent == 25 && paused, "silence costs no traffic", std::to_string(sent) + " packets");
}

static void Session(bool devices, bool mute = false) {
    AudioSender sender;
    AudioReceiver receiver;
    std::mutex mtx;
    int frames = 0, states = 0;
    int64_t bytes = 0;
    const auto t0 = Clock::now();
    sender.Start([&](uint8_t type, const void* d, size_t n) {
        const auto* p = static_cast<const uint8_t*>(d);
        if (type == PKT_AUDIO_FRAME) {
            { std::lock_guard<std::mutex> lk(mtx); frames++; bytes += static_cast<int64_t>(n); }
            receiver.OnFrame(p, n);
        } else if (type == PKT_AUDIO_STATE) {
            AudioStatePayload st{};
            std::memcpy(&st, p, sizeof(st));
            { std::lock_guard<std::mutex> lk(mtx); states++; }
            receiver.OnState(st);
        }
    }, true);
    std::unique_ptr<AudioPlayer> tone;
    if (devices) {
        tone = CreateAudioPlayer();
        auto phase = std::make_shared<double>(0);
        tone->Start([phase](float* out, size_t frames) {
            for (size_t i = 0; i < frames; ++i, *phase += 0.0576) out[i * 2] = out[i * 2 + 1] = 0.002f * static_cast<float>(std::sin(*phase));
        });
    }
    receiver.Configure(devices, 0, mute);
    receiver.Start([&](uint8_t type, const void* d, size_t n) {
        AudioConfigPayload cfg{};
        if (type == PKT_AUDIO_CONFIG && n >= sizeof(cfg)) {
            std::memcpy(&cfg, d, sizeof(cfg));
            sender.OnConfig(cfg);
        }
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(devices ? 5000 : 800));
    const int state = receiver.HostState();
    const bool muted = receiver.HostMuted();
    const auto t1 = Clock::now();
    sender.Stop();
    receiver.Stop();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t1).count();
    (void)t0;
    if (tone) tone->Stop();
    char d[160];
    std::snprintf(d, sizeof(d), "host state %d  sound packets %d (%lld bytes)  stopped in %lld ms", state, frames,
                  static_cast<long long>(bytes), static_cast<long long>(ms));
    Check(states > 0 && ms < 1500 && (devices ? state == AUDIO_HOST_PLAYING && muted == mute && frames > 100 : state == AUDIO_HOST_OFF),
          mute ? "real devices, speakers muted" : devices ? "real devices" : "session without sound", d);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::thread([] { // anything that hangs fails the test
        std::this_thread::sleep_for(std::chrono::seconds(50));
        std::printf("FAIL timed out\n");
        std::_Exit(2);
    }).detach();
    Network("perfect network", 0, 0, 1.0, 0.0, 110);
    Network("5% loss, 30 ms jitter", 5, 30, 1.0, 1.0, 160);
    Network("15% loss, 60 ms jitter", 15, 60, 1.0, 6.0, 260);
    Network("host clock 0.05% fast", 0, 10, 1.0005, 0.5, 160);
    Network("host clock 0.05% slow", 0, 10, 0.9995, 0.5, 160);
    Silence();
    Session(false);
    if (argc > 1 && std::string(argv[1]) == "devices") Session(true);
    if (argc > 1 && std::string(argv[1]) == "mute") Session(true, true);
    return g_fail;
}
