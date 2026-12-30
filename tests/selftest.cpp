// Automated end-to-end test:
//  1) Dual-port STUN NAT probe against live openremote_server
//  2) Host + Viewer simultaneous P2P UDP hole punching
//  3) Real DXGI screen capture -> Media Foundation H.264 encode -> UDP frag + XOR FEC -> H.264 decode
//  4) Multi-display list sync (PKT_DISPLAY_LIST) + Auto clipboard sync (PKT_CLIPBOARD)

#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

#include "remote_host.h"
#include "remote_viewer.h"
#include "udp_transport.h"

using namespace openremote;

int main(int argc, char** argv) {
    std::string server_ip = (argc > 1) ? argv[1] : "127.0.0.1";
    uint16_t stun1 = kDefaultStunPort1;
    uint16_t stun2 = kDefaultStunPort2;
    uint16_t relay = kDefaultRelayPort;

    UdpP2PTransport host_tr;
    UdpP2PTransport viewer_tr;
    if (!host_tr.BindLocal(0) || !viewer_tr.BindLocal(0)) {
        std::cerr << "[FAIL] BindLocal failed\n";
        return 1;
    }

    auto hnat = host_tr.ProbeNat(server_ip, stun1, stun2, 1000);
    auto vnat = viewer_tr.ProbeNat(server_ip, stun1, stun2, 1000);
    if (!hnat.ok || !vnat.ok) {
        std::cerr << "[FAIL] STUN probe failed\n";
        return 2;
    }
    std::cout << "[PASS] STUN Host=" << hnat.public_ip << ":" << hnat.public_port1 << " (" << hnat.nat_type << ")"
              << " | Viewer=" << vnat.public_ip << ":" << vnat.public_port1 << " (" << vnat.nat_type << ")\n";

    auto lans = UdpP2PTransport::EnumerateLanIPv4s();
    uint32_t token = 778899;

    PeerCandidates host_sees_viewer{lans, viewer_tr.LocalPort(), vnat.public_ip, vnat.public_port1, vnat.nat_type, server_ip, relay, token};
    PeerCandidates viewer_sees_host{lans, host_tr.LocalPort(), hnat.public_ip, hnat.public_port1, hnat.nat_type, server_ip, relay, token};

    std::atomic<int> decoded_frames{0};
    std::atomic<int> display_count{0};
    std::atomic<bool> clip_host_got{false};
    std::atomic<bool> clip_viewer_got{false};
    std::atomic<uint32_t> dec_w{0}, dec_h{0};

    RemoteHost host;
    HostSessionConfig cfg;
    cfg.target_fps = 30;
    cfg.target_bitrate_kbps = 6000;
    cfg.max_width = 1280;
    cfg.max_height = 720;
    cfg.fec_enabled = true;
    cfg.allow_input = false;
    cfg.wallpaper_jpeg.resize(300 * 1024 + 7);
    for (size_t i = 0; i < cfg.wallpaper_jpeg.size(); ++i) cfg.wallpaper_jpeg[i] = static_cast<uint8_t>(i * 31 + (i >> 9));
    std::atomic<int> wallpapers{0};
    std::string long_text; // far more than one packet, or what may arrive out of order
    for (int i = 0; long_text.size() < 600 * 1024; ++i) long_text += "第" + std::to_string(i) + "行 clipboard\n";
    const std::string old_text = "old" + std::string(3 * 1024 * 1024, 'x'); // copied right before the other one
    std::atomic<int> long_texts{0};

    if (!host.Start(&host_tr, host_sees_viewer, cfg,
            [&](const std::string& txt) {
                if (txt == "CLIP_V2H_OK") clip_host_got.store(true);
                if (txt == long_text) long_texts.fetch_add(1);
                if (txt.starts_with("old")) long_texts.fetch_add(100);
            })) {
        std::cerr << "[FAIL] RemoteHost::Start failed\n";
        return 3;
    }

    RemoteViewer viewer;
    if (!viewer.Start(&viewer_tr, viewer_sees_host,
            [&](const uint8_t*, uint32_t w, uint32_t h) {
                decoded_frames.fetch_add(1);
                dec_w.store(w);
                dec_h.store(h);
            },
            [&](const std::string& txt) {
                if (txt == "CLIP_H2V_OK") clip_viewer_got.store(true);
                if (txt == long_text) long_texts.fetch_add(1);
                if (txt.starts_with("old")) long_texts.fetch_add(100);
            },
            [&](const DisplayListPayload& dl) {
                display_count.store(dl.count);
            },
            nullptr, nullptr, nullptr,
            [&](const std::vector<uint8_t>& jpeg) { wallpapers.fetch_add(jpeg == cfg.wallpaper_jpeg ? 1 : 100); })) {
        std::cerr << "[FAIL] RemoteViewer::Start failed\n";
        host.Stop();
        return 4;
    }

    std::atomic<bool> fs_list_ok{false};
    viewer.SetServiceCallback([&](uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data) {
        if (svc_id == SVC_FS && op == FS_LIST_RESP && stream_id == 77 && TextOf(data).contains("\"items\"")) {
            fs_list_ok.store(true);
        }
    });

    std::this_thread::sleep_for(std::chrono::milliseconds(900));
    if (RemoteViewer::IsHevcSupported()) {
        QosConfigPayload q{};
        q.target_bitrate_kbps = 8000;
        q.target_fps = 30;
        q.max_width = 1280;
        q.max_height = 720;
        q.fec_enabled = 1;
        q.codec_type = CODEC_H265;
        viewer.SendQosConfig(q);
    }
    viewer.SendClipboard("CLIP_V2H_OK");
    host.SendClipboard("CLIP_H2V_OK");
    viewer.SendServiceString(SVC_FS, FS_LIST_REQ, 77, "");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const bool sent = viewer.SendClipboard(old_text) && host.SendClipboard(old_text);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const bool too_long_refused = !viewer.SendClipboard(std::string(5 * 1024 * 1024, 'y'));
    const bool clipboard_ok = sent && too_long_refused && viewer.SendClipboard(long_text) && host.SendClipboard(long_text);
    std::this_thread::sleep_for(std::chrono::milliseconds(1400));
    for (int i = 0; i < 160 && long_texts.load() < 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));

    for (int i = 0; i < 100 && wallpapers.load() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto vst = viewer.GetStats();
    std::cout << "[RESULT] mode=" << static_cast<int>(vst.transport.mode)
              << " rtt=" << vst.transport.rtt_ms << "ms"
              << " codec=" << (vst.active_codec == CODEC_H265 ? "H265" : "H264")
              << " hw_dec=" << (vst.is_hw_decoder ? 1 : 0)
              << " frames=" << decoded_frames.load() << " (" << dec_w.load() << "x" << dec_h.load() << ")"
              << " displays=" << display_count.load()
              << " clip_v2h=" << clip_host_got.load()
              << " clip_h2v=" << clip_viewer_got.load()
              << " clip_long=" << long_texts.load()
              << " fs_svc=" << fs_list_ok.load()
              << " wallpaper=" << wallpapers.load() << "\n";

    viewer.Stop();
    host.Stop();

    bool p2p_ok = (vst.transport.mode == LinkMode::P2P_LAN || vst.transport.mode == LinkMode::P2P_WAN);
    if (!p2p_ok || decoded_frames.load() < 5 || display_count.load() < 1 || !clip_host_got.load() || !clip_viewer_got.load() || !clipboard_ok || long_texts.load() != 2 || !fs_list_ok.load() || wallpapers.load() != 1) {
        std::cerr << "[FAIL] Verification criteria not met\n";
        return 5;
    }
    std::cout << "[ALL PASS] P2P + H.265/H.264 + Multi-Display + Clipboard + Reliable Service Channel verified!\n";
    return 0;
}
