#include "host_services.h"
#include "logger.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
using SockFd = SOCKET;
constexpr SockFd kInvalidSock = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <util.h>
#else
#include <pty.h>
#endif
using SockFd = int;
constexpr SockFd kInvalidSock = -1;
#endif

namespace fs = std::filesystem;

namespace openremote {

namespace {

void CloseSock(SockFd s) {
    if (s == kInvalidSock) return;
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

#ifdef _WIN32
std::wstring Utf8ToWide(const std::string& u8) {
    if (u8.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string u8(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), u8.data(), n, nullptr, nullptr);
    return u8;
}

fs::path PathFromUtf8(const std::string& u8) {
    return fs::path(Utf8ToWide(u8));
}

std::string PathToUtf8(const fs::path& p) {
    return WideToUtf8(p.wstring());
}
#else
fs::path PathFromUtf8(const std::string& u8) {
    return fs::path(u8);
}

std::string PathToUtf8(const fs::path& p) {
    return p.string();
}
#endif

std::string DefaultHomeDir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return WideToUtf8(std::wstring(buf, n));
    return "C:\\";
#else
    const char* h = std::getenv("HOME");
    return (h && h[0]) ? std::string(h) : "/";
#endif
}

std::vector<std::string> EnumerateRoots() {
    std::vector<std::string> roots;
#ifdef _WIN32
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (mask & (1u << i)) {
            std::string d;
            d.push_back(static_cast<char>('A' + i));
            d += ":\\";
            roots.push_back(d);
        }
    }
#else
    roots.push_back("/");
    std::string home = DefaultHomeDir();
    if (!home.empty() && home != "/") roots.push_back(home);
#endif
    return roots;
}

} // namespace

// ======================= TermSession =======================

struct HostServices::TermSession {
    uint32_t id = 0;
    std::atomic<bool> running{true};
    std::thread reader;
#ifdef _WIN32
    HPCON hpc = nullptr;
    HANDLE in_write = nullptr;
    HANDLE out_read = nullptr;
    HANDLE proc_handle = nullptr;
#else
    int master_fd = -1;
    pid_t child_pid = -1;
#endif

    void Write(const uint8_t* data, size_t len) {
        if (!running.load() || !data || len == 0) return;
#ifdef _WIN32
        if (in_write) {
            DWORD written = 0;
            WriteFile(in_write, data, static_cast<DWORD>(len), &written, nullptr);
        }
#else
        if (master_fd >= 0) {
            size_t off = 0;
            while (off < len) {
                ssize_t w = ::write(master_fd, data + off, len - off);
                if (w <= 0) break;
                off += static_cast<size_t>(w);
            }
        }
#endif
    }

    void Resize(uint16_t cols, uint16_t rows) {
        if (!running.load()) return;
        cols = std::clamp<uint16_t>(cols, 20, 400);
        rows = std::clamp<uint16_t>(rows, 8, 200);
#ifdef _WIN32
        if (hpc) {
            COORD sz{static_cast<SHORT>(cols), static_cast<SHORT>(rows)};
            ResizePseudoConsole(hpc, sz);
        }
#else
        if (master_fd >= 0) {
            struct winsize ws{};
            ws.ws_col = cols;
            ws.ws_row = rows;
            ioctl(master_fd, TIOCSWINSZ, &ws);
        }
#endif
    }

    void Stop() {
        if (!running.exchange(false)) return;
#ifdef _WIN32
        if (hpc) { ClosePseudoConsole(hpc); hpc = nullptr; }
        if (in_write) { CloseHandle(in_write); in_write = nullptr; }
        if (out_read) { CloseHandle(out_read); out_read = nullptr; }
        if (proc_handle) {
            TerminateProcess(proc_handle, 0);
            CloseHandle(proc_handle);
            proc_handle = nullptr;
        }
#else
        if (master_fd >= 0) { ::close(master_fd); master_fd = -1; }
        if (child_pid > 0) {
            kill(child_pid, SIGHUP);
            int st = 0;
            waitpid(child_pid, &st, WNOHANG);
            child_pid = -1;
        }
#endif
        if (reader.joinable()) reader.join();
    }

    ~TermSession() { Stop(); }
};

