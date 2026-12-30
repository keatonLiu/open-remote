#include "udp_transport.h"
#include "logger.h"

#ifdef _WIN32
#include <iphlpapi.h>
#include <mswsock.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>

namespace openremote {

namespace {

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

uint64_t NowUs() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

void EnsureNetInit() {
#ifdef _WIN32
    static std::once_flag flag;
    std::call_once(flag, []() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    });
#endif
}

inline void CloseUdpSocket(openremote_sock_t& s) {
    if (s != kInvalidUdpSock) {
#ifdef _WIN32
        closesocket(s);
#else
        close(s);
#endif
        s = kInvalidUdpSock;
    }
}

} // namespace

UdpP2PTransport::UdpP2PTransport() {
    EnsureNetInit();
}

UdpP2PTransport::~UdpP2PTransport() {
    StopSession();
    CloseUdpSocket(sock_);
}

bool UdpP2PTransport::ResolveIPv4(const std::string& host, uint16_t port, sockaddr_in& out) {
    if (host.empty() || port == 0) return false;
    std::memset(&out, 0, sizeof(out));
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &out.sin_addr) == 1) {
        return true;
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
        return false;
    }
    out.sin_addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;
    freeaddrinfo(res);
    return true;
}

std::string UdpP2PTransport::AddrToString(const sockaddr_in& a) {
    char ip[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &a.sin_addr, ip, sizeof(ip));
    return std::string(ip) + ":" + std::to_string(ntohs(a.sin_port));
}

bool UdpP2PTransport::BindLocal(uint16_t preferred_port) {
    CloseUdpSocket(sock_);
    sock_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock_ == kInvalidUdpSock) return false;

#ifdef _WIN32
    DWORD bytes_ret = 0;
    BOOL new_behavior = FALSE;
    WSAIoctl(sock_, SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior), nullptr, 0, &bytes_ret, nullptr, nullptr);
#endif

    int buf_sz = 4 * 1024 * 1024;
    setsockopt(sock_, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buf_sz), sizeof(buf_sz));
    setsockopt(sock_, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&buf_sz), sizeof(buf_sz));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(preferred_port);
    if (bind(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        CloseUdpSocket(sock_);
        return false;
    }

    socklen_t len = sizeof(addr);
    if (getsockname(sock_, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        local_port_ = ntohs(addr.sin_port);
    }
    return true;
}

std::vector<std::string> UdpP2PTransport::EnumerateLanIPv4s() {
    EnsureNetInit();
    std::vector<std::string> result;
#ifdef _WIN32
    ULONG sz = 16384;
    std::vector<uint8_t> buf(sz);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    DWORD ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     nullptr, addrs, &sz);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buf.resize(sz);
        addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   nullptr, addrs, &sz);
    }
    if (ret != NO_ERROR) return result;

    for (auto* ad = addrs; ad != nullptr; ad = ad->Next) {
        if (ad->OperStatus != IfOperStatusUp) continue;
        if (ad->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        for (auto* ua = ad->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
            if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
            auto* sin = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
            char ip[INET_ADDRSTRLEN] = {};
            inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip));
            std::string s(ip);
            if (s.rfind("169.254.", 0) == 0 || s == "127.0.0.1") continue;
            if (std::find(result.begin(), result.end(), s) == result.end()) {
                result.push_back(s);
            }
        }
    }
#else
    ifaddrs* ifa_list = nullptr;
    if (getifaddrs(&ifa_list) == 0 && ifa_list) {
        for (auto* ifa = ifa_list; ifa != nullptr; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if (!(ifa->ifa_flags & IFF_UP) || (ifa->ifa_flags & IFF_LOOPBACK)) continue;
            auto* sin = reinterpret_cast<sockaddr_in*>(ifa->ifa_addr);
            char ip[INET_ADDRSTRLEN] = {};
            inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip));
            std::string s(ip);
            if (s.rfind("169.254.", 0) == 0 || s == "127.0.0.1") continue;
            if (std::find(result.begin(), result.end(), s) == result.end()) {
                result.push_back(s);
            }
        }
        freeifaddrs(ifa_list);
    }
