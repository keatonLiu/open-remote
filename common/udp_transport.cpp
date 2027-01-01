#include "udp_transport.h"
#include "clock.h"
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
#include <utility>
#include <cmath>
#include <cstring>
#include <random>

namespace openremote {

namespace {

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

openremote_sock_t OpenUdpSocket(int family) {
    openremote_sock_t s = socket(family, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidUdpSock) return s;
#ifdef _WIN32
    DWORD bytes_ret = 0;
    BOOL new_behavior = FALSE;
    WSAIoctl(s, SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior), nullptr, 0, &bytes_ret, nullptr, nullptr);
#endif
    const int buf_sz = 4 * 1024 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buf_sz), sizeof(buf_sz));
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&buf_sz), sizeof(buf_sz));
    return s;
}

// 2000::/3 without the tunnels Teredo (2001::/32) and 6to4 (2002::/16), which are slower than the relay server
bool IsPublicIPv6(const in6_addr& a) {
    const uint8_t* b = a.s6_addr;
    return (b[0] & 0xE0) == 0x20 && !(b[0] == 0x20 && b[1] == 0x01 && b[2] == 0 && b[3] == 0) && !(b[0] == 0x20 && b[1] == 0x02);
}

std::string IPv6Text(const in6_addr& a) {
    char ip[INET6_ADDRSTRLEN] = {};
    inet_ntop(AF_INET6, &a, ip, sizeof(ip));
    return ip;
}

} // namespace

bool UdpEndpoint::operator==(const UdpEndpoint& o) const {
    if (sa.sa_family != o.sa.sa_family) return false;
    return IsV6() ? v6.sin6_port == o.v6.sin6_port && std::memcmp(&v6.sin6_addr, &o.v6.sin6_addr, sizeof(v6.sin6_addr)) == 0
                  : v4.sin_port == o.v4.sin_port && v4.sin_addr.s_addr == o.v4.sin_addr.s_addr;
}

std::string UdpEndpoint::Ip() const {
    if (IsV6()) return IPv6Text(v6.sin6_addr);
    char ip[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &v4.sin_addr, ip, sizeof(ip));
    return ip;
}

std::string UdpEndpoint::ToString() const {
    return IsV6() ? "[" + Ip() + "]:" + std::to_string(ntohs(v6.sin6_port)) : Ip() + ":" + std::to_string(ntohs(v4.sin_port));
}

UdpP2PTransport::UdpP2PTransport() {
    EnsureNetInit();
}

UdpP2PTransport::~UdpP2PTransport() {
    StopSession();
    CloseUdpSocket(sock_);
    CloseUdpSocket(sock6_);
}

bool UdpP2PTransport::ResolveIPv4(const std::string& host, uint16_t port, UdpEndpoint& out) {
    if (host.empty() || port == 0) return false;
    out = {};
    out.v4.sin_family = AF_INET;
    out.v4.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &out.v4.sin_addr) == 1) {
        return true;
    }
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
        return false;
    }
    out.v4.sin_addr = reinterpret_cast<sockaddr_in*>(res->ai_addr)->sin_addr;
    freeaddrinfo(res);
    return true;
}

