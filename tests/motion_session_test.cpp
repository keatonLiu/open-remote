// Real session on this PC with a bitrate far too small for the motion on screen (a window full of changing text,
// shown for a few seconds): the picture must keep moving at reduced resolution and return to full size afterwards.
#include <winsock2.h>
#include <windows.h>

#include <atomic>
#include <chrono>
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

// "drag" as 2nd argument: plenty of bitrate, but the encoder cannot reach the frame rate while the user scrolls.
int main(int argc, char** argv) {
    const bool drag = argc > 2 && std::strcmp(argv[2], "drag") == 0;
    const uint8_t codec = (argc > 1 && std::atoi(argv[1]) == 1) ? CODEC_H264 : CODEC_H265;
    UdpP2PTransport ht, vt;
    if (!ht.BindLocal(0) || !vt.BindLocal(0)) return 1;
    PeerCandidates to_v, to_h;
    to_v.lan_ips = to_h.lan_ips = {"127.0.0.1"};
    to_v.lan_udp_port = vt.LocalPort();
    to_h.lan_udp_port = ht.LocalPort();
    to_v.relay_token = to_h.relay_token = 4242;

    struct Seen { int64_t t; uint32_t w; };
    std::mutex mtx;
    std::vector<Seen> seen;
    RemoteHost host;
    RemoteViewer viewer;
    HostSessionConfig cfg;
    cfg.target_fps = drag ? 120 : 60;
    cfg.target_bitrate_kbps = drag ? 30000 : 2500;
    cfg.max_width = 3840;
    cfg.max_height = 2160;
    cfg.codec_type = codec;
    cfg.allow_input = drag;
    if (!host.Start(&ht, to_v, cfg) || !viewer.Start(&vt, to_h, [&](const uint8_t*, uint32_t w, uint32_t) {
            std::lock_guard<std::mutex> lk(mtx);
            seen.push_back({Ms(), w});
        })) return 2;
    Pump(2500);

    const int W = 1600, H = 1000;
    HWND wnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"STATIC", L"", WS_POPUP | WS_VISIBLE,
                               100, 100, W, H, nullptr, nullptr, nullptr, nullptr);
    std::vector<uint32_t> px(W * H);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    uint32_t s = 1;
    const int64_t start = Ms();
    while (Ms() - start < 4000) {
        for (int y = 0; y < H; ++y) // soft grey "text", new every time
            for (int x = 0; x < W; x += 4) {
                s ^= s << 13; s ^= s >> 17; s ^= s << 5;
                const uint32_t c = (s & 3) ? 0xC8C8C8 : 0x707070;
                for (int i = 0; i < 4; ++i) px[y * W + x + i] = c;
            }
        HDC dc = GetDC(wnd);
        StretchDIBits(dc, 0, 0, W, H, 0, 0, W, H, px.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        ReleaseDC(wnd, dc);
        if (drag) {
            InputEventPayload ev{};
            ev.event_type = INPUT_MOUSE_WHEEL; // turned by nothing: has no effect on this PC
            viewer.SendInputEvent(ev, false);
        }
        Pump(16);
    }
    const int64_t stop = Ms();
    DestroyWindow(wnd);
    Pump(3000);
    viewer.Stop();
    host.Stop();

    uint32_t full = 0;
    int frames = 0, reduced = 0;
    int64_t last = start, gap = 0, back = -1;
    for (const auto& f : seen) {
        full = std::max(full, f.w);
        if (f.t >= start + 500 && f.t <= stop) {
            if (frames++) gap = std::max(gap, f.t - last);
            if (f.w < full) reduced++;
            last = f.t;
        }
        if (f.t > stop && f.w == full && back < 0 && reduced) back = f.t - stop;
    }
    // An efficient encoder may cope in full size; if it was reduced, full size must come back soon
    const bool ok = (!drag || reduced > frames / 2) && frames > 100 && gap < 200 && seen.back().w == full && (!reduced || (back >= 0 && back < 1500));
    std::printf("%s motion: %.1f fps, longest pause %lld ms, %d of %d frames reduced; full size (%u) back after %lld ms\n",
                ok ? "ok  " : "FAIL", frames / 3.5, (long long)gap, reduced, frames, full, (long long)back);
    return ok ? 0 : 1;
}