#endif
    return result;
}

bool UdpP2PTransport::SendRawTo(const sockaddr_in& dst, uint8_t type, uint8_t flags,
                                uint32_t token, uint32_t seq, const void* payload, uint16_t len) {
    if (sock_ == kInvalidUdpSock) return false;
    uint8_t pkt[sizeof(UdpHeader) + 2048];
    if (len > 2048) return false;

    auto* hdr = reinterpret_cast<UdpHeader*>(pkt);
    hdr->magic = kProtoMagic;
    hdr->type = type;
    hdr->flags = flags;
    hdr->payload_len = len;
    hdr->relay_token = token;
    hdr->seq = seq;
    if (len > 0 && payload) {
        std::memcpy(pkt + sizeof(UdpHeader), payload, len);
    }
    int sent = static_cast<int>(sendto(sock_, reinterpret_cast<const char*>(pkt),
                      static_cast<size_t>(sizeof(UdpHeader) + len), 0,
                      reinterpret_cast<const sockaddr*>(&dst), sizeof(dst)));
    if (sent > 0) {
        std::lock_guard<std::mutex> lk(state_mtx_);
        tx_bytes_ += static_cast<uint64_t>(sent);
        return true;
    }
    return false;
}

NatProbeResult UdpP2PTransport::ProbeNat(const std::string& server_host, uint16_t stun1_port, uint16_t stun2_port, int timeout_ms) {
    NatProbeResult res;
    if (sock_ == kInvalidUdpSock && !BindLocal(0)) return res;

    sockaddr_in s1{}, s2{};
    bool ok1 = ResolveIPv4(server_host, stun1_port, s1);
    bool ok2 = ResolveIPv4(server_host, stun2_port, s2);
    if (!ok1) return res;

    std::random_device rd;
    uint64_t nonce1 = (static_cast<uint64_t>(rd()) << 32) | rd();
    uint64_t nonce2 = nonce1 ^ 0xA5A5A5A55A5A5A5Au;

    StunReqPayload req1{nonce1};
    StunReqPayload req2{nonce2};

    for (int attempt = 0; attempt < 3; ++attempt) {
        SendRawTo(s1, PKT_STUN_REQ, FLAG_NONE, 0, 1, &req1, sizeof(req1));
        if (ok2) SendRawTo(s2, PKT_STUN_REQ, FLAG_NONE, 0, 2, &req2, sizeof(req2));

        int64_t deadline = NowMs() + timeout_ms / 3;
        while (NowMs() < deadline) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(sock_, &rfds);
            timeval tv{};
            tv.tv_usec = 40000;
            int nfds =
#ifdef _WIN32
                0;
#else
                sock_ + 1;
#endif
            int sel = select(nfds, &rfds, nullptr, nullptr, &tv);
            if (sel <= 0) continue;

            uint8_t buf[512];
            sockaddr_in from{};
            socklen_t fromlen = sizeof(from);
            int n = static_cast<int>(recvfrom(sock_, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                             reinterpret_cast<sockaddr*>(&from), &fromlen));
            if (n < static_cast<int>(sizeof(UdpHeader) + sizeof(StunRespPayload))) continue;
            const auto* hdr = reinterpret_cast<const UdpHeader*>(buf);
            if (hdr->magic != kProtoMagic || hdr->type != PKT_STUN_RESP) continue;
            const auto* pay = reinterpret_cast<const StunRespPayload*>(buf + sizeof(UdpHeader));

            char ip_str[INET_ADDRSTRLEN] = {};
            in_addr ina{};
            ina.s_addr = pay->mapped_ipv4;
            inet_ntop(AF_INET, &ina, ip_str, sizeof(ip_str));

            if (pay->nonce == nonce1) {
                res.public_ip = ip_str;
                res.public_port1 = pay->mapped_port;
                res.ok = true;
            } else if (pay->nonce == nonce2) {
                res.public_port2 = pay->mapped_port;
            }
            if (res.public_port1 != 0 && (!ok2 || res.public_port2 != 0)) break;
        }
        if (res.public_port1 != 0 && (!ok2 || res.public_port2 != 0)) break;
    }

    if (res.ok) {
        if (res.public_port2 == 0 || res.public_port1 == res.public_port2) {
            res.nat_type = "cone";
        } else {
            int diff = std::abs(static_cast<int>(res.public_port2) - static_cast<int>(res.public_port1));
            res.nat_type = (diff <= 16) ? "linear_symmetric" : "random_symmetric";
        }
    }
    return res;
}