// ======================= TunnelSession =======================

struct HostServices::TunnelSession {
    uint32_t id = 0;
    std::atomic<bool> running{true};
    std::atomic<SockFd> sock{kInvalidSock};
    std::thread reader;

    void SendBytes(const uint8_t* data, size_t len) {
        SockFd s = sock.load();
        if (s == kInvalidSock || !data || len == 0) return;
        size_t off = 0;
        while (off < len && running.load()) {
            int n = ::send(s, reinterpret_cast<const char*>(data + off), static_cast<int>(len - off), 0);
            if (n <= 0) break;
            off += static_cast<size_t>(n);
        }
    }

    void Stop() {
        if (!running.exchange(false)) return;
        SockFd s = sock.exchange(kInvalidSock);
        if (s != kInvalidSock) {
#ifdef _WIN32
            shutdown(s, SD_BOTH);
#else
            shutdown(s, SHUT_RDWR);
#endif
            CloseSock(s);
        }
        if (reader.joinable()) reader.join();
    }

    ~TunnelSession() { Stop(); }
};

// ======================= HostServices =======================

HostServices::HostServices() = default;

HostServices::~HostServices() {
    StopAll();
}

void HostServices::AttachChannel(ReliableChannel* channel) {
    alive_.store(true);
    channel_ = channel;
}

void HostServices::StopAll() {
    alive_.store(false);
    channel_ = nullptr;

    {
        std::map<uint32_t, std::shared_ptr<TermSession>> tmp;
        {
            std::lock_guard<std::mutex> lk(term_mtx_);
            tmp.swap(terms_);
        }
        for (auto& kv : tmp) kv.second->Stop();
    }
    {
        std::map<uint32_t, std::shared_ptr<TunnelSession>> tmp;
        {
            std::lock_guard<std::mutex> lk(tun_mtx_);
            tmp.swap(tunnels_);
        }
        for (auto& kv : tmp) kv.second->Stop();
    }
    {
        std::lock_guard<std::mutex> lk(fs_mtx_);
        uploads_.clear();
        for (auto& t : workers_) {
            if (t.joinable()) t.join();
        }
        workers_.clear();
    }
}

void HostServices::OnMessage(uint8_t svc_id, uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len) {
    if (!alive_.load() || !channel_) return;
    switch (svc_id) {
    case SVC_FS:     HandleFs(op, stream_id, data, len); break;
    case SVC_TERM:   HandleTerm(op, stream_id, data, len); break;
    case SVC_TUNNEL: HandleTunnel(op, stream_id, data, len); break;
    case SVC_LAUNCH: HandleLaunch(op, stream_id, data, len); break;
    default: break;
    }
}

// ======================= 1. File Transfer Service =======================

