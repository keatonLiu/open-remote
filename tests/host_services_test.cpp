// Regression test: closing remote terminals and port mappings must never block the network thread.
// (On macOS, close() on a pty that another thread was reading froze the whole app.)
// Runs HostServices behind a real loopback UDP session; any step that hangs fails the test.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "host_services.h"
#include "reliable_channel.h"
#include "udp_transport.h"

using namespace openremote;
using Clock = std::chrono::steady_clock;

namespace {

std::atomic<const char*> g_step{"start"};
std::atomic<int64_t> g_deadline_ms{0};

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

[[noreturn]] void Fail(const char* why) {
    std::printf("[FAIL] %s: %s\n", g_step.load(), why);
    std::fflush(stdout);
    std::_Exit(1);
}

void Step(const char* name, int budget_ms) {
    g_step.store(name);
    g_deadline_ms.store(NowMs() + budget_ms);
    std::printf("[....] %s\n", name);
    std::fflush(stdout);
}

bool WaitFor(const std::function<bool()>& cond, int ms) {
    for (int64_t end = NowMs() + ms; NowMs() < end;) {
        if (cond()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return cond();
}

struct Peer {
    UdpP2PTransport tr;
    ReliableChannel ch;
    std::atomic<bool> drop_data{false};
    void OnPacket(const UdpHeader& h, const uint8_t* p, size_t n) {
        if (h.type == PKT_SVC_DATA && !drop_data.load()) ch.OnDataPacket(p, n);
        if (h.type == PKT_SVC_ACK) ch.OnAckPacket(p, n);
    }
};

} // namespace

int main() {
#ifndef _WIN32
    setenv("SHELL", "/bin/sh", 1);
#endif
    std::thread([]() {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            int64_t d = g_deadline_ms.load();
            if (d && NowMs() > d) Fail("timed out (deadlock?)");
        }
    }).detach();

    static Peer host, viewer;
    static HostServices services;
    std::mutex mtx;
    std::map<uint32_t, std::string> term_out;
    std::atomic<int> lists{0}, tunnel_ok{0}, tunnel_bytes{0};

    Step("connect", 8000);
    if (!host.tr.BindLocal(0) || !viewer.tr.BindLocal(0)) Fail("bind");
    host.ch.Reset(&host.tr, [&](uint8_t s, uint8_t op, uint32_t id, const uint8_t* d, size_t n) {
        services.OnMessage(s, op, id, d, n);
    });
    viewer.ch.Reset(&viewer.tr, [&](uint8_t s, uint8_t op, uint32_t id, const uint8_t* d, size_t n) {
        if (s == SVC_TERM && op == TERM_DATA) {
            std::lock_guard<std::mutex> lk(mtx);
            term_out[id].append(reinterpret_cast<const char*>(d), n);
        }
        if (s == SVC_FS && op == FS_LIST_RESP) lists++;
        if (s == SVC_TUNNEL && op == TUN_OPEN_ACK && n && d[0] == '1') tunnel_ok++;
        if (s == SVC_TUNNEL && op == TUN_DATA) tunnel_bytes += static_cast<int>(n);
    });
    services.AttachChannel(&host.ch);
    auto candidates = [](uint16_t port) {
        PeerCandidates c;
        c.pub_ip = "127.0.0.1";
        c.pub_port = port;
        c.lan_udp_port = port;
        c.relay_token = 4242;
        return c;
    };
    host.tr.StartSession(ROLE_HOST, candidates(viewer.tr.LocalPort()),
                         [&](const UdpHeader& h, const uint8_t* p, size_t n) { host.OnPacket(h, p, n); });
    viewer.tr.StartSession(ROLE_VIEWER, candidates(host.tr.LocalPort()),
                           [&](const UdpHeader& h, const uint8_t* p, size_t n) { viewer.OnPacket(h, p, n); });
    auto linked = [](Peer& p) {
        LinkMode m = p.tr.GetStats().mode;
        return m == LinkMode::P2P_LAN || m == LinkMode::P2P_WAN;
    };
    if (!WaitFor([&] { return linked(host) && linked(viewer); }, 7000)) Fail("no link");
    std::thread([]() {
        for (;;) {
            host.ch.TickRetransmit();
            viewer.ch.TickRetransmit();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }).detach();

    auto open_term = [&](uint32_t id) {
        uint16_t sz[2] = {100, 30};
        viewer.ch.Send(SVC_TERM, TERM_OPEN, id, sz, sizeof(sz));
        if (!WaitFor([&] { std::lock_guard<std::mutex> lk(mtx); return !term_out[id].empty(); }, 10000))
            Fail("terminal printed nothing");
    };
    auto type = [&](uint32_t id, const std::string& s) { viewer.ch.SendString(SVC_TERM, TERM_DATA, id, s); };
    auto expect = [&](uint32_t id, const char* text) {
        if (!WaitFor([&] { std::lock_guard<std::mutex> lk(mtx);
                           return term_out[id].find(text) != std::string::npos; }, 10000)) {
            std::printf("output: %s\n", term_out[id].c_str());
            Fail("expected terminal output missing");
        }
    };
    // The host answers this on its network thread, so an answer proves that thread is not stuck
    auto host_responds = [&]() {
        int before = lists.load();
        viewer.ch.SendString(SVC_FS, FS_LIST_REQ, 1, "");
        if (!WaitFor([&] { return lists.load() > before; }, 5000)) Fail("network thread is stuck");
    };

    Step("terminal runs commands", 25000);
    open_term(1);
#ifdef _WIN32
    type(1, "echo \"sum_$(40+2)\"\r");
#else
    type(1, "echo sum_$((40+2))\r");
#endif
    expect(1, "sum_42");

    Step("closing an idle terminal", 8000);
    viewer.ch.SendString(SVC_TERM, TERM_CLOSE, 1, "");
    host_responds();

#ifndef _WIN32
    Step("shell does not inherit our descriptors", 25000);
    if (dup2(0, 50) != 50 && dup2(1, 50) != 50) Fail("dup2");
    open_term(2);
    type(2, "if (: >&50) 2>/dev/null; then echo fd_$((1+0)); else echo fd_$((5+4)); fi\r");
    expect(2, "fd_");
    if (!WaitFor([&] { std::lock_guard<std::mutex> lk(mtx);
                       return term_out[2].find("fd_9") != std::string::npos; }, 3000)) Fail("descriptor 50 leaked");

    Step("closing a terminal whose program ignores its input", 15000);
    type(2, "sleep 60\r");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    type(2, std::string(300 * 1024, 'x'));
    host_responds();
    viewer.ch.SendString(SVC_TERM, TERM_CLOSE, 2, "");
    host_responds();
#endif

    // A local server that sends without pause
    auto lsn = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t alen = sizeof(a);
    if (bind(lsn, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || listen(lsn, 4) != 0 ||
        getsockname(lsn, reinterpret_cast<sockaddr*>(&a), &alen) != 0) Fail("listen");
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
    std::thread([lsn]() {
        auto c = accept(lsn, nullptr, nullptr);
        static char junk[8192];
        while (send(c, junk, sizeof(junk), 0) > 0) {}
    }).detach();

    Step("closing a busy tunnel while ACKs are missing", 20000);
    viewer.ch.SendString(SVC_TUNNEL, TUN_OPEN, 10, "127.0.0.1:" + std::to_string(ntohs(a.sin_port)));
    if (!WaitFor([&] { return tunnel_ok.load() == 1 && tunnel_bytes.load() > 0; }, 5000)) Fail("tunnel did not open");
    viewer.drop_data.store(true);
    if (!WaitFor([&] { return host.ch.InFlightCount() > 28; }, 5000)) Fail("send window never filled");
    viewer.ch.SendString(SVC_TUNNEL, TUN_CLOSE, 10, "");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    viewer.drop_data.store(false);
    host_responds();

    Step("refused tunnel", 8000);
    viewer.ch.SendString(SVC_TUNNEL, TUN_OPEN, 11, "127.0.0.1:1");
    host_responds();

    Step("ending the session with an idle terminal and a tunnel that is still connecting", 25000);
    open_term(3);
    viewer.ch.SendString(SVC_TUNNEL, TUN_OPEN, 12, "192.0.2.1:9"); // TEST-NET-1, never answers
    host_responds();
    g_deadline_ms.store(NowMs() + 4000);
    int64_t t0 = NowMs();
    host.ch.Clear();
    services.StopAll();
    host.tr.StopSession();
    services.StopAll();
    std::printf("       stopped in %lld ms\n", static_cast<long long>(NowMs() - t0));

    std::printf("[ALL PASS] host services shut down without blocking\n");
    std::fflush(stdout);
    std::_Exit(0);
}