bool UdpP2PTransport::StartSession(PeerRole role, const PeerCandidates& peer, PacketCallback on_packet) {
    StopSession();
    if (sock_ == kInvalidUdpSock && !BindLocal(0)) return false;

    role_ = role;
    peer_ = peer;
    on_packet_ = std::move(on_packet);
    has_relay_addr_ = ResolveIPv4(peer.relay_server_ip, peer.relay_server_port, relay_addr_);

    punch_targets_.clear();
    auto add_target = [&](const std::string& ip, uint16_t port, uint8_t kind) {
        sockaddr_in a{};
        if (!ResolveIPv4(ip, port, a)) return;
        for (const auto& t : punch_targets_) {
            if (t.addr.sin_addr.s_addr == a.sin_addr.s_addr && t.addr.sin_port == a.sin_port) return;
        }
        punch_targets_.push_back({a, kind});
    };

    if (peer.lan_udp_port != 0) {
        for (const auto& lip : peer.lan_ips) {
            add_target(lip, peer.lan_udp_port, 0);
        }
        if (peer.pub_ip == "127.0.0.1") {
            add_target("127.0.0.1", peer.lan_udp_port, 0);
        }
    }

    if (!peer.pub_ip.empty() && peer.pub_port != 0) {
        add_target(peer.pub_ip, peer.pub_port, 1);

        if (peer.nat_type == "linear_symmetric" || peer.nat_type == "random_symmetric") {
            int span = (peer.nat_type == "linear_symmetric") ? 16 : 32;
            for (int d = 1; d <= span; ++d) {
                if (peer.pub_port + d <= 65535) add_target(peer.pub_ip, static_cast<uint16_t>(peer.pub_port + d), 2);
                if (peer.pub_port > d)          add_target(peer.pub_ip, static_cast<uint16_t>(peer.pub_port - d), 2);
            }
        }
    }

    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        mode_ = LinkMode::PUNCHING;
        relay_bound_ = false;
        p2p_established_ = false;
        p2p_is_lan_ = false;
        last_p2p_rx_ms_ = 0;
        last_relay_rx_ms_ = 0;
        last_peer_rx_ms_ = 0;
        session_start_ms_ = NowMs();
        punch_epoch_ = 1;
        rtt_ms_ = 0.0;
        tx_bytes_ = 0;
        rx_bytes_ = 0;
        punch_sent_ = 0;
        punch_ack_ = 0;
    }

    running_.store(true);
    recv_thread_ = std::thread(&UdpP2PTransport::RecvLoop, this);
    maint_thread_ = std::thread(&UdpP2PTransport::MaintenanceLoop, this);
    return true;
}

void UdpP2PTransport::StopSession() {
    running_.store(false);
    if (recv_thread_.joinable()) recv_thread_.join();
    if (maint_thread_.joinable()) maint_thread_.join();
    std::lock_guard<std::mutex> lk(state_mtx_);
    mode_ = LinkMode::DISCONNECTED;
    p2p_established_ = false;
    relay_bound_ = false;
}

