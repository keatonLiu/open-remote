// Cross-platform high-performance Signaling (TCP) + STUN (UDP x2) + Relay (UDP) Server
// Windows (MSVC) and Linux (g++ 11 or newer, see deploy_linux.sh). Tested by tests/server_test.py.

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using sock_t = SOCKET;
constexpr sock_t kInvalidSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <csignal>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
constexpr sock_t kInvalidSock = -1;
inline void close_sock(sock_t s) { close(s); }
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "bytes.h"
#include "clock.h"
#include "protocol.h"

using namespace openremote;

namespace {

std::atomic<bool> g_running{true};

std::string ip_to_str(const sockaddr_in& addr) {
    char buf[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf));
    return buf;
}

// Minimal safe JSON helpers for line-delimited signaling messages
std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}

// What follows "key": and then `opening`, or nothing if the key is not there
std::string_view json_value(std::string_view json, std::string_view key, std::string_view opening) {
    std::string pat;
    pat.append("\"").append(key).append("\":").append(opening);
    const size_t pos = json.find(pat);
    return pos == json.npos ? std::string_view() : json.substr(pos + pat.size());
}

std::string json_get_str(std::string_view json, std::string_view key, std::string_view if_empty = "") {
    std::string val;
    const std::string_view rest = json_value(json, key, "\"");
    for (size_t i = 0; i < rest.size() && rest[i] != '"'; ++i) {
        if (rest[i] == '\\' && i + 1 < rest.size()) ++i;
        val += rest[i];
    }
    return val.empty() ? std::string(if_empty) : val;
}

template <class T = int64_t>
T json_get_int(std::string_view json, std::string_view key, T def_val = 0) {
    std::string_view rest = json_value(json, key, "");
    rest.remove_prefix(std::min(rest.find_first_not_of(' '), rest.size()));
    int64_t val = 0;
    const auto [end, err] = std::from_chars(rest.data(), rest.data() + rest.size(), val);
    return err == std::errc() ? static_cast<T>(val) : def_val;
}

std::string json_get_raw_array(std::string_view json, std::string_view key) {
    const std::string_view rest = json_value(json, key, "[");
    const size_t end = rest.find(']');
    return end == rest.npos ? "[]" : "[" + std::string(rest.substr(0, end + 1));
}

// The TCP connection of one computer. Other computers' threads write to it as well, even while it is being closed.
class Connection {
public:
    explicit Connection(sock_t s) : sock_(s) {}

    void Send(std::string_view line) {
        std::lock_guard lk(mtx_);
        while (sock_ != kInvalidSock && !line.empty()) {
            const auto n = send(sock_, line.data(), static_cast<int>(line.size()), 0);
            if (n <= 0) break;
            line.remove_prefix(static_cast<size_t>(n));
        }
    }

    // The system may give the same number to the next connection at once: nobody may use it from here on
    void Close() {
        std::lock_guard lk(mtx_);
        if (sock_ != kInvalidSock) close_sock(std::exchange(sock_, kInvalidSock));
    }

private:
    std::mutex mtx_;
    sock_t sock_;
};

struct DeviceInfo {
    std::string device_id;
    std::string token;
    std::shared_ptr<Connection> conn;
    std::atomic<int64_t> last_seen_ms{0};
    // Under g_dev_mtx
    std::string lan_ips_json = "[]";
    uint16_t udp_port = 0;
    std::string pub_ip;
    uint16_t pub_port = 0;
    std::string nat_type;
};

std::mutex g_dev_mtx;
std::unordered_map<std::string, std::shared_ptr<DeviceInfo>> g_devices;
std::unordered_map<std::string, int64_t> g_updating; // gone for an update since; under g_dev_mtx
constexpr int64_t kUpdatingMs = 5 * 60 * 1000;
constexpr int64_t kOnlineMs = 35000; // clients ping every 10 s; a computer that lost its network never says goodbye
constexpr size_t kMaxLine = 64 * 1024;

std::shared_ptr<DeviceInfo> find_device(const std::string& id) {
    std::lock_guard lk(g_dev_mtx);
    const auto it = g_devices.find(id);
    return it != g_devices.end() ? it->second : nullptr;
}

