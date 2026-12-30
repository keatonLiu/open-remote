// Cross-platform high-performance Signaling (TCP) + STUN (UDP x2) + Relay (UDP) Server
// Compiles cleanly on both Windows (MSVC) and Linux (g++ -O3 -std=c++17 -pthread).

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
using sock_t = SOCKET;
constexpr sock_t kInvalidSock = INVALID_SOCKET;
inline void close_sock(sock_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
constexpr sock_t kInvalidSock = -1;
inline void close_sock(sock_t s) { close(s); }
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "protocol.h"

using namespace openremote;

namespace {

std::atomic<bool> g_running{true};

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string ip_to_str(const sockaddr_in& addr) {
    char buf[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf));
    return buf;
}

// Minimal safe JSON helpers for line-delimited signaling messages
std::string json_escape(const std::string& s) {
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

std::string json_get_str(const std::string& json, const std::string& key) {
    std::string pat = "\"" + key + "\":\"";
    auto pos = json.find(pat);
    if (pos == std::string::npos) return "";
    pos += pat.size();
    std::string val;
    while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            ++pos;
        }
        val += json[pos++];
    }
    return val;
}

int64_t json_get_int(const std::string& json, const std::string& key, int64_t def_val = 0) {
    std::string pat = "\"" + key + "\":";
    auto pos = json.find(pat);
    if (pos == std::string::npos) return def_val;
    pos += pat.size();
    while (pos < json.size() && json[pos] == ' ') ++pos;
    try {
        return std::stoll(json.substr(pos));
    } catch (...) {
        return def_val;
    }
}

std::string json_get_raw_array(const std::string& json, const std::string& key) {
    std::string pat = "\"" + key + "\":[";
    auto pos = json.find(pat);
    if (pos == std::string::npos) return "[]";
    pos += pat.size() - 1;
    auto end = json.find(']', pos);
    if (end == std::string::npos) return "[]";
    return json.substr(pos, end - pos + 1);
}

void send_all(sock_t s, const std::string& line) {
    size_t total = 0;
    while (total < line.size()) {
        int n = send(s, line.data() + total, static_cast<int>(line.size() - total), 0);
        if (n <= 0) break;
        total += static_cast<size_t>(n);
    }
}

struct DeviceInfo {
    std::string device_id;
    std::string token;
    sock_t sock = kInvalidSock;
    std::string obs_ip;
    std::string lan_ips_json = "[]";
    uint16_t udp_port = 0;
    std::string pub_ip;
    uint16_t pub_port = 0;
    std::string nat_type = "unknown";
    int64_t last_seen_ms = 0;
    std::mutex send_mtx;
};

std::mutex g_dev_mtx;
std::unordered_map<std::string, std::shared_ptr<DeviceInfo>> g_devices;
std::unordered_map<std::string, int64_t> g_updating; // gone for an update since; under g_dev_mtx
constexpr int64_t kUpdatingMs = 5 * 60 * 1000;
std::atomic<uint32_t> g_next_token{100001};

void send_line(const std::shared_ptr<DeviceInfo>& dev, const std::string& line) {
    if (!dev) return;
    std::lock_guard<std::mutex> lk(dev->send_mtx);
    send_all(dev->sock, line);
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
        socklen_t fromlen = sizeof(from);
        int n = recvfrom(s, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()), 0,
                         reinterpret_cast<sockaddr*>(&from), &fromlen);
        if (n < static_cast<int>(sizeof(UdpHeader) + sizeof(StunReqPayload))) continue;

        const auto* hdr = reinterpret_cast<const UdpHeader*>(buf.data());
        if (hdr->magic != kProtoMagic || hdr->type != PKT_STUN_REQ) continue;

        const auto* req = reinterpret_cast<const StunReqPayload*>(buf.data() + sizeof(UdpHeader));
        uint8_t resp_buf[sizeof(UdpHeader) + sizeof(StunRespPayload)]{};
        auto* rhdr = reinterpret_cast<UdpHeader*>(resp_buf);
        auto* rpay = reinterpret_cast<StunRespPayload*>(resp_buf + sizeof(UdpHeader));

        rhdr->magic = kProtoMagic;
        rhdr->type = PKT_STUN_RESP;
        rhdr->flags = FLAG_NONE;
        rhdr->payload_len = sizeof(StunRespPayload);
        rhdr->relay_token = 0;
        rhdr->seq = hdr->seq;

        rpay->nonce = req->nonce;
        rpay->mapped_ipv4 = from.sin_addr.s_addr;
        rpay->mapped_port = ntohs(from.sin_port);
        rpay->server_port = port;

        sendto(s, reinterpret_cast<const char*>(resp_buf), sizeof(resp_buf), 0,
               reinterpret_cast<const sockaddr*>(&from), fromlen);
    }
    close_sock(s);
}