void UdpP2PTransport::SendRelayBind() {
    if (!has_relay_addr_ || peer_.relay_token == 0) return;
    RelayBindPayload p{};
    p.role = static_cast<uint8_t>(role_);
    p.magic_check = kProtoMagic;
    SendRawTo(relay_addr_, PKT_RELAY_BIND, FLAG_VIA_RELAY, peer_.relay_token, 0, &p, sizeof(p));
}

void UdpP2PTransport::SendPunchBurst() {
    if (punch_targets_.empty() || peer_.relay_token == 0) return;
    uint16_t epoch;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        epoch = punch_epoch_;
    }
    for (const auto& t : punch_targets_) {
        PunchPayload p{};
        p.role = static_cast<uint8_t>(role_);
        p.candidate_kind = t.kind;
        p.punch_epoch = epoch;
        p.timestamp_us = NowUs();
        if (SendRawTo(t.addr, PKT_PUNCH_SYN, FLAG_NONE, peer_.relay_token, epoch, &p, sizeof(p))) {
            std::lock_guard<std::mutex> lk(state_mtx_);
            punch_sent_++;
        }
    }
}

void UdpP2PTransport::SendPing() {
    sockaddr_in dst{};
    uint8_t flags = FLAG_NONE;
    uint8_t path_kind = 0;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        if (p2p_established_) {
            dst = p2p_addr_;
            flags = FLAG_NONE;
            path_kind = 0;
        } else if (relay_bound_ && has_relay_addr_) {
            dst = relay_addr_;
            flags = FLAG_VIA_RELAY;
            path_kind = 1;
        } else {
            return;
        }
    }
    PingPayload p{};
    p.send_time_us = NowUs();
    p.path_kind = path_kind;
    SendRawTo(dst, PKT_PING, flags, peer_.relay_token, 0, &p, sizeof(p));
}

bool UdpP2PTransport::SendAppPacket(uint8_t pkt_type, uint8_t flags, const void* payload, uint16_t payload_len, uint32_t seq) {
    sockaddr_in dst{};
    uint8_t final_flags = flags;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        if (p2p_established_) {
            dst = p2p_addr_;
            final_flags &= static_cast<uint8_t>(~FLAG_VIA_RELAY);
        } else if (relay_bound_ && has_relay_addr_) {
            dst = relay_addr_;
            final_flags |= FLAG_VIA_RELAY;
        } else {
            return false;
        }
    }
    return SendRawTo(dst, pkt_type, final_flags, peer_.relay_token, seq, payload, payload_len);
}

void UdpP2PTransport::MaintenanceLoop() {
    SendRelayBind();
    SendPunchBurst();

    int tick = 0;
    while (running_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        if (!running_.load()) break;
        ++tick;

        int64_t now = NowMs();
        bool need_punch = false;
        bool need_relay_bind = false;

        {
            std::lock_guard<std::mutex> lk(state_mtx_);
            if (p2p_established_ && last_p2p_rx_ms_ > 0 && (now - last_p2p_rx_ms_ > 6000)) {
                Logf("P2P", "Direct P2P timed out (>6s idle); falling back to %s", relay_bound_ ? "RELAY" : "PUNCHING");
                p2p_established_ = false;
                mode_ = relay_bound_ ? LinkMode::RELAY : LinkMode::PUNCHING;
                punch_epoch_++;
            }

            if (!p2p_established_) {
                if (now - session_start_ms_ < 6000) {
                    need_punch = (tick % 2 == 0);
                } else {
                    need_punch = (tick % 15 == 0);
                }
            }
            if (!relay_bound_ || (tick % 25 == 0)) {
                need_relay_bind = true;
            }
        }

        if (need_relay_bind) SendRelayBind();
        if (need_punch) SendPunchBurst();
        if (tick % 5 == 0) SendPing();
    }
}