bool UdpP2PTransport::BindLocal(uint16_t preferred_port) {
    // The other computer is told one port for both, so IPv6 needs the one that IPv4 got. If that is taken, another pair.
    for (int attempt = 0; attempt < 5; ++attempt) {
        CloseUdpSocket(sock_);
        CloseUdpSocket(sock6_);
        sock_ = OpenUdpSocket(AF_INET);
        if (sock_ == kInvalidUdpSock) return false;

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(preferred_port);
        socklen_t len = sizeof(addr);
        if (bind(sock_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
            getsockname(sock_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
            CloseUdpSocket(sock_);
            return false;
        }
        local_port_ = ntohs(addr.sin_port);

        sock6_ = OpenUdpSocket(AF_INET6);
        if (sock6_ == kInvalidUdpSock) break; // no IPv6 here
        const int on = 1;
        setsockopt(sock6_, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&on), sizeof(on));
        sockaddr_in6 addr6{};
        addr6.sin6_family = AF_INET6;
        addr6.sin6_port = addr.sin_port;
        if (bind(sock6_, reinterpret_cast<sockaddr*>(&addr6), sizeof(addr6)) == 0) break;
        CloseUdpSocket(sock6_);
        if (preferred_port != 0) break;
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
            if (!std::ranges::contains(result, s)) {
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
            if (!std::ranges::contains(result, s)) {
                result.push_back(s);
            }
        }
        freeifaddrs(ifa_list);
    }
#endif
    return result;
}

std::vector<std::string> UdpP2PTransport::EnumeratePublicIPv6s() {
    EnsureNetInit();
    constexpr size_t kMax = 4; // a computer can have many, and each is one more to try for the other one
    std::vector<std::string> result;
    auto add = [&](const in6_addr& a) {
        std::string s = IPv6Text(a);
        if (IsPublicIPv6(a) && result.size() < kMax && !std::ranges::contains(result, s)) result.push_back(std::move(s));
    };

    // Connecting a UDP socket sends nothing, it only makes the system choose the way out. What we send comes from that
    // address, so it is the one a firewall will let the answers back in to.
    openremote_sock_t s = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidUdpSock) return result;
    sockaddr_in6 a{};
    a.sin6_family = AF_INET6;
    a.sin6_port = htons(53);
    inet_pton(AF_INET6, "2400:3200::1", &a.sin6_addr);
    socklen_t len = sizeof(a);
    const bool way_out = connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) == 0;
    CloseUdpSocket(s);
    if (!way_out || !IsPublicIPv6(a.sin6_addr)) return result;
    add(a.sin6_addr);

#ifdef _WIN32
    constexpr ULONG kFlags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG sz = 16384;
    std::vector<uint8_t> buf;
    DWORD ret = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && ret == ERROR_BUFFER_OVERFLOW; ++i) {
        buf.resize(sz);
        ret = GetAdaptersAddresses(AF_INET6, kFlags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &sz);
    }
    if (ret != NO_ERROR) return result;
    for (auto* ad = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); ad; ad = ad->Next) {
        if (ad->OperStatus != IfOperStatusUp) continue;
        for (auto* ua = ad->FirstUnicastAddress; ua; ua = ua->Next) {
            if (ua->DadState == IpDadStatePreferred && ua->Address.lpSockaddr && ua->Address.lpSockaddr->sa_family == AF_INET6) {
                add(reinterpret_cast<sockaddr_in6*>(ua->Address.lpSockaddr)->sin6_addr);
            }
        }
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return result;
    for (auto* ifa = list; ifa; ifa = ifa->ifa_next) {
        if (ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_INET6 && (ifa->ifa_flags & IFF_UP)) {
            add(reinterpret_cast<sockaddr_in6*>(ifa->ifa_addr)->sin6_addr);
        }
    }
    freeifaddrs(list);
#endif
    return result;
}

int UdpP2PTransport::Receive(std::span<uint8_t> buf, UdpEndpoint& from, int timeout_us) {
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(sock_, &rfds);
    if (sock6_ != kInvalidUdpSock) FD_SET(sock6_, &rfds);
    timeval tv{};
    tv.tv_usec = timeout_us;
#ifdef _WIN32
    const int nfds = 0;
#else
    const int nfds = std::max(sock_, sock6_) + 1;
#endif
    if (select(nfds, &rfds, nullptr, nullptr, &tv) <= 0) return 0;
    // Taking turns, or a busy one would keep the other from being heard
    const bool has4 = FD_ISSET(sock_, &rfds) != 0, has6 = sock6_ != kInvalidUdpSock && FD_ISSET(sock6_, &rfds) != 0;
    last_was_v6_ = has6 && (!has4 || !last_was_v6_);
    from = {};
    socklen_t len = sizeof(from);
    return static_cast<int>(recvfrom(last_was_v6_ ? sock6_ : sock_, reinterpret_cast<char*>(buf.data()),
                                     static_cast<int>(buf.size()), 0, &from.sa, &len));
}

