// Simulates links in front of LinkRateController: a narrow one must not build up delay, a wide one must be used.
#include <algorithm>
#include <cstdio>
#include <deque>

#include "capture_size.h"
#include "link_rate_controller.h"

using openremote::LinkRateController;

struct Result { double kbps; int64_t worst_ms; int held; int sent;  bool ample = false; };

// Every frame costs what the current rate allows per 60th of a second (constant motion at `fps`).
static Result Run(double link_kbps, uint32_t max_kbps, bool relay, bool acks, int seconds, int fps) {
    LinkRateController ctl;
    ctl.Reset(max_kbps, relay);
    ctl.SetMax(max_kbps); // the viewer's settings arrive right after connecting
    struct Fly { uint32_t id; int64_t sent, ack_at; };
    std::deque<Fly> fly;
    double link_free = 0;
    uint32_t id = 1;
    Result r{0, 0, 0, 0};
    double sum = 0;
    int n = 0;
    int64_t next_frame = 1000;
    const int64_t end = 1000 + seconds * 1000;
    for (int64_t t = 1000; t < end; ++t) {
        while (!fly.empty() && fly.front().ack_at <= t) {
            if (acks) ctl.OnFrameAck(fly.front().id, t);
            if (t > end - seconds * 500) r.worst_ms = std::max(r.worst_ms, t - fly.front().sent);
            fly.pop_front();
        }
        if (t < next_frame) continue;
        if (ctl.ShouldHold(t)) { r.held++; continue; }
        next_frame = t + 1000 / fps;
        const size_t bytes = static_cast<size_t>(ctl.RateKbps() * 125.0 / 60.0);
        link_free = std::max(link_free, static_cast<double>(t)) + bytes * 8.0 / link_kbps;
        ctl.OnFrameSent(id, bytes, t);
        fly.push_back({id++, t, static_cast<int64_t>(link_free) + 20});
        r.sent++;
        if (t > end - seconds * 500) { sum += ctl.RateKbps(); n++; }
    }
    r.kbps = n ? sum / n : 0;
    r.ample = ctl.Ample();
    return r;
}

static int g_fail = 0;
static void Check(const char* name, const Result& r, bool ok) {
    std::printf("%s %-34s rate=%.0f kbps worst delay=%lld ms held=%d sent=%d\n", ok ? "ok  " : "FAIL", name, r.kbps,
                static_cast<long long>(r.worst_ms), r.held, r.sent);
    if (!ok) g_fail = 1;
}

int main() {
    Result r = Run(6000, 30000, true, true, 20, 60);
    Check("6 Mbps relay, 30 Mbps wanted", r, r.kbps > 3000 && r.kbps < 8000 && r.worst_ms < 250 && !r.ample);
    r = Run(6000, 30000, false, true, 20, 60);
    Check("6 Mbps direct, 30 Mbps wanted", r, r.kbps > 3000 && r.kbps < 8000 && r.worst_ms < 250 && !r.ample);
    r = Run(100000, 30000, true, true, 20, 60);
    Check("100 Mbps relay, 60 fps", r, r.kbps > 28000 && r.worst_ms < 60 && r.ample);
    r = Run(100000, 30000, true, true, 20, 22);
    Check("100 Mbps relay, 22 fps", r, r.kbps > 25000 && r.worst_ms < 60 && r.ample);
    r = Run(100000, 30000, false, false, 5, 60);
    Check("old viewer without ACKs", r, r.kbps > 29000 && r.held == 0 && r.ample);
    r = Run(100000, 4000, false, true, 5, 60);
    Check("fast link, only 4 Mbps wanted", r, r.kbps > 3900 && !r.ample); // too little for sharp motion
    using openremote::PictureLimits;
    auto size = [](const char* name, uint32_t w, uint32_t h, PictureLimits lim, uint32_t want_w, uint32_t want_h) {
        uint32_t ow = 0, oh = 0;
        openremote::ComputeCaptureSize(w, h, lim, ow, oh);
        const bool ok = ow == want_w && oh == want_h;
        std::printf("%s size: %s: %ux%u -> %ux%u\n", ok ? "ok  " : "FAIL", name, w, h, ow, oh);
        if (!ok) g_fail = 1;
    };
    const PictureLimits best{4096, 2304, 2560, 1344};
    size("Retina display, best preset", 3456, 2234, best, 3456, 2234);
    size("Retina display, 1440p preset, maximized window", 3456, 2234, {2560, 1440, 2560, 1344}, 2064, 1344);
    size("Retina display, 1080p preset", 3456, 2234, {1920, 1080, 2560, 1344}, 1664, 1080);
    size("4K display upright, best preset", 2160, 3840, best, 2160, 3840);
    size("1440p display stays native", 2560, 1440, best, 2560, 1440);
    size("1440p display, small window", 2560, 1440, {4096, 2304, 1280, 720}, 2560, 1440);
    size("viewer without a size", 3456, 2234, {3840, 2160, 0, 0}, 3328, 2160);
    return g_fail;
}