void HostServices::HandleFs(uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len) {
    std::string str(reinterpret_cast<const char*>(data), len);

    if (op == FS_LIST_REQ) {
        std::string req_path = str.empty() ? DefaultHomeDir() : str;
        fs::path dir = PathFromUtf8(req_path);
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) {
            dir = PathFromUtf8(DefaultHomeDir());
        }
        fs::path canon = fs::weakly_canonical(dir, ec);
        std::string cur_str = ec ? PathToUtf8(dir) : PathToUtf8(canon);

        struct Entry {
            std::string name;
            bool is_dir = false;
            uint64_t size = 0;
            int64_t mtime = 0;
        };
        std::vector<Entry> entries;
        for (auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::directory_iterator(); it.increment(ec)) {
            Entry e;
            e.name = PathToUtf8(it->path().filename());
            if (e.name.empty()) continue;
            std::error_code st_ec;
            e.is_dir = it->is_directory(st_ec);
            if (!e.is_dir) {
                e.size = static_cast<uint64_t>(it->file_size(st_ec));
                if (st_ec) e.size = 0;
            }
            auto ftime = it->last_write_time(st_ec);
            if (!st_ec) {
                auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                    ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
                e.mtime = std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count();
            }
            entries.push_back(std::move(e));
        }
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
            return a.name < b.name;
        });

        std::ostringstream oss;
        oss << "{\"path\":\"" << JsonEscape(cur_str) << "\",\"roots\":[";
        auto roots = EnumerateRoots();
        for (size_t i = 0; i < roots.size(); ++i) {
            if (i) oss << ",";
            oss << "\"" << JsonEscape(roots[i]) << "\"";
        }
        oss << "],\"items\":[";
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i) oss << ",";
            oss << "{\"n\":\"" << JsonEscape(entries[i].name)
                << "\",\"d\":" << (entries[i].is_dir ? "true" : "false")
                << ",\"s\":" << entries[i].size
                << ",\"t\":" << entries[i].mtime << "}";
        }
        oss << "]}";
        channel_->SendString(SVC_FS, FS_LIST_RESP, stream_id, oss.str());
        return;
    }

    if (op == FS_MKDIR) {
        std::error_code ec;
        bool ok = fs::create_directories(PathFromUtf8(str), ec);
        channel_->SendString(SVC_FS, ok ? FS_DONE : FS_ERROR, stream_id,
                             ok ? "ok" : (ec ? ec.message() : "mkdir failed"));
        return;
    }

    if (op == FS_DELETE) {
        std::error_code ec;
        fs::remove_all(PathFromUtf8(str), ec);
        channel_->SendString(SVC_FS, !ec ? FS_DONE : FS_ERROR, stream_id,
                             !ec ? "ok" : ec.message());
        return;
    }

    if (op == FS_RENAME) {
        size_t nl = str.find('\n');
        if (nl == std::string::npos) {
            channel_->SendString(SVC_FS, FS_ERROR, stream_id, "invalid rename args");
            return;
        }
        std::error_code ec;
        fs::rename(PathFromUtf8(str.substr(0, nl)), PathFromUtf8(str.substr(nl + 1)), ec);
        channel_->SendString(SVC_FS, !ec ? FS_DONE : FS_ERROR, stream_id,
                             !ec ? "ok" : ec.message());
        return;
    }

    if (op == FS_GET_REQ) {
        // Download file from Host -> Viewer on a background worker thread with sliding-window pacing
        std::string fpath = str;
        std::lock_guard<std::mutex> lk(fs_mtx_);
        workers_.emplace_back([this, stream_id, fpath]() {
            fs::path p = PathFromUtf8(fpath);
            std::error_code ec;
            if (!fs::exists(p, ec) || fs::is_directory(p, ec)) {
                if (channel_) channel_->SendString(SVC_FS, FS_ERROR, stream_id, "文件不存在或为目录");
                return;
            }
            uint64_t fsize = static_cast<uint64_t>(fs::file_size(p, ec));
            std::ifstream ifs(p, std::ios::binary);
            if (!ifs.is_open()) {
                if (channel_) channel_->SendString(SVC_FS, FS_ERROR, stream_id, "无法读取文件（权限不足）");
                return;
            }
            if (channel_) {
                channel_->SendString(SVC_FS, FS_GET_META, stream_id, std::to_string(fsize));
            }
            std::vector<char> buf(16384);
            while (alive_.load() && channel_ && ifs.good()) {
                while (alive_.load() && channel_ && channel_->InFlightCount() > 24) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(4));
                }
                ifs.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                std::streamsize got = ifs.gcount();
                if (got > 0 && channel_) {
                    channel_->Send(SVC_FS, FS_CHUNK, stream_id, buf.data(), static_cast<size_t>(got));
                }
            }
            if (alive_.load() && channel_) {
                channel_->SendString(SVC_FS, FS_DONE, stream_id, "ok");
            }
        });
        return;
    }

    if (op == FS_PUT_START) {
        fs::path p = PathFromUtf8(str);
        std::error_code ec;
        if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
        auto up = std::make_unique<UploadSession>();
        up->path = str;
        up->ofs.open(p, std::ios::binary | std::ios::trunc);
        if (!up->ofs.is_open()) {
            channel_->SendString(SVC_FS, FS_ERROR, stream_id, "无法创建远端文件");
            return;
        }
        std::lock_guard<std::mutex> lk(fs_mtx_);
        uploads_[stream_id] = std::move(up);
        return;
    }

    if (op == FS_CHUNK) {
        std::lock_guard<std::mutex> lk(fs_mtx_);
        auto it = uploads_.find(stream_id);
        if (it != uploads_.end() && it->second->ofs.is_open()) {
            it->second->ofs.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(len));
            it->second->bytes += len;
        }
        return;
    }

    if (op == FS_DONE) {
        std::lock_guard<std::mutex> lk(fs_mtx_);
        auto it = uploads_.find(stream_id);
        if (it != uploads_.end()) {
            it->second->ofs.flush();
            it->second->ofs.close();
            uploads_.erase(it);
            if (channel_) channel_->SendString(SVC_FS, FS_DONE, stream_id, "ok");
        }
        return;
    }
}