bool is_updating_locked(const std::string& id) {
    const auto it = g_updating.find(id);
    return it != g_updating.end() && NowMs() - it->second < kUpdatingMs;
}

// Keeps passwords from being guessed. Wrong ones are counted per address, whatever computers they were for, and per
// computer, whatever addresses they came from. After too many, nothing is accepted for a minute, then two, and so on.
class PasswordGuard {
public:
    int64_t first_wait_ms = 60 * 1000;

    // Judges one attempt. Returns how long to wait, in ms, if there were too many wrong ones: a correct password is
    // refused then as well, or the answers would still tell which one it is.
    struct Verdict {
        bool ok = false;
        int64_t wait_ms = 0;
    };
    Verdict Judge(const std::string& address, const std::string& device, bool correct) {
        std::lock_guard lk(mtx_);
        const int64_t now = NowMs();
        // Strangers must not be able to lock out those who have been here before
        const std::string pair = address + ' ' + device;
        const int64_t wait = std::max(by_address_.Wait(address, now), known_.contains(pair) ? 0 : by_device_.Wait(device, now));
        if (wait > 0) return {.wait_ms = wait};
        if (correct) {
            if (known_.size() >= 10000) known_.clear();
            known_.insert(pair);
            return {.ok = true};
        }
        by_address_.CountWrong(address, now, 5, first_wait_ms);
        by_device_.CountWrong(device, now, 20, first_wait_ms);
        return {};
    }

private:
    class Counters {
    public:
        int64_t Wait(const std::string& key, int64_t now) const {
            const auto it = entries_.find(key);
            return it != entries_.end() ? std::max<int64_t>(it->second.blocked_until - now, 0) : 0;
        }

        void CountWrong(const std::string& key, int64_t now, int allowed, int64_t first_wait_ms) {
            const auto forgotten = [now](const auto& entry) { return now - entry.second.last_ms > 3 * 60 * 60 * 1000; };
            if (entries_.size() >= 10000) std::erase_if(entries_, forgotten);
            if (const auto it = entries_.find(key); it != entries_.end() && forgotten(*it)) entries_.erase(it);
            Entry& e = entries_[key];
            e.last_ms = now;
            if (++e.wrong >= allowed) e.blocked_until = now + std::min(first_wait_ms << std::min(e.wrong - allowed, 4), 10 * first_wait_ms);
        }

    private:
        struct Entry {
            int wrong = 0;
            int64_t last_ms = 0;
            int64_t blocked_until = 0;
        };
        std::unordered_map<std::string, Entry> entries_;
    };

    std::mutex mtx_;
    Counters by_address_;
    Counters by_device_;
    std::unordered_set<std::string> known_; // address and computer that have been connected with the right password
};

PasswordGuard g_passwords;

// The two computers of a session know each other by this number, so nobody else may be able to guess it.
// Below 2^31, because some programs read it as a signed number.
uint32_t new_session_token() {
    static std::random_device random; // the system's generator
    static std::mutex mtx;
    std::lock_guard lk(mtx);
    for (;;) {
        if (const uint32_t token = random() & 0x7FFFFFFFu) return token;
    }
}

// A UDP packet of ours with this payload
template <Wire T>
std::array<uint8_t, sizeof(UdpHeader) + sizeof(T)> make_packet(uint8_t type, uint8_t flags, uint32_t token, uint32_t seq, const T& payload) {
    const UdpHeader hdr{
        .magic = kProtoMagic,
        .type = type,
        .flags = flags,
        .payload_len = sizeof(T),
        .relay_token = token,
        .seq = seq,
    };
    std::array<uint8_t, sizeof(UdpHeader) + sizeof(T)> out;
    std::memcpy(out.data(), &hdr, sizeof(hdr));
    std::memcpy(out.data() + sizeof(hdr), &payload, sizeof(T));
    return out;
}

void send_udp(sock_t s, const sockaddr_in& to, Bytes packet) {
    sendto(s, reinterpret_cast<const char*>(packet.data()), static_cast<int>(packet.size()), 0,
           reinterpret_cast<const sockaddr*>(&to), sizeof(to));
}

