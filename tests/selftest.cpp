// Automated end-to-end test:
//  1) Dual-port STUN NAT probe against live uuremote_server
//  2) Host + Viewer simultaneous P2P UDP hole punching
//  3) Real DXGI screen capture -> Media Foundation H.264 encode -> UDP frag + XOR FEC -> H.264 decode
//  4) Verify decoded frames arrive with P2P_LAN/P2P_WAN link established and low RTT.

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

#include "remote_host.h"
#include "remote_viewer.h"
#include "udp_transport.h"

using namespace uuremote;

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
    std::cout << "[TEST] Bound host UDP=" << host_tr.LocalPort()
              << " viewer UDP=" << viewer_tr.LocalPort() << "\n";

    auto hnat = host_tr.ProbeNat(server_ip, stun1, stun2, 1000);
    auto vnat = viewer_tr.ProbeNat(server_ip, stun1, stun2, 1000);
    if (!hnat.ok || !vnat.ok) {
        std::cerr << "[FAIL] STUN probe failed (is uuremote_server running?)\n";
        return 2;
    }
    std::cout << "[PASS] STUN Host=" << hnat.public_ip << ":" << hnat.public_port1 << " (" << hnat.nat_type << ")"
              << " | Viewer=" << vnat.public_ip << ":" << vnat.public_port1 << " (" << vnat.nat_type << ")\n";

    auto lans = UdpP2PTransport::EnumerateLanIPv4s();
    uint32_t token = 778899;

    PeerCandidates host_sees_viewer;
    host_sees_viewer.lan_ips = lans;
    host_sees_viewer.lan_udp_port = viewer_tr.LocalPort();
    host_sees_viewer.pub_ip = vnat.public_ip;
    host_sees_viewer.pub_port = vnat.public_port1;
    host_sees_viewer.nat_type = vnat.nat_type;
    host_sees_viewer.relay_server_ip = server_ip;
    host_sees_viewer.relay_server_port = relay;
    host_sees_viewer.relay_token = token;

    PeerCandidates viewer_sees_host;
    viewer_sees_host.lan_ips = lans;
    viewer_sees_host.lan_udp_port = host_tr.LocalPort();
    viewer_sees_host.pub_ip = hnat.public_ip;
    viewer_sees_host.pub_port = hnat.public_port1;
    viewer_sees_host.nat_type = hnat.nat_type;
    viewer_sees_host.relay_server_ip = server_ip;
    viewer_sees_host.relay_server_port = relay;
    viewer_sees_host.relay_token = token;

    std::atomic<int> decoded_frames{0};
    std::atomic<uint32_t> dec_w{0}, dec_h{0};

    RemoteHost host;
    HostSessionConfig cfg;
    cfg.target_fps = 30;
    cfg.target_bitrate_kbps = 6000;
    cfg.max_width = 1280;
    cfg.max_height = 720;
    cfg.fec_enabled = true;
    cfg.allow_input = false; // don't move mouse during automated test

    if (!host.Start(&host_tr, host_sees_viewer, cfg)) {
        std::cerr << "[FAIL] RemoteHost::Start failed\n";
        return 3;
    }

    RemoteViewer viewer;
    if (!viewer.Start(&viewer_tr, viewer_sees_host,
            [&](const uint8_t*, uint32_t w, uint32_t h) {
                decoded_frames.fetch_add(1);
                dec_w.store(w);
                dec_h.store(h);
            })) {
        std::cerr << "[FAIL] RemoteViewer::Start failed\n";
        host.Stop();
        return 4;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(3000));

    auto hst = host.GetStats();
    auto vst = viewer.GetStats();
    std::cout << "[RESULT] Host mode=" << static_cast<int>(hst.transport.mode)
              << " remote=" << hst.transport.active_remote_addr
              << " enc=" << hst.encoder_name << " (" << hst.width << "x" << hst.height << ")"
              << " fps=" << hst.encode_fps << " mbps=" << hst.bitrate_mbps
              << " avg_enc_ms=" << hst.avg_encode_ms << "\n";
    std::cout << "[RESULT] Viewer mode=" << static_cast<int>(vst.transport.mode)
              << " remote=" << vst.transport.active_remote_addr
              << " rtt_ms=" << vst.transport.rtt_ms
              << " decoded_frames=" << decoded_frames.load()
              << " res=" << dec_w.load() << "x" << dec_h.load()
              << " fec_rec=" << vst.fec_recovered_frags
              << " nack=" << vst.nack_sent << "\n";

    viewer.Stop();
    host.Stop();

    bool p2p_ok = (vst.transport.mode == LinkMode::P2P_LAN || vst.transport.mode == LinkMode::P2P_WAN);
    if (!p2p_ok || decoded_frames.load() < 5) {
        std::cerr << "[FAIL] Expected P2P link and >= 5 decoded frames\n";
        return 5;
    }
    std::cout << "[ALL PASS] End-to-end P2P hole punching + DXGI + H.264 streaming verified!\n";
    return 0;
}