// ======================= 2. Interactive PTY Terminal Service =======================

void HostServices::HandleTerm(uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len) {
    if (op == TERM_OPEN) {
        uint16_t cols = 100, rows = 30;
        if (len >= 4) {
            std::memcpy(&cols, data, 2);
            std::memcpy(&rows, data + 2, 2);
        }
        cols = std::clamp<uint16_t>(cols, 20, 300);
        rows = std::clamp<uint16_t>(rows, 8, 120);

        auto sess = std::make_shared<TermSession>();
        sess->id = stream_id;
        bool ok = false;

#ifdef _WIN32
        HANDLE pipe_in_r = nullptr, pipe_in_w = nullptr;
        HANDLE pipe_out_r = nullptr, pipe_out_w = nullptr;
        if (CreatePipe(&pipe_in_r, &pipe_in_w, nullptr, 0) &&
            CreatePipe(&pipe_out_r, &pipe_out_w, nullptr, 0)) {
            COORD sz{static_cast<SHORT>(cols), static_cast<SHORT>(rows)};
            HPCON hpc = nullptr;
            if (SUCCEEDED(CreatePseudoConsole(sz, pipe_in_r, pipe_out_w, 0, &hpc)) && hpc) {
                CloseHandle(pipe_in_r); pipe_in_r = nullptr;
                CloseHandle(pipe_out_w); pipe_out_w = nullptr;

                SIZE_T attr_sz = 0;
                InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_sz);
                std::vector<uint8_t> attr_buf(attr_sz);
                auto* attr_list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
                if (InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_sz) &&
                    UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                              hpc, sizeof(hpc), nullptr, nullptr)) {
                    STARTUPINFOEXW si{};
                    si.StartupInfo.cb = sizeof(STARTUPINFOEXW);
                    si.lpAttributeList = attr_list;
                    PROCESS_INFORMATION pi{};
                    std::wstring cmd = L"powershell.exe -NoLogo";
                    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                        EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                        &si.StartupInfo, &pi)) {
                        std::wstring fallback = L"cmd.exe";
                        CreateProcessW(nullptr, fallback.data(), nullptr, nullptr, FALSE,
                                       EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                       &si.StartupInfo, &pi);
                    }
                    if (pi.hProcess) {
                        CloseHandle(pi.hThread);
                        sess->hpc = hpc;
                        sess->in_write = pipe_in_w;
                        sess->out_read = pipe_out_r;
                        sess->proc_handle = pi.hProcess;
                        ok = true;
                        sess->reader = std::thread([this, sess]() {
                            char buf[4096];
                            DWORD got = 0;
                            while (alive_.load() && sess->running.load() && sess->out_read &&
                                   ReadFile(sess->out_read, buf, sizeof(buf), &got, nullptr) && got > 0) {
                                if (channel_) {
                                    channel_->Send(SVC_TERM, TERM_DATA, sess->id, buf, got);
                                }
                            }
                            if (alive_.load() && channel_) {
                                channel_->SendString(SVC_TERM, TERM_CLOSE, sess->id, "");
                            }
                        });
                    }
                }
                DeleteProcThreadAttributeList(attr_list);
                if (!ok) {
                    ClosePseudoConsole(hpc);
                    CloseHandle(pipe_in_w);
                    CloseHandle(pipe_out_r);
                }
            } else {
                if (pipe_in_r) CloseHandle(pipe_in_r);
                if (pipe_in_w) CloseHandle(pipe_in_w);
                if (pipe_out_r) CloseHandle(pipe_out_r);
                if (pipe_out_w) CloseHandle(pipe_out_w);
            }
        }