// Waits for the next packet; empty if there was none after all
Bytes receive_udp(sock_t s, std::span<uint8_t> buf, sockaddr_in& from) {
    socklen_t fromlen = sizeof(from);
    const auto n = recvfrom(s, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()), 0,
                            reinterpret_cast<sockaddr*>(&from), &fromlen);
    return n > 0 ? Bytes(buf.data(), static_cast<size_t>(n)) : Bytes();
}

// ---------------- STUN UDP Loop ----------------
void run_stun_server(uint16_t port) {
    sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidSock) {
        std::cerr << "[STUN] Failed to create UDP socket on port " << port << "\n";
        return;
    }
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::cerr << "[STUN] Bind failed on UDP port " << port << "\n";
        close_sock(s);
        return;
    }

    std::vector<uint8_t> buf(2048);
    while (g_running.load()) {
        sockaddr_in from{};
        const Bytes packet = receive_udp(s, buf, from);
        const auto hdr = ReadAs<UdpHeader>(packet);
        const auto req = ReadAs<StunReqPayload>(packet, sizeof(UdpHeader));
        if (!hdr || !req || hdr->magic != kProtoMagic || hdr->type != PKT_STUN_REQ) continue;

        send_udp(s, from, make_packet(PKT_STUN_RESP, FLAG_NONE, 0, hdr->seq, StunRespPayload{
            .nonce = req->nonce,
            .mapped_ipv4 = from.sin_addr.s_addr,
            .mapped_port = ntohs(from.sin_port),
            .server_port = port,
        }));
    }
    close_sock(s);
}

// ---------------- High-Speed UDP Relay Loop ----------------
struct RelayPeer {
    sockaddr_in addr{};
    int64_t last_ms = 0; // 0 = has not joined

    bool heard_within(int64_t ms, int64_t now) const { return last_ms != 0 && now - last_ms < ms; }
};

using RelayPair = std::array<RelayPeer, 2>; // by role

inline bool same_addr(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}

void run_relay_server(uint16_t port) {
    sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidSock) {
        std::cerr << "[RELAY] Failed to create UDP socket on port " << port << "\n";
        return;
    }
    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
    int rcvbuf = 8 * 1024 * 1024;
    int sndbuf = 8 * 1024 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf));
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sndbuf), sizeof(sndbuf));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::cerr << "[RELAY] Bind failed on UDP port " << port << "\n";
        close_sock(s);
        return;
    }

    std::unordered_map<uint32_t, RelayPair> sessions;
    std::vector<uint8_t> buf(65536);
    int64_t last_gc = NowMs();

    while (g_running.load()) {
        sockaddr_in from{};
        const Bytes packet = receive_udp(s, buf, from);
        const auto hdr = ReadAs<UdpHeader>(packet);
        if (!hdr || hdr->magic != kProtoMagic || hdr->relay_token == 0) continue;

        const uint32_t token = hdr->relay_token;
        const int64_t now = NowMs();
        const auto bind_req = ReadAs<RelayBindPayload>(packet, sizeof(UdpHeader));
        if (hdr->type == PKT_RELAY_BIND && bind_req) {
            const uint8_t role = bind_req->role <= 1 ? bind_req->role : 0;
            sessions[token][role] = {.addr = from, .last_ms = now};
            send_udp(s, from, make_packet(PKT_RELAY_BIND_ACK, FLAG_VIA_RELAY, token, hdr->seq,
                                          RelayBindPayload{.role = role, .magic_check = kProtoMagic}));
        } else if (const auto it = sessions.find(token); it != sessions.end()) { // only joining creates a session
            for (size_t role = 0; role < 2; ++role) {
                RelayPeer& sender = it->second[role];
                const RelayPeer& other = it->second[1 - role];
                if (sender.last_ms == 0 || !same_addr(sender.addr, from)) continue;
                sender.last_ms = now;
                if (other.heard_within(60000, now)) send_udp(s, other.addr, packet);
                break;
            }
        }

        if (now - last_gc > 30000) {
            last_gc = now;
            std::erase_if(sessions, [now](const auto& session) {
                return !session.second[0].heard_within(120000, now) && !session.second[1].heard_within(120000, now);
            });
        }
    }
    close_sock(s);
}