// ---------------- High-Speed UDP Relay Loop ----------------
struct RelayPeer {
    sockaddr_in addr{};
    bool bound = false;
    int64_t last_ms = 0;
};

struct RelayPair {
    RelayPeer peers[2];
};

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
    int64_t last_gc = now_ms();

    while (g_running.load()) {
        sockaddr_in from{};
        socklen_t fromlen = sizeof(from);
        int n = recvfrom(s, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()), 0,
                         reinterpret_cast<sockaddr*>(&from), &fromlen);
        if (n < static_cast<int>(sizeof(UdpHeader))) continue;

        const auto* hdr = reinterpret_cast<const UdpHeader*>(buf.data());
        if (hdr->magic != kProtoMagic || hdr->relay_token == 0) continue;

        int64_t tnow = now_ms();
        auto& pair = sessions[hdr->relay_token];

        if (hdr->type == PKT_RELAY_BIND && n >= static_cast<int>(sizeof(UdpHeader) + sizeof(RelayBindPayload))) {
            const auto* bind_pay = reinterpret_cast<const RelayBindPayload*>(buf.data() + sizeof(UdpHeader));
            uint8_t role = bind_pay->role <= 1 ? bind_pay->role : 0;
            pair.peers[role].addr = from;
            pair.peers[role].bound = true;
            pair.peers[role].last_ms = tnow;

            uint8_t ack[sizeof(UdpHeader) + sizeof(RelayBindPayload)]{};
            auto* ah = reinterpret_cast<UdpHeader*>(ack);
            auto* ap = reinterpret_cast<RelayBindPayload*>(ack + sizeof(UdpHeader));
            ah->magic = kProtoMagic;
            ah->type = PKT_RELAY_BIND_ACK;
            ah->flags = FLAG_VIA_RELAY;
            ah->payload_len = sizeof(RelayBindPayload);
            ah->relay_token = hdr->relay_token;
            ah->seq = hdr->seq;
            ap->role = role;
            ap->magic_check = kProtoMagic;
            sendto(s, reinterpret_cast<const char*>(ack), sizeof(ack), 0,
                   reinterpret_cast<const sockaddr*>(&from), fromlen);
        } else {
            int sender_role = -1;
            if (pair.peers[0].bound && same_addr(pair.peers[0].addr, from)) sender_role = 0;
            else if (pair.peers[1].bound && same_addr(pair.peers[1].addr, from)) sender_role = 1;

            if (sender_role >= 0) {
                pair.peers[sender_role].last_ms = tnow;
                int other = 1 - sender_role;
                if (pair.peers[other].bound && (tnow - pair.peers[other].last_ms < 60000)) {
                    sendto(s, reinterpret_cast<const char*>(buf.data()), n, 0,
                           reinterpret_cast<const sockaddr*>(&pair.peers[other].addr), sizeof(sockaddr_in));
                }
            }
        }

        if (tnow - last_gc > 30000) {
            last_gc = tnow;
            for (auto it = sessions.begin(); it != sessions.end();) {
                bool alive0 = it->second.peers[0].bound && (tnow - it->second.peers[0].last_ms < 120000);
                bool alive1 = it->second.peers[1].bound && (tnow - it->second.peers[1].last_ms < 120000);
                if (!alive0 && !alive1) it = sessions.erase(it);
                else ++it;
            }
        }
    }
    close_sock(s);
}