bool UdpP2PTransport::SendRawTo(const UdpEndpoint& dst, uint8_t type, uint8_t flags,
                                uint32_t token, uint32_t seq, Bytes payload) {
    uint8_t pkt[sizeof(UdpHeader) + 2048];
    const openremote_sock_t sock = dst.IsV6() ? sock6_ : sock_;
    if (sock == kInvalidUdpSock || payload.size() > sizeof(pkt) - sizeof(UdpHeader)) return false;

    const UdpHeader hdr{
        .magic = kProtoMagic,
        .type = type,
        .flags = flags,
        .payload_len = static_cast<uint16_t>(payload.size()),
        .relay_token = token,
        .seq = seq,
    };
    std::memcpy(pkt, &hdr, sizeof(hdr));
    std::ranges::copy(payload, pkt + sizeof(hdr));
    int sent = static_cast<int>(sendto(sock, reinterpret_cast<const char*>(pkt),
                      static_cast<int>(sizeof(hdr) + payload.size()), 0,
                      &dst.sa, dst.Size()));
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

    UdpEndpoint s1, s2;
    bool ok1 = ResolveIPv4(server_host, stun1_port, s1);
    bool ok2 = ResolveIPv4(server_host, stun2_port, s2);
    if (!ok1) return res;

    std::random_device rd;
    uint64_t nonce1 = (static_cast<uint64_t>(rd()) << 32) | rd();
    uint64_t nonce2 = nonce1 ^ 0xA5A5A5A55A5A5A5Au;

    StunReqPayload req1{nonce1};
    StunReqPayload req2{nonce2};

    for (int attempt = 0; attempt < 3; ++attempt) {
        SendRawTo(s1, PKT_STUN_REQ, FLAG_NONE, 0, 1, BytesOf(req1));
        if (ok2) SendRawTo(s2, PKT_STUN_REQ, FLAG_NONE, 0, 2, BytesOf(req2));

        int64_t deadline = NowMs() + timeout_ms / 3;
        while (NowMs() < deadline) {
            uint8_t buf[512];
            UdpEndpoint from;
            const int n = Receive(buf, from, 40000);
            if (n <= 0) continue;
            const Bytes packet(buf, static_cast<size_t>(n));
            const auto hdr = ReadAs<UdpHeader>(packet);
            const auto pay = ReadAs<StunRespPayload>(packet, sizeof(UdpHeader));
            if (!hdr || !pay || hdr->magic != kProtoMagic || hdr->type != PKT_STUN_RESP) continue;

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
        UdpEndpoint a;
        if (inet_pton(AF_INET6, ip.c_str(), &a.v6.sin6_addr) == 1) {
            if (sock6_ == kInvalidUdpSock) return;
            a.v6.sin6_family = AF_INET6;
            a.v6.sin6_port = htons(port);
            kind = 3;
        } else if (!ResolveIPv4(ip, port, a)) {
            return;
        }
        if (std::ranges::none_of(punch_targets_, [&](const PunchTarget& t) { return t.addr == a; })) punch_targets_.push_back({a, kind});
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
    maint_thread_ = std::jthread([this](std::stop_token stop) { MaintenanceLoop(std::move(stop)); });
    return true;
}

void UdpP2PTransport::StopSession() {
    running_.store(false);
    maint_thread_.request_stop();
    if (recv_thread_.joinable()) recv_thread_.join();
    if (maint_thread_.joinable()) maint_thread_.join();
    std::lock_guard<std::mutex> lk(state_mtx_);
    mode_ = LinkMode::DISCONNECTED;
    p2p_established_ = false;
    relay_bound_ = false;
}

void UdpP2PTransport::SendRelayBind() {
    if (!has_relay_addr_ || peer_.relay_token == 0) return;
    const RelayBindPayload p{.role = std::to_underlying(role_), .magic_check = kProtoMagic};
    SendRawTo(relay_addr_, PKT_RELAY_BIND, FLAG_VIA_RELAY, peer_.relay_token, 0, BytesOf(p));
}

void UdpP2PTransport::SendPunchBurst() {
    if (punch_targets_.empty() || peer_.relay_token == 0) return;
    uint16_t epoch;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        epoch = punch_epoch_;
    }
    for (const auto& t : punch_targets_) {
        const PunchPayload p{
            .role = std::to_underlying(role_),
            .candidate_kind = t.kind,
            .punch_epoch = epoch,
            .timestamp_us = NowUs(),
        };
        if (SendRawTo(t.addr, PKT_PUNCH_SYN, FLAG_NONE, peer_.relay_token, epoch, BytesOf(p))) {
            std::lock_guard<std::mutex> lk(state_mtx_);
            punch_sent_++;
        }
    }
}

void UdpP2PTransport::SendPing() {
    UdpEndpoint dst;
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
    const PingPayload p{.send_time_us = NowUs(), .path_kind = path_kind};
    SendRawTo(dst, PKT_PING, flags, peer_.relay_token, 0, BytesOf(p));
}

bool UdpP2PTransport::SendAppPacket(uint8_t pkt_type, uint8_t flags, Bytes payload, uint32_t seq) {
    UdpEndpoint dst;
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
    return SendRawTo(dst, pkt_type, final_flags, peer_.relay_token, seq, payload);
}

void UdpP2PTransport::MaintenanceLoop(std::stop_token stop) {
    SendRelayBind();
    SendPunchBurst();

    int tick = 0;
    while (SleepUnlessStopped(stop, std::chrono::milliseconds(200))) {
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

bool UdpP2PTransport::UseDirectPath(const UdpEndpoint& from, bool is_lan, int64_t now_ms) {
    last_p2p_rx_ms_ = now_ms;
    if (p2p_established_ && (!is_lan || p2p_is_lan_)) return false; // the local network is better than any other way
    p2p_established_ = true;
    p2p_is_lan_ = is_lan;
    p2p_addr_ = from;
    mode_ = is_lan ? LinkMode::P2P_LAN : LinkMode::P2P_WAN;
    return true;
}

void UdpP2PTransport::RecvLoop() {
    std::vector<uint8_t> buf(65536);
    while (running_.load()) {
        UdpEndpoint from;
        const int n = Receive(buf, from, 20000);
        if (n <= 0) continue;
        const Bytes packet(buf.data(), static_cast<size_t>(n));
        const auto hdr = ReadAs<UdpHeader>(packet);
        if (!hdr || hdr->magic != kProtoMagic || hdr->payload_len > packet.size() - sizeof(UdpHeader)) continue;
        if (hdr->relay_token != peer_.relay_token && hdr->type != PKT_STUN_RESP) continue;

        const Bytes payload = packet.subspan(sizeof(UdpHeader), hdr->payload_len);
        const int64_t now = NowMs();

        {
            std::lock_guard<std::mutex> lk(state_mtx_);
            rx_bytes_ += packet.size();
            if (hdr->type != PKT_RELAY_BIND_ACK) last_peer_rx_ms_ = now;
        }

        switch (hdr->type) {
        case PKT_RELAY_BIND_ACK: {
            bool first_bind = false;
            {
                std::lock_guard<std::mutex> lk(state_mtx_);
                first_bind = !std::exchange(relay_bound_, true);
                last_relay_rx_ms_ = now;
                if (!p2p_established_) mode_ = LinkMode::RELAY;
            }
            if (first_bind) {
                Logf("P2P", "Relay bound via %s (role=%d token=%u)",
                     relay_addr_.ToString().c_str(), static_cast<int>(role_), peer_.relay_token);
            }
            continue;
        }

        case PKT_PUNCH_SYN: {
            const auto punch = ReadAs<PunchPayload>(payload);
            if (!punch) break;
            if (punch->role == std::to_underlying(role_)) continue;
            PunchPayload ack = *punch;
            ack.role = std::to_underlying(role_);
            // Send 2 ACKs + immediate PING so peer locks direct P2P in 1 RTT!
            SendRawTo(from, PKT_PUNCH_ACK, FLAG_NONE, peer_.relay_token, hdr->seq, BytesOf(ack));
            SendRawTo(from, PKT_PUNCH_ACK, FLAG_NONE, peer_.relay_token, hdr->seq, BytesOf(ack));
            const PingPayload ping{.send_time_us = NowUs()};
            SendRawTo(from, PKT_PING, FLAG_NONE, peer_.relay_token, 0, BytesOf(ping));

            const bool is_lan = punch->candidate_kind == 0;
            bool newly_locked = false;
            {
                std::lock_guard<std::mutex> lk(state_mtx_);
                newly_locked = UseDirectPath(from, is_lan, now);
            }
            if (newly_locked) {
                Logf("P2P", "LOCKED %s (via SYN) peer=%s",
                     is_lan ? "P2P_LAN" : "P2P_WAN", from.ToString().c_str());
            }
            continue;
        }

        case PKT_PUNCH_ACK: {
            const auto punch = ReadAs<PunchPayload>(payload);
            if (!punch) break;
            if (punch->role == std::to_underlying(role_)) continue;
            const uint64_t now_us = NowUs();
            const uint64_t rtt_us = now_us > punch->timestamp_us ? now_us - punch->timestamp_us : 0;

            const bool is_lan = punch->candidate_kind == 0;
            bool newly_locked = false;
            {
                std::lock_guard<std::mutex> lk(state_mtx_);
                punch_ack_++;
                newly_locked = UseDirectPath(from, is_lan, now);
                if (rtt_us > 0 && rtt_us < 2000000) rtt_ms_ = static_cast<double>(rtt_us) / 1000.0;
            }
            if (newly_locked) {
                Logf("P2P", "LOCKED %s (via ACK) peer=%s rtt=%.2fms",
                     is_lan ? "P2P_LAN" : "P2P_WAN", from.ToString().c_str(),
                     static_cast<double>(rtt_us) / 1000.0);
            }
            continue;
        }

        case PKT_PING: {
            if (payload.size() < sizeof(PingPayload)) break;
            const uint8_t reply_flags = hdr->flags & FLAG_VIA_RELAY;
            SendRawTo(from, PKT_PONG, reply_flags, peer_.relay_token, hdr->seq, payload);
            std::lock_guard<std::mutex> lk(state_mtx_);
            (reply_flags == FLAG_NONE ? last_p2p_rx_ms_ : last_relay_rx_ms_) = now;
            continue;
        }

        case PKT_PONG: {
            const auto ping = ReadAs<PingPayload>(payload);
            if (!ping) break;
            const uint64_t now_us = NowUs();
            if (now_us > ping->send_time_us) {
                const double sample = static_cast<double>(now_us - ping->send_time_us) / 1000.0;
                std::lock_guard<std::mutex> lk(state_mtx_);
                rtt_ms_ = (rtt_ms_ <= 0.01) ? sample : (rtt_ms_ * 0.7 + sample * 0.3);
                (ping->path_kind == 0 ? last_p2p_rx_ms_ : last_relay_rx_ms_) = now;
            }
            continue;
        }

        default:
            break;
        }

        {
            std::lock_guard<std::mutex> lk(state_mtx_);
            if (hdr->flags & FLAG_VIA_RELAY) last_relay_rx_ms_ = now;
            else if (p2p_established_) last_p2p_rx_ms_ = now;
        }

        if (on_packet_) on_packet_(*hdr, payload);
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
        st.active_remote_addr = p2p_addr_.ToString();
        st.active_remote_ip = p2p_addr_.Ip();
        st.direct_ipv6 = p2p_addr_.IsV6();
    } else if (relay_bound_ && has_relay_addr_) {
        st.active_remote_addr = relay_addr_.ToString() + " (Relay)";
        st.active_remote_ip = relay_addr_.Ip();
    }
    return st;
}

} // namespace openremote
