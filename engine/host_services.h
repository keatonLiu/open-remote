#pragma once

#include <atomic>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "reliable_channel.h"

namespace openremote {

// Cross-platform host-side remote utility engine:
//  1. SVC_FS     : Directory listing, mkdir/delete/rename, chunked file upload & download
//  2. SVC_TERM   : Interactive PTY shell (Windows ConPTY PowerShell/CMD, macOS forkpty zsh)
//  3. SVC_TUNNEL : Multiplexed TCP port forwarding (connects to target host:port on host side)
//  4. SVC_LAUNCH : Quick-launch remote applications / paths / URLs
class HostServices {
public:
    HostServices();
    ~HostServices();

    void AttachChannel(ReliableChannel* channel);
    void StopAll();

    void OnMessage(uint8_t svc_id, uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len);

private:
    void HandleFs(uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len);
    void HandleTerm(uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len);
    void HandleTunnel(uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len);
    void HandleLaunch(uint8_t op, uint32_t stream_id, const uint8_t* data, size_t len);

    struct TermSession;
    struct TunnelSession;
    struct UploadSession {
        std::ofstream ofs;
        std::string path;
        uint64_t bytes = 0;
    };

    ReliableChannel* channel_ = nullptr;
    std::atomic<bool> alive_{true};

    std::mutex fs_mtx_;
    std::map<uint32_t, std::unique_ptr<UploadSession>> uploads_;
    std::vector<std::thread> workers_;

    std::mutex term_mtx_;
    std::map<uint32_t, std::shared_ptr<TermSession>> terms_;

    std::mutex tun_mtx_;
    std::map<uint32_t, std::shared_ptr<TunnelSession>> tunnels_;
};

} // namespace openremote
