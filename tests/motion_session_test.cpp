// Real session on this PC with a window full of changing text next to one with text that stands still. The picture must
// keep moving in full size at any bitrate; the still text must stay sharp, and the moving one get sharp once it stops.
#include <winsock2.h>
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "remote_host.h"
#include "remote_viewer.h"
#include "udp_transport.h"

using namespace openremote;

static int64_t Ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
static void Pump(int ms) {
    const int64_t end = Ms() + ms;
    MSG m;
    while (Ms() < end) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        Sleep(2);
    }
}

struct TextWindow {
    HWND wnd;
    int x, y, w, h;
    std::vector<uint32_t> px;
    TextWindow(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(w_), h(h_), px(w_ * h_) {
        wnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"STATIC", L"", WS_POPUP | WS_VISIBLE,
                              x, y, w, h, nullptr, nullptr, nullptr, nullptr);
    }
    // How close the received picture is to what is on screen here, in dB
    double Psnr(const uint8_t* p, uint32_t pw, uint32_t ph) const {
        double err = 0;
        int n = 0;
        for (int r = 0; r < h && y + r < (int)ph; r += 3)
            for (int c = 0; c < w && x + c < (int)pw; c += 1, ++n) {
                const double d = double(p[(size_t(y + r) * pw + x + c) * 4 + 1]) - double((px[r * w + c] >> 8) & 255);
                err += d * d;
            }
        return n ? 10 * std::log10(65025.0 / std::max(err / n, 0.01)) : 0;
    }
    void Scroll(uint32_t& s) {
        constexpr int kStep = 8;
        std::vector<uint32_t> old = px;
        Draw(s, h - kStep);
        std::copy(old.begin() + kStep * w, old.end(), px.begin());
        Show();
    }
    void Draw(uint32_t& s, int from = 0) { // soft grey "text", new every time
        for (int y = from; y < h; ++y)
            for (int x = 0; x < w; x += 2) {
                if (y % 2 == 0) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; }
                const uint32_t c = y % 2 ? px[(y - 1) * w + x] : (s & 3) ? 0xC8C8C8 : 0x707070;
                for (int i = 0; i < 2; ++i) px[y * w + x + i] = c;
            }
        if (from == 0) Show();
    }
    void Show() {
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        HDC dc = GetDC(wnd);
        StretchDIBits(dc, 0, 0, w, h, 0, 0, w, h, px.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        ReleaseDC(wnd, dc);
    }
};

// Arguments: codec (1 = H.264, 2 = H.265), bitrate in kbps, "noise" for text that is all new in every frame instead of
// scrolling: no encoder can keep everything sharp then at a low rate, but the picture must keep moving in full size.
int main(int argc, char** argv) {
    const bool noise = argc > 3 && std::strcmp(argv[3], "noise") == 0;
    const uint32_t kbps = argc > 2 ? std::atoi(argv[2]) : 8000;
    const uint8_t codec = (argc > 1 && std::atoi(argv[1]) == 1) ? CODEC_H264 : CODEC_H265;
    UdpP2PTransport ht, vt;
    if (!ht.BindLocal(0) || !vt.BindLocal(0)) return 1;
    PeerCandidates to_v, to_h;
    to_v.lan_ips = to_h.lan_ips = {"127.0.0.1"};
    to_v.lan_udp_port = vt.LocalPort();
    to_h.lan_udp_port = ht.LocalPort();
    to_v.relay_token = to_h.relay_token = 4242;

    struct Seen { int64_t t; uint32_t w; double still, moving; };
    std::mutex mtx;
    std::vector<Seen> seen;
    SetProcessDPIAware();
    uint32_t s = 1;
    TextWindow still(1400, 200, 600, 600), moving(100, 100, 1000, 600);
    Pump(300); // let the system paint the empty windows first
    still.Draw(s);
    moving.Draw(s);
    RemoteHost host;
    RemoteViewer viewer;
    HostSessionConfig cfg;
    cfg.target_fps = 60;
    cfg.target_bitrate_kbps = kbps;
    cfg.max_width = 3840;
    cfg.max_height = 2160;
    cfg.codec_type = codec;
    cfg.allow_input = false;
    if (!host.Start(&ht, to_v, cfg) || !viewer.Start(&vt, to_h, [&](const uint8_t* p, uint32_t w, uint32_t h) {
            std::lock_guard<std::mutex> lk(mtx);
            seen.push_back({Ms(), w, still.Psnr(p, w, h), moving.Psnr(p, w, h)});
        })) return 2;
    Pump(2500);

    const int64_t start = Ms();
    while (Ms() - start < 4000) {
        if (noise) moving.Draw(s);
        else moving.Scroll(s);
        Pump(16);
    }
    const int64_t stop = Ms();
    Pump(2500); // both windows stand still now
    const int64_t end = Ms();
    DestroyWindow(moving.wnd);
    DestroyWindow(still.wnd);
    viewer.Stop();
    host.Stop();

    const uint32_t full = seen.empty() ? 0 : seen.back().w;
    int frames = 0, resized = 0;
    int64_t last = start, gap = 0, sharp_ms = -1;
    std::vector<double> stills;
    double final_still = 0, final_moving = 0;
    for (const auto& f : seen) if (f.t <= end) { final_still = f.still; final_moving = f.moving; }
    for (const auto& f : seen) {
        if (f.t >= start && f.w != full) resized++;
        if (f.t >= start + 500 && f.t <= stop) {
            if (frames++) gap = std::max(gap, f.t - last);
            last = f.t;
            stills.push_back(f.still);
        }
        if (f.t > stop && sharp_ms < 0 && f.moving >= std::min(final_moving - 1.5, 30.0)) sharp_ms = f.t - stop;
    }
    std::sort(stills.begin(), stills.end());
    const double still_moving = stills.empty() ? 0 : stills[stills.size() / 10]; // nine of ten frames are better
    const double still_worst = stills.empty() ? 0 : stills[0], still_mid = stills.empty() ? 0 : stills[stills.size() / 2];
    const bool ok = resized == 0 && frames > 140 && gap < 200 && (noise || still_moving > 28) && final_still > 28 && final_moving > 28 &&
                    sharp_ms >= 0 && sharp_ms < (noise ? 3000 : 1500);
    std::printf("%s %s at %u kbps, codec %d: %.1f fps, longest pause %lld ms, %d frames in another size; "
                "still text %.1f dB while the other moves (worst %.1f, median %.1f, %.1f after), moved text %.1f dB, there %lld ms after it stopped\n",
                ok ? "ok  " : "FAIL", noise ? "noise" : "scrolling", kbps, (int)codec, frames / 3.5, (long long)gap, resized, still_moving, still_worst, still_mid, final_still, final_moving,
                (long long)sharp_ms);
    return ok ? 0 : 1;
}