// ---------------- TCP Signaling ----------------
// One connected program, on a thread of its own
class SignalSession {
public:
    SignalSession(sock_t sock, const sockaddr_in& addr, uint16_t relay_port)
        : sock_(sock), conn_(std::make_shared<Connection>(sock)), peer_ip_(ip_to_str(addr)), relay_port_(relay_port) {}

    void Run() {
        const int on = 1;
        setsockopt(sock_, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
        setsockopt(sock_, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&on), sizeof(on));

        std::string received;
        char tmp[4096];
        while (g_running.load()) {
            const auto n = recv(sock_, tmp, sizeof(tmp), 0);
            if (n <= 0) break;
            received.append(tmp, static_cast<size_t>(n));

            size_t begin = 0;
            for (size_t nl; (nl = received.find('\n', begin)) != received.npos; begin = nl + 1) {
                std::string_view line = std::string_view(received).substr(begin, nl - begin);
                if (line.ends_with('\r')) line.remove_suffix(1);
                if (!line.empty()) OnLine(line);
            }
            received.erase(0, begin);
            if (received.size() > kMaxLine) break; // none of our programs sends that
        }

        SignOff();
        conn_->Close();
    }

private:
    void OnLine(std::string_view line) {
        const std::string type = json_get_str(line, "type");
        if (type == "ping") OnPing();
        else if (type == "register") OnRegister(line);
        else if (type == "update_endpoint") OnUpdateEndpoint(line);
        else if (type == "updating") OnUpdating();
        else if (type == "query_status") OnQueryStatus(line);
        else if (type == "connect_req") OnConnectRequest(line);
        else if (type == "disconnect") OnDisconnect(line);
    }

    void OnPing() {
        if (me_) me_->last_seen_ms = NowMs();
        conn_->Send("{\"type\":\"pong\",\"ts\":" + std::to_string(NowMs()) + "}\n");
    }

    void OnRegister(std::string_view line) {
        const std::string id = json_get_str(line, "device_id");
        if (id.empty()) {
            conn_->Send("{\"type\":\"registered\",\"ok\":false,\"error\":\"empty device_id\"}\n");
            return;
        }
        auto dev = std::make_shared<DeviceInfo>();
        dev->device_id = id;
        dev->token = json_get_str(line, "token");
        dev->conn = conn_;
        dev->last_seen_ms = NowMs();
        dev->lan_ips_json = json_get_raw_array(line, "lan_ips");
        dev->udp_port = json_get_int<uint16_t>(line, "udp_port");
        dev->pub_ip = json_get_str(line, "pub_ip", peer_ip_);
        dev->pub_port = json_get_int(line, "pub_port", dev->udp_port);
        dev->nat_type = json_get_str(line, "nat_type", "unknown");
        std::cout << "[SIGNAL] Registered device=" << id << " pub=" << dev->pub_ip << ":" << dev->pub_port
                  << " nat=" << dev->nat_type << "\n";

        if (me_ && me_->device_id != id) SignOff();
        {
            std::lock_guard lk(g_dev_mtx);
            g_devices[id] = dev;
            g_updating.erase(id);
        }
        me_ = std::move(dev);

        std::ostringstream oss;
        oss << "{\"type\":\"registered\",\"ok\":true,\"obs_ip\":\"" << json_escape(peer_ip_)
            << "\",\"relay_port\":" << relay_port_ << "}\n";
        conn_->Send(oss.str());
    }

    void OnUpdateEndpoint(std::string_view line) {
        if (!me_) return;
        std::lock_guard lk(g_dev_mtx);
        me_->pub_ip = json_get_str(line, "pub_ip", me_->pub_ip);
        me_->pub_port = json_get_int(line, "pub_port", me_->pub_port);
        me_->udp_port = json_get_int(line, "udp_port", me_->udp_port);
        me_->nat_type = json_get_str(line, "nat_type", me_->nat_type);
        if (std::string lans = json_get_raw_array(line, "lan_ips"); lans != "[]") me_->lan_ips_json = std::move(lans);
        me_->last_seen_ms = NowMs();
    }