#else
        struct winsize ws{};
        ws.ws_col = cols;
        ws.ws_row = rows;
        int mfd = -1;
        pid_t pid = forkpty(&mfd, nullptr, nullptr, &ws);
        if (pid == 0) {
            setenv("TERM", "xterm-256color", 1);
            setenv("LANG", "en_US.UTF-8", 1);
            const char* home = getenv("HOME");
            if (home && home[0]) chdir(home);
            const char* shell = getenv("SHELL");
            if (!shell || !shell[0]) shell = "/bin/zsh";
            execlp(shell, shell, "-l", nullptr);
            execlp("/bin/sh", "/bin/sh", nullptr);
            _exit(127);
        } else if (pid > 0 && mfd >= 0) {
            sess->master_fd = mfd;
            sess->child_pid = pid;
            ok = true;
            sess->reader = std::thread([this, sess]() {
                char buf[4096];
                while (alive_.load() && sess->running.load() && sess->master_fd >= 0) {
                    ssize_t n = ::read(sess->master_fd, buf, sizeof(buf));
                    if (n <= 0) break;
                    if (channel_) {
                        channel_->Send(SVC_TERM, TERM_DATA, sess->id, buf, static_cast<size_t>(n));
                    }
                }
                if (alive_.load() && channel_) {
                    channel_->SendString(SVC_TERM, TERM_CLOSE, sess->id, "");
                }
            });
        }
#endif

        if (ok) {
            Logf("HostSvc", "Opened remote PTY terminal id=%u (%ux%u)", stream_id, cols, rows);
            std::lock_guard<std::mutex> lk(term_mtx_);
            if (auto it = terms_.find(stream_id); it != terms_.end()) {
                it->second->Stop();
            }
            terms_[stream_id] = sess;
        } else {
            channel_->SendString(SVC_TERM, TERM_DATA, stream_id, "\r\n[OpenRemote] Failed to launch remote shell.\r\n");
            channel_->SendString(SVC_TERM, TERM_CLOSE, stream_id, "");
        }
        return;
    }

    if (op == TERM_DATA) {
        std::shared_ptr<TermSession> sess;
        {
            std::lock_guard<std::mutex> lk(term_mtx_);
            auto it = terms_.find(stream_id);
            if (it != terms_.end()) sess = it->second;
        }
        if (sess) sess->Write(data, len);
        return;
    }

    if (op == TERM_RESIZE && len >= 4) {
        uint16_t cols = 100, rows = 30;
        std::memcpy(&cols, data, 2);
        std::memcpy(&rows, data + 2, 2);
        std::shared_ptr<TermSession> sess;
        {
            std::lock_guard<std::mutex> lk(term_mtx_);
            auto it = terms_.find(stream_id);
            if (it != terms_.end()) sess = it->second;
        }
        if (sess) sess->Resize(cols, rows);
        return;
    }

    if (op == TERM_CLOSE) {
        std::shared_ptr<TermSession> sess;
        {
            std::lock_guard<std::mutex> lk(term_mtx_);
            auto it = terms_.find(stream_id);
            if (it != terms_.end()) {
                sess = it->second;
                terms_.erase(it);
            }
        }
        if (sess) sess->Stop();
        return;
    }
}

// ======================= 3. TCP Port Mapping Service =======================

