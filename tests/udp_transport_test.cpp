// Which way two computers find to each other over IPv4 and IPv6. Everything stays on this computer.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "clock.h"
#include "udp_transport.h"

using namespace openremote;

namespace {

int failed = 0;

void Check(const char* what, bool ok) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failed;
}

bool WaitFor(const std::function<bool()>& what, int ms) {
    const int64_t end = NowMs() + ms;
    while (!what()) {
        if (NowMs() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

struct Pair {
    UdpP2PTransport host, viewer;
    std::atomic<int> to_host{0}, to_viewer{0};

    bool Start(const std::vector<std::string>& ips) {
        if (!host.BindLocal(0) || !viewer.BindLocal(0)) return false;
        auto sees = [&](const UdpP2PTransport& other) {
            PeerCandidates c;
            c.lan_ips = ips;
            c.lan_udp_port = other.LocalPort();
            c.relay_token = 4711;
            return c;
        };
        auto count = [](std::atomic<int>& n) {
            return [&n](const UdpHeader& h, Bytes p) { if (h.type == PKT_CLIPBOARD && p.size() == kMaxUdpPayload) ++n; };
        };
        return host.StartSession(ROLE_HOST, sees(viewer), count(to_host)) && viewer.StartSession(ROLE_VIEWER, sees(host), count(to_viewer));
    }
    bool Linked(LinkMode mode, bool ipv6) {
        return WaitFor([&] {
            const auto h = host.GetStats(), v = viewer.GetStats();
            return h.mode == mode && v.mode == mode && h.direct_ipv6 == ipv6 && v.direct_ipv6 == ipv6;
        }, 4000);
    }
    bool Exchange() { // the largest packets there are
        const std::vector<uint8_t> data(kMaxUdpPayload, 7);
        for (int i = 0; i < 50; ++i) {
            host.SendAppPacket(PKT_CLIPBOARD, FLAG_NONE, data);
            viewer.SendAppPacket(PKT_CLIPBOARD, FLAG_NONE, data);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return WaitFor([&] { return to_host >= 50 && to_viewer >= 50; }, 2000);
    }
};

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    {
        UdpEndpoint a, b;
        a.v6.sin6_family = AF_INET6;
        a.v6.sin6_port = htons(5);
        inet_pton(AF_INET6, "2001:db8::1", &a.v6.sin6_addr);
        b.v4.sin_family = AF_INET;
        b.v4.sin_port = htons(5);
        inet_pton(AF_INET, "1.2.3.4", &b.v4.sin_addr);
        UdpEndpoint c = a;
        Check("addresses as text", a.ToString() == "[2001:db8::1]:5" && a.Ip() == "2001:db8::1" && b.ToString() == "1.2.3.4:5" && b.Ip() == "1.2.3.4");
        Check("addresses compared", a == c && !(a == b));
        c.v6.sin6_port = htons(6);
        Check("the port counts", !(a == c));
    }
    {
        Pair p;
        Check("only IPv6: starts", p.Start({"::1"}));
        Check("only IPv6: direct", p.Linked(LinkMode::P2P_WAN, true));
        Check("only IPv6: address shown without the port", p.viewer.GetStats().active_remote_ip == "::1");
        Check("only IPv6: packets arrive both ways", p.Exchange());
    }
    {
        Pair p;
        Check("both: starts", p.Start({"::1", "127.0.0.1"}));
        Check("both: the local network is preferred", p.Linked(LinkMode::P2P_LAN, false));
        Check("both: packets arrive both ways", p.Exchange());
    }
    {
        Pair p;
        const int64_t t = NowMs();
        Check("nonsense and unreachable addresses: starts", p.Start({"1::2::3", "", "2001:db8::1", "127.0.0.1"}));
        Check("nonsense and unreachable addresses: no delay", NowMs() - t < 1000);
        Check("nonsense and unreachable addresses: direct by the good one", p.Linked(LinkMode::P2P_LAN, false));
    }
    const int64_t t = NowMs();
    const auto ips = UdpP2PTransport::EnumeratePublicIPv6s();
    std::printf("      public IPv6 addresses here: %zu, found in %lld ms\n", ips.size(), static_cast<long long>(NowMs() - t));
    Check("no more than four", ips.size() <= 4);
    for (const auto& ip : ips) {
        in6_addr a{};
        Check("is a public one", inet_pton(AF_INET6, ip.c_str(), &a) == 1 && (a.s6_addr[0] & 0xE0) == 0x20);
    }
    if (!ips.empty()) {
        // The log would show the addresses of this computer, and everybody can read the output of CI
#ifdef _WIN32
        const bool silent = std::freopen("NUL", "w", stderr) != nullptr;
#else
        const bool silent = std::freopen("/dev/null", "w", stderr) != nullptr;
#endif
        Check("public addresses: kept out of the output", silent);
        Pair p;
        Check("public addresses: starts", p.Start(ips));
        Check("public addresses: direct", p.Linked(LinkMode::P2P_WAN, true));
        Check("public addresses: packets arrive both ways", p.Exchange());
    }
    std::printf("%s\n", failed ? "FAILED" : "all ok");
    return failed ? 1 : 0;
}