    // Sent right before the device goes offline to install a new version
    void OnUpdating() {
        if (!me_) return;
        const int64_t now = NowMs();
        std::lock_guard lk(g_dev_mtx);
        std::erase_if(g_updating, [now](const auto& entry) { return now - entry.second > kUpdatingMs; });
        g_updating[me_->device_id] = now;
    }

    void OnQueryStatus(std::string_view line) {
        const std::string ids = json_get_raw_array(line, "ids");
        std::string online, updating;
        {
            std::lock_guard lk(g_dev_mtx);
            size_t pos = 0;
            for (int count = 0; count < 200; ++count) {
                const size_t b = ids.find('"', pos);
                if (b == ids.npos) break;
                const size_t e = ids.find('"', b + 1);
                if (e == ids.npos) break;
                const std::string id = ids.substr(b + 1, e - b - 1);
                pos = e + 1;
                const auto it = g_devices.find(id);
                std::string* list = is_updating_locked(id) ? &updating
                    : it != g_devices.end() && NowMs() - it->second->last_seen_ms < kOnlineMs ? &online : nullptr;
                if (list) *list += (list->empty() ? "\"" : ",\"") + json_escape(id) + "\"";
            }
        }
        conn_->Send("{\"type\":\"device_status\",\"online\":[" + online + "],\"updating\":[" + updating + "]}\n");
    }

    void OnConnectRequest(std::string_view line) {
        const std::string target_id = json_get_str(line, "target_id");
        const std::string session_id = json_get_str(line, "session_id");
        const std::string from_id = json_get_str(line, "from_id");

        const auto refuse = [&](std::string_view why) {
            std::ostringstream oss;
            oss << "{\"type\":\"connect_ack\",\"ok\":false,\"session_id\":\"" << json_escape(session_id)
                << "\",\"error\":\"" << why << "\"}\n";
            conn_->Send(oss.str());
        };

        const uint32_t relay_token = new_session_token();
        std::shared_ptr<DeviceInfo> target;
        bool target_updating = false;
        std::ostringstream ack;
        {
            std::lock_guard lk(g_dev_mtx);
            target_updating = is_updating_locked(target_id);
            if (const auto it = g_devices.find(target_id); it != g_devices.end()) {
                target = it->second;
                ack << "{\"type\":\"connect_ack\",\"ok\":true,\"session_id\":\"" << json_escape(session_id)
                    << "\",\"peer_id\":\"" << json_escape(target_id)
                    << "\",\"peer_lan_ips\":" << target->lan_ips_json
                    << ",\"peer_udp_port\":" << target->udp_port
                    << ",\"peer_pub_ip\":\"" << json_escape(target->pub_ip)
                    << "\",\"peer_pub_port\":" << target->pub_port
                    << ",\"peer_nat_type\":\"" << json_escape(target->nat_type)
                    << "\",\"relay_token\":" << relay_token
                    << ",\"relay_port\":" << relay_port_ << "}\n";
            }
        }
        if (!target) return refuse(target_updating ? "Target device updating" : "Target device offline");
        if (!target->token.empty()) {
            const auto verdict = g_passwords.Judge(peer_ip_, target_id, target->token == json_get_str(line, "token"));
            if (verdict.wait_ms > 0) { // shown to the user as it is
                return refuse("密码输错次数过多，请 " + std::to_string((verdict.wait_ms + 59999) / 60000) + " 分钟后再试");
            }
            if (!verdict.ok) return refuse("Invalid access password");
        }

        std::cout << "[SIGNAL] Match session=" << session_id << " " << from_id << " -> " << target_id << "\n";

        std::ostringstream ring;
        ring << "{\"type\":\"incoming_call\",\"session_id\":\"" << json_escape(session_id)
             << "\",\"peer_id\":\"" << json_escape(from_id)
             << "\",\"peer_lan_ips\":" << json_get_raw_array(line, "from_lan_ips")
             << ",\"peer_udp_port\":" << json_get_int<uint16_t>(line, "from_udp_port")
             << ",\"peer_pub_ip\":\"" << json_escape(json_get_str(line, "from_pub_ip", peer_ip_))
             << "\",\"peer_pub_port\":" << json_get_int<uint16_t>(line, "from_pub_port")
             << ",\"peer_nat_type\":\"" << json_escape(json_get_str(line, "from_nat_type", "unknown"))
             << "\",\"relay_token\":" << relay_token
             << ",\"relay_port\":" << relay_port_
             << ",\"fps\":" << json_get_int(line, "fps", int64_t{60})
             << ",\"bitrate_kbps\":" << json_get_int(line, "bitrate_kbps", int64_t{8000}) << "}\n";
        target->conn->Send(ring.str());
        conn_->Send(ack.str());
    }