void HostServices::HandleTunnel(uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len) {
    if (op == TUN_OPEN) {
        std::string target(reinterpret_cast<const char*>(data), len);
        size_t colon = target.rfind(':');
        if (colon == std::string::npos) {
            channel_->SendString(SVC_TUNNEL, TUN_OPEN_ACK, stream_id, "0:invalid target");
            return;
        }
        std::string host = target.substr(0, colon);
        std::string port = target.substr(colon + 1);
        if (host.empty()) host = "127.0.0.1";

        auto sess = std::make_shared<TunnelSession>();
        sess->id = stream_id;
        {
            std::lock_guard<std::mutex> lk(tun_mtx_);
            tunnels_[stream_id] = sess;
        }

        sess->reader = std::thread([this, sess, host, port]() {
            struct addrinfo hints{};
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            struct addrinfo* res = nullptr;
            if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
                if (alive_.load() && channel_) {
                    channel_->SendString(SVC_TUNNEL, TUN_OPEN_ACK, sess->id, "0:dns failed");
                }
                return;
            }
            SockFd s = kInvalidSock;
            for (auto* p = res; p; p = p->ai_next) {
                s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
                if (s == kInvalidSock) continue;
                if (::connect(s, p->ai_addr, static_cast<int>(p->ai_addrlen)) == 0) break;
                CloseSock(s);
                s = kInvalidSock;
            }
            freeaddrinfo(res);

            if (s == kInvalidSock) {
                if (alive_.load() && channel_) {
                    channel_->SendString(SVC_TUNNEL, TUN_OPEN_ACK, sess->id, "0:connect refused");
                }
                return;
            }

            sess->sock.store(s);
            if (alive_.load() && channel_) {
                channel_->SendString(SVC_TUNNEL, TUN_OPEN_ACK, sess->id, "1");
            }

            char buf[8192];
            while (alive_.load() && sess->running.load()) {
                while (alive_.load() && channel_ && channel_->InFlightCount() > 28) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(3));
                }
                int n = ::recv(s, buf, sizeof(buf), 0);
                if (n <= 0) break;
                if (channel_) {
                    channel_->Send(SVC_TUNNEL, TUN_DATA, sess->id, buf, static_cast<size_t>(n));
                }
            }
            SockFd prev = sess->sock.exchange(kInvalidSock);
            if (prev != kInvalidSock) CloseSock(prev);
            if (alive_.load() && channel_) {
                channel_->SendString(SVC_TUNNEL, TUN_CLOSE, sess->id, "");
            }
        });
        return;
    }

    if (op == TUN_DATA) {
        std::shared_ptr<TunnelSession> sess;
        {
            std::lock_guard<std::mutex> lk(tun_mtx_);
            auto it = tunnels_.find(stream_id);
            if (it != tunnels_.end()) sess = it->second;
        }
        if (sess) sess->SendBytes(data, len);
        return;
    }

    if (op == TUN_CLOSE) {
        std::shared_ptr<TunnelSession> sess;
        {
            std::lock_guard<std::mutex> lk(tun_mtx_);
            auto it = tunnels_.find(stream_id);
            if (it != tunnels_.end()) {
                sess = it->second;
                tunnels_.erase(it);
            }
        }
        if (sess) sess->Stop();
        return;
    }
}

// ======================= 4. Quick Launch Service =======================

void HostServices::HandleLaunch(uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len) {
    if (op != LAUNCH_RUN) return;
    std::string body(reinterpret_cast<const char*>(data), len);
    std::string target = body;
    std::string args;
    size_t nl = body.find('\n');
    if (nl != std::string::npos) {
        target = body.substr(0, nl);
        args = body.substr(nl + 1);
    }
    if (target.empty()) {
        channel_->SendString(SVC_LAUNCH, LAUNCH_ACK, stream_id, "0:empty target");
        return;
    }

    Logf("HostSvc", "QuickLaunch target=\"%s\" args=\"%s\"", target.c_str(), args.c_str());
    bool ok = false;
#ifdef _WIN32
    std::wstring wt = Utf8ToWide(target);
    std::wstring wa = Utf8ToWide(args);
    HINSTANCE res = ShellExecuteW(nullptr, L"open", wt.c_str(),
                                  wa.empty() ? nullptr : wa.c_str(), nullptr, SW_SHOWNORMAL);
    ok = reinterpret_cast<uintptr_t>(res) > 32;
#elif defined(__APPLE__)
    pid_t pid = fork();
    if (pid == 0) {
        bool is_path_or_url = (!target.empty() && target[0] == '/') ||
                              target.find("://") != std::string::npos;
        if (is_path_or_url) {
            execlp("/usr/bin/open", "open", target.c_str(), nullptr);
        } else {
            execlp("/usr/bin/open", "open", "-a", target.c_str(), nullptr);
        }
        _exit(127);
    }
    ok = (pid > 0);
#endif
    channel_->SendString(SVC_LAUNCH, LAUNCH_ACK, stream_id, ok ? "1:已启动" : "0:启动失败");
}

} // namespace openremote