// ---------------- TCP Signaling Session Handler ----------------
void handle_signal_client(sock_t csock, sockaddr_in peer_addr, uint16_t relay_port) {
    int nodelay = 1;
    setsockopt(csock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

    std::string peer_ip = ip_to_str(peer_addr);
    std::string my_device_id;
    std::shared_ptr<DeviceInfo> my_dev;

    std::string recv_buf;
    char tmp[4096];

    while (g_running.load()) {
        int n = recv(csock, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        recv_buf.append(tmp, static_cast<size_t>(n));

        size_t nl;
        while ((nl = recv_buf.find('\n')) != std::string::npos) {
            std::string line = recv_buf.substr(0, nl);
            recv_buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;

            std::string mtype = json_get_str(line, "type");
            if (mtype == "ping") {
                if (my_dev) my_dev->last_seen_ms = now_ms();
                std::string pong = "{\"type\":\"pong\",\"ts\":" + std::to_string(now_ms()) + "}\n";
                if (my_dev) send_line(my_dev, pong);
                else send_all(csock, pong);
            } else if (mtype == "register") {
                std::string dev_id = json_get_str(line, "device_id");
                if (dev_id.empty()) {
                    send_all(csock, "{\"type\":\"registered\",\"ok\":false,\"error\":\"empty device_id\"}\n");
                    continue;
                }
                auto dev = std::make_shared<DeviceInfo>();
                dev->device_id = dev_id;
                dev->token = json_get_str(line, "token");
                dev->sock = csock;
                dev->obs_ip = peer_ip;
                dev->lan_ips_json = json_get_raw_array(line, "lan_ips");
                dev->udp_port = static_cast<uint16_t>(json_get_int(line, "udp_port", 0));
                dev->pub_ip = json_get_str(line, "pub_ip");
                if (dev->pub_ip.empty()) dev->pub_ip = peer_ip;
                dev->pub_port = static_cast<uint16_t>(json_get_int(line, "pub_port", dev->udp_port));
                dev->nat_type = json_get_str(line, "nat_type");
                if (dev->nat_type.empty()) dev->nat_type = "unknown";
                dev->last_seen_ms = now_ms();

                {
                    std::lock_guard<std::mutex> lk(g_dev_mtx);
                    g_devices[dev_id] = dev;
                    g_updating.erase(dev_id);
                }
                my_device_id = dev_id;
                my_dev = dev;

                std::cout << "[SIGNAL] Registered device=" << dev_id
                          << " pub=" << dev->pub_ip << ":" << dev->pub_port
                          << " nat=" << dev->nat_type << "\n";

                std::ostringstream oss;
                oss << "{\"type\":\"registered\",\"ok\":true,\"obs_ip\":\"" << json_escape(peer_ip)
                    << "\",\"relay_port\":" << relay_port << "}\n";
                send_line(dev, oss.str());
            } else if (mtype == "update_endpoint") {
                if (my_dev) {
                    std::lock_guard<std::mutex> lk(g_dev_mtx);
                    std::string pub_ip = json_get_str(line, "pub_ip");
                    if (!pub_ip.empty()) my_dev->pub_ip = pub_ip;
                    my_dev->pub_port = static_cast<uint16_t>(json_get_int(line, "pub_port", my_dev->pub_port));
                    my_dev->udp_port = static_cast<uint16_t>(json_get_int(line, "udp_port", my_dev->udp_port));
                    std::string nt = json_get_str(line, "nat_type");
                    if (!nt.empty()) my_dev->nat_type = nt;
                    std::string lans = json_get_raw_array(line, "lan_ips");
                    if (lans != "[]") my_dev->lan_ips_json = lans;
                    my_dev->last_seen_ms = now_ms();
                }
            } else if (mtype == "updating") {
                // Sent right before the device goes offline to install a new version
                if (my_dev) {
                    std::lock_guard<std::mutex> lk(g_dev_mtx);
                    for (auto it = g_updating.begin(); it != g_updating.end();) {
                        if (now_ms() - it->second > kUpdatingMs) it = g_updating.erase(it);
                        else ++it;
                    }
                    g_updating[my_device_id] = now_ms();
                }
            } else if (mtype == "query_status") {
                const std::string ids = json_get_raw_array(line, "ids");
                std::string online, updating;
                {
                    std::lock_guard<std::mutex> lk(g_dev_mtx);
                    size_t pos = 0;
                    for (int count = 0; count < 200; ++count) {
                        const size_t b = ids.find('"', pos);
                        if (b == std::string::npos) break;
                        const size_t e = ids.find('"', b + 1);
                        if (e == std::string::npos) break;
                        const std::string id = ids.substr(b + 1, e - b - 1);
                        pos = e + 1;
                        auto up = g_updating.find(id);
                        auto it = g_devices.find(id);
                        std::string* list = nullptr;
                        if (up != g_updating.end() && now_ms() - up->second < kUpdatingMs) list = &updating;
                        // Clients ping every 10 s; a computer that lost its network never says goodbye
                        else if (it != g_devices.end() && now_ms() - it->second->last_seen_ms < 35000) list = &online;
                        if (list) *list += (list->empty() ? "\"" : ",\"") + json_escape(id) + "\"";
                    }
                }
                const std::string reply = "{\"type\":\"device_status\",\"online\":[" + online + "],\"updating\":[" + updating + "]}\n";
                if (my_dev) send_line(my_dev, reply);
                else send_all(csock, reply);
            } else if (mtype == "connect_req") {
                std::string target_id = json_get_str(line, "target_id");
                std::string req_token = json_get_str(line, "token");
                std::string session_id = json_get_str(line, "session_id");
                std::string from_id = json_get_str(line, "from_id");

                std::shared_ptr<DeviceInfo> target;
                bool target_updating = false;
                {
                    std::lock_guard<std::mutex> lk(g_dev_mtx);
                    auto it = g_devices.find(target_id);
                    if (it != g_devices.end()) target = it->second;
                    auto up = g_updating.find(target_id);
                    target_updating = up != g_updating.end() && now_ms() - up->second < kUpdatingMs;
                }

                auto reply_err = [&](const std::string& msg) {
                    std::ostringstream oss;
                    oss << "{\"type\":\"connect_ack\",\"ok\":false,\"session_id\":\""
                        << json_escape(session_id) << "\",\"error\":\"" << json_escape(msg) << "\"}\n";
                    if (my_dev) send_line(my_dev, oss.str());
                    else send_all(csock, oss.str());
                };

                if (!target) {
                    reply_err(target_updating ? "Target device updating" : "Target device offline");
                    continue;
                }
                if (!target->token.empty() && target->token != req_token) {
                    reply_err("Invalid access password");
                    continue;
                }

                uint32_t relay_token = g_next_token.fetch_add(1);
                std::string from_pub_ip = json_get_str(line, "from_pub_ip");
                if (from_pub_ip.empty()) from_pub_ip = peer_ip;
                uint16_t from_pub_port = static_cast<uint16_t>(json_get_int(line, "from_pub_port", 0));
                uint16_t from_udp_port = static_cast<uint16_t>(json_get_int(line, "from_udp_port", 0));
                std::string from_lan_ips = json_get_raw_array(line, "from_lan_ips");
                std::string from_nat = json_get_str(line, "from_nat_type");
                if (from_nat.empty()) from_nat = "unknown";
                int64_t fps = json_get_int(line, "fps", 60);
                int64_t bitrate = json_get_int(line, "bitrate_kbps", 8000);

                std::cout << "[SIGNAL] Match session=" << session_id << " " << from_id
                          << " -> " << target_id << " relay_token=" << relay_token << "\n";

                // Notify Host
                {
                    std::ostringstream oss;
                    oss << "{\"type\":\"incoming_call\",\"session_id\":\"" << json_escape(session_id)
                        << "\",\"peer_id\":\"" << json_escape(from_id)
                        << "\",\"peer_lan_ips\":" << from_lan_ips
                        << ",\"peer_udp_port\":" << from_udp_port
                        << ",\"peer_pub_ip\":\"" << json_escape(from_pub_ip)
                        << "\",\"peer_pub_port\":" << from_pub_port
                        << ",\"peer_nat_type\":\"" << json_escape(from_nat)
                        << "\",\"relay_token\":" << relay_token
                        << ",\"relay_port\":" << relay_port
                        << ",\"fps\":" << fps
                        << ",\"bitrate_kbps\":" << bitrate << "}\n";
                    send_line(target, oss.str());
                }

                // Ack Viewer
                {
                    std::ostringstream oss;
                    oss << "{\"type\":\"connect_ack\",\"ok\":true,\"session_id\":\"" << json_escape(session_id)
                        << "\",\"peer_id\":\"" << json_escape(target_id)
                        << "\",\"peer_lan_ips\":" << target->lan_ips_json
                        << ",\"peer_udp_port\":" << target->udp_port
                        << ",\"peer_pub_ip\":\"" << json_escape(target->pub_ip)
                        << "\",\"peer_pub_port\":" << target->pub_port
                        << ",\"peer_nat_type\":\"" << json_escape(target->nat_type)
                        << "\",\"relay_token\":" << relay_token
                        << ",\"relay_port\":" << relay_port << "}\n";
                    if (my_dev) send_line(my_dev, oss.str());
                    else send_all(csock, oss.str());
                }
            } else if (mtype == "disconnect") {
                std::string target_id = json_get_str(line, "target_id");
                std::string session_id = json_get_str(line, "session_id");
                std::string reason = json_get_str(line, "reason");
                std::shared_ptr<DeviceInfo> target;
                {
                    std::lock_guard<std::mutex> lk(g_dev_mtx);
                    auto it = g_devices.find(target_id);
                    if (it != g_devices.end()) target = it->second;
                }
                if (target) {
                    std::ostringstream oss;
                    oss << "{\"type\":\"peer_disconnected\",\"session_id\":\"" << json_escape(session_id) << "\"";
                    if (!reason.empty()) {
                        oss << ",\"reason\":\"" << json_escape(reason) << "\"";
                    }
                    oss << "}\n";
                    send_line(target, oss.str());
                }
            }
        }
    }

    if (!my_device_id.empty()) {
        std::lock_guard<std::mutex> lk(g_dev_mtx);
        auto it = g_devices.find(my_device_id);
        if (it != g_devices.end() && it->second == my_dev) {
            g_devices.erase(it);
            std::cout << "[SIGNAL] Disconnected device=" << my_device_id << "\n";
        }
    }
    close_sock(csock);
}

} // namespace

int main(int argc, char** argv) {
    uint16_t signal_port = kDefaultSignalPort;
    uint16_t stun1_port  = kDefaultStunPort1;
    uint16_t stun2_port  = kDefaultStunPort2;
    uint16_t relay_port  = kDefaultRelayPort;

    for (int i = 1; i + 1 < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--signal-port") signal_port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--stun1") stun1_port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--stun2") stun2_port = static_cast<uint16_t>(std::stoi(argv[++i]));
        else if (arg == "--relay-port") relay_port = static_cast<uint16_t>(std::stoi(argv[++i]));
    }

#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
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
        std::thread(handle_signal_client, csock, cli, relay_port).detach();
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