    void OnDisconnect(std::string_view line) {
        const auto target = find_device(json_get_str(line, "target_id"));
        if (!target) return;
        std::string msg = "{\"type\":\"peer_disconnected\",\"session_id\":\"" + json_escape(json_get_str(line, "session_id")) + "\"";
        if (const std::string reason = json_get_str(line, "reason"); !reason.empty()) msg += ",\"reason\":\"" + json_escape(reason) + "\"";
        target->conn->Send(msg + "}\n");
    }

    void SignOff() {
        if (!me_) return;
        std::lock_guard lk(g_dev_mtx);
        const auto it = g_devices.find(me_->device_id);
        if (it == g_devices.end() || it->second != me_) return; // it has connected again meanwhile
        std::cout << "[SIGNAL] Disconnected device=" << me_->device_id << "\n";
        g_devices.erase(it);
    }

    const sock_t sock_; // for receiving; conn_ closes it
    const std::shared_ptr<Connection> conn_;
    const std::string peer_ip_;
    const uint16_t relay_port_;
    std::shared_ptr<DeviceInfo> me_; // once registered
};

} // namespace

int main(int argc, char** argv) {
    uint16_t signal_port = kDefaultSignalPort;
    uint16_t stun1_port  = kDefaultStunPort1;
    uint16_t stun2_port  = kDefaultStunPort2;
    uint16_t relay_port  = kDefaultRelayPort;

    for (int i = 1; i + 1 < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--signal-port") signal_port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--stun1") stun1_port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--stun2") stun2_port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--relay-port") relay_port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--first-wait-ms") g_passwords.first_wait_ms = std::stoi(argv[++i]); // for tests
    }

#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    std::signal(SIGPIPE, SIG_IGN); // or writing to a computer that has just gone ends the server for everybody
#endif

    std::thread stun1_th(run_stun_server, stun1_port);
    std::thread stun2_th(run_stun_server, stun2_port);
    std::thread relay_th(run_relay_server, relay_port);

    sock_t listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int opt = 1;
    setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(signal_port);
    if (bind(listen_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(listen_sock, 128) != 0) {
        std::cerr << "[SIGNAL] Failed to bind/listen TCP port " << signal_port << "\n";
        return 1;
    }

    std::cout << "========================================================\n"
              << " OpenRemote Server Ready (High-Performance C++ Edition)\n"
              << "  Signaling TCP : 0.0.0.0:" << signal_port << "\n"
              << "  STUN UDP #1   : 0.0.0.0:" << stun1_port << "\n"
              << "  STUN UDP #2   : 0.0.0.0:" << stun2_port << "\n"
              << "  Relay UDP     : 0.0.0.0:" << relay_port << "\n"
              << "========================================================\n" << std::flush;

    while (g_running.load()) {
        sockaddr_in cli{};
        socklen_t clilen = sizeof(cli);
        sock_t csock = accept(listen_sock, reinterpret_cast<sockaddr*>(&cli), &clilen);
        if (csock == kInvalidSock) continue;
        std::thread([csock, cli, relay_port] { SignalSession(csock, cli, relay_port).Run(); }).detach();
    }

    close_sock(listen_sock);
    stun1_th.join();
    stun2_th.join();
    relay_th.join();
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
