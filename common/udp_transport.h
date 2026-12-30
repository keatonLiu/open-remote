#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using openremote_sock_t = SOCKET;
constexpr openremote_sock_t kInvalidUdpSock = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using openremote_sock_t = int;
constexpr openremote_sock_t kInvalidUdpSock = -1;
#endif

#include "bytes.h"
#include "protocol.h"

namespace openremote {

enum class LinkMode {
    DISCONNECTED = 0,
    PUNCHING     = 1,
    P2P_LAN      = 2,
    P2P_WAN      = 3,
    RELAY        = 4,
};

struct NatProbeResult {
    bool ok = false;
    std::string public_ip;
    uint16_t public_port1 = 0;
    uint16_t public_port2 = 0;
    std::string nat_type = "unknown"; // "cone", "linear_symmetric", "random_symmetric"
};

struct PeerCandidates {
    std::vector<std::string> lan_ips;
    uint16_t lan_udp_port = 0;
    std::string pub_ip;
    uint16_t pub_port = 0;
    std::string nat_type = "unknown";
    std::string relay_server_ip;
    uint16_t relay_server_port = kDefaultRelayPort;
    uint32_t relay_token = 0;
};

struct TransportStats {
    LinkMode mode = LinkMode::DISCONNECTED;
    std::string active_remote_addr;
    double rtt_ms = 0.0;
    uint64_t tx_bytes = 0;
    uint64_t rx_bytes = 0;
    uint64_t p2p_punch_sent = 0;
    uint64_t p2p_punch_ack = 0;
    bool peer_heard = false;    // the other computer was reached at all in this session
    int64_t peer_silent_ms = 0; // since the other computer (not the relay server) was last heard; 0 = never yet
};

class UdpP2PTransport {
public:
    using PacketCallback = std::function<void(const UdpHeader&, Bytes payload)>;

    UdpP2PTransport();
    ~UdpP2PTransport();

    bool BindLocal(uint16_t preferred_port = 0);
    uint16_t LocalPort() const { return local_port_; }
    static std::vector<std::string> EnumerateLanIPv4s();

    NatProbeResult ProbeNat(const std::string& server_host, uint16_t stun1_port, uint16_t stun2_port, int timeout_ms = 1200);

    bool StartSession(PeerRole role, const PeerCandidates& peer, PacketCallback on_packet);
    void StopSession();

    bool SendAppPacket(uint8_t pkt_type, uint8_t flags, Bytes payload, uint32_t seq = 0);

    TransportStats GetStats() const;

private:
    void RecvLoop();
    void MaintenanceLoop(std::stop_token stop);
    bool UseDirectPath(const sockaddr_in& from, bool is_lan, int64_t now_ms); // state_mtx_ held; true if that is new
    void SendPunchBurst();
    void SendRelayBind();
    void SendPing();
    bool SendRawTo(const sockaddr_in& dst, uint8_t type, uint8_t flags, uint32_t token, uint32_t seq, Bytes payload);
    static bool ResolveIPv4(const std::string& host, uint16_t port, sockaddr_in& out);
    static std::string AddrToString(const sockaddr_in& a);

    openremote_sock_t sock_ = kInvalidUdpSock;
    uint16_t local_port_ = 0;

    std::atomic<bool> running_{false};
    std::thread recv_thread_;
    std::jthread maint_thread_;

    PeerRole role_ = ROLE_VIEWER;
    PeerCandidates peer_;
    sockaddr_in relay_addr_{};
    bool has_relay_addr_ = false;
    PacketCallback on_packet_;

    mutable std::mutex state_mtx_;
    LinkMode mode_ = LinkMode::DISCONNECTED;
    bool relay_bound_ = false;
    bool p2p_established_ = false;
    bool p2p_is_lan_ = false;
    sockaddr_in p2p_addr_{};
    int64_t last_p2p_rx_ms_ = 0;
    int64_t last_peer_rx_ms_ = 0;
    int64_t last_relay_rx_ms_ = 0;
    int64_t session_start_ms_ = 0;
    uint16_t punch_epoch_ = 1;
    double rtt_ms_ = 0.0;
    uint64_t tx_bytes_ = 0;
    uint64_t rx_bytes_ = 0;
    uint64_t punch_sent_ = 0;
    uint64_t punch_ack_ = 0;

    struct PunchTarget {
        sockaddr_in addr{};
        uint8_t kind = 0; // 0=LAN, 1=WAN, 2=PREDICT
    };
    std::vector<PunchTarget> punch_targets_;
};

} // namespace openremote