void UdpP2PTransport::RecvLoop() {
    std::vector<uint8_t> buf(65536);
    while (running_.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock_, &rfds);
        timeval tv{};
        tv.tv_usec = 20000;
        int nfds =
#ifdef _WIN32
            0;
#else
            sock_ + 1;
#endif
        int sel = select(nfds, &rfds, nullptr, nullptr, &tv);
        if (sel <= 0) continue;

        sockaddr_in from{};
        socklen_t fromlen = sizeof(from);
        int n = static_cast<int>(recvfrom(sock_, reinterpret_cast<char*>(buf.data()), buf.size(), 0,
                         reinterpret_cast<sockaddr*>(&from), &fromlen));
        if (n < static_cast<int>(sizeof(UdpHeader))) continue;

        const auto* hdr = reinterpret_cast<const UdpHeader*>(buf.data());
        if (hdr->magic != kProtoMagic) continue;
        if (hdr->payload_len + sizeof(UdpHeader) > static_cast<size_t>(n)) continue;
        if (hdr->relay_token != peer_.relay_token && hdr->type != PKT_STUN_RESP) continue;

        const uint8_t* pay = buf.data() + sizeof(UdpHeader);
        int64_t now = NowMs();

        {
            std::lock_guard<std::mutex> lk(state_mtx_);
            rx_bytes_ += static_cast<uint64_t>(n);
            if (hdr->type != PKT_RELAY_BIND_ACK) last_peer_rx_ms_ = now;
        }

        if (hdr->type == PKT_RELAY_BIND_ACK) {
            bool first_bind = false;
            {
                std::lock_guard<std::mutex> lk(state_mtx_);
                first_bind = !relay_bound_;
                relay_bound_ = true;
                last_relay_rx_ms_ = now;
                if (!p2p_established_) {
                    mode_ = LinkMode::RELAY;
                }
            }
            if (first_bind) {
                Logf("P2P", "Relay bound via %s (role=%d token=%u)",
                     AddrToString(relay_addr_).c_str(), static_cast<int>(role_), peer_.relay_token);
            }
            continue;
        }

        if (hdr->type == PKT_PUNCH_SYN && hdr->payload_len >= sizeof(PunchPayload)) {
            const auto* pp = reinterpret_cast<const PunchPayload*>(pay);
            if (pp->role == static_cast<uint8_t>(role_)) continue;
            PunchPayload ack = *pp;
            ack.role = static_cast<uint8_t>(role_);
            // Send 2 ACKs + immediate PING so peer locks direct P2P in 1 RTT!
            SendRawTo(from, PKT_PUNCH_ACK, FLAG_NONE, peer_.relay_token, hdr->seq, &ack, sizeof(ack));
            SendRawTo(from, PKT_PUNCH_ACK, FLAG_NONE, peer_.relay_token, hdr->seq, &ack, sizeof(ack));
            PingPayload ping{};
            ping.send_time_us = NowUs();
            ping.path_kind = 0;
            SendRawTo(from, PKT_PING, FLAG_NONE, peer_.relay_token, 0, &ping, sizeof(ping));

            bool newly_locked = false;
            bool is_lan = (pp->candidate_kind == 0);
            {
                std::lock_guard<std::mutex> lk(state_mtx_);
                if (!p2p_established_ || (is_lan && !p2p_is_lan_)) {
                    p2p_established_ = true;
                    p2p_is_lan_ = is_lan;
                    p2p_addr_ = from;
                    mode_ = is_lan ? LinkMode::P2P_LAN : LinkMode::P2P_WAN;
                    newly_locked = true;
                }
                last_p2p_rx_ms_ = now;
            }
            if (newly_locked) {
                Logf("P2P", "LOCKED %s (via SYN) peer=%s",
                     is_lan ? "P2P_LAN" : "P2P_WAN", AddrToString(from).c_str());
            }
            continue;
        }

        if (hdr->type == PKT_PUNCH_ACK && hdr->payload_len >= sizeof(PunchPayload)) {
            const auto* pp = reinterpret_cast<const PunchPayload*>(pay);
            if (pp->role == static_cast<uint8_t>(role_)) continue;
            uint64_t rtt_us = (NowUs() > pp->timestamp_us) ? (NowUs() - pp->timestamp_us) : 0;

            bool newly_locked = false;
            bool is_lan = (pp->candidate_kind == 0);
            {
                std::lock_guard<std::mutex> lk(state_mtx_);
                punch_ack_++;
                if (!p2p_established_ || (is_lan && !p2p_is_lan_)) {
                    p2p_established_ = true;
                    p2p_is_lan_ = is_lan;
                    p2p_addr_ = from;
                    mode_ = is_lan ? LinkMode::P2P_LAN : LinkMode::P2P_WAN;
                    newly_locked = true;
                }
                last_p2p_rx_ms_ = now;
                if (rtt_us > 0 && rtt_us < 2000000) {
                    rtt_ms_ = static_cast<double>(rtt_us) / 1000.0;
                }
            }
            if (newly_locked) {
                Logf("P2P", "LOCKED %s (via ACK) peer=%s rtt=%.2fms",
                     is_lan ? "P2P_LAN" : "P2P_WAN", AddrToString(from).c_str(),
                     static_cast<double>(rtt_us) / 1000.0);
            }
            continue;
        }

        if (hdr->type == PKT_PING && hdr->payload_len >= sizeof(PingPayload)) {
            uint8_t rflags = (hdr->flags & FLAG_VIA_RELAY) ? FLAG_VIA_RELAY : FLAG_NONE;
            SendRawTo(from, PKT_PONG, rflags, peer_.relay_token, hdr->seq, pay, hdr->payload_len);
            std::lock_guard<std::mutex> lk(state_mtx_);
            if (rflags == FLAG_NONE) last_p2p_rx_ms_ = now;
            else last_relay_rx_ms_ = now;
            continue;
        }

        if (hdr->type == PKT_PONG && hdr->payload_len >= sizeof(PingPayload)) {
            const auto* pp = reinterpret_cast<const PingPayload*>(pay);
            uint64_t now_u = NowUs();
            if (now_u > pp->send_time_us) {
                double sample = static_cast<double>(now_u - pp->send_time_us) / 1000.0;
                std::lock_guard<std::mutex> lk(state_mtx_);
                rtt_ms_ = (rtt_ms_ <= 0.01) ? sample : (rtt_ms_ * 0.7 + sample * 0.3);
                if (pp->path_kind == 0) last_p2p_rx_ms_ = now;
                else last_relay_rx_ms_ = now;
            }
            continue;
        }

        {
            std::lock_guard<std::mutex> lk(state_mtx_);
            if ((hdr->flags & FLAG_VIA_RELAY) == 0 && p2p_established_) {
                last_p2p_rx_ms_ = now;
            } else if (hdr->flags & FLAG_VIA_RELAY) {
                last_relay_rx_ms_ = now;
            }
        }

        if (on_packet_) {
            on_packet_(*hdr, pay, hdr->payload_len);
        }
    }
}

TransportStats UdpP2PTransport::GetStats() const {
    std::lock_guard<std::mutex> lk(state_mtx_);
    TransportStats st;
    st.mode = mode_;
    st.rtt_ms = rtt_ms_;
    st.tx_bytes = tx_bytes_;
    st.rx_bytes = rx_bytes_;
    st.p2p_punch_sent = punch_sent_;
    st.p2p_punch_ack = punch_ack_;
    st.peer_heard = last_peer_rx_ms_ != 0;
    if (st.peer_heard) st.peer_silent_ms = NowMs() - last_peer_rx_ms_;
    if (p2p_established_) {
        st.active_remote_addr = AddrToString(p2p_addr_);
    } else if (relay_bound_ && has_relay_addr_) {
        st.active_remote_addr = AddrToString(relay_addr_) + " (Relay)";
    }
    return st;
}

} // namespace openremote
