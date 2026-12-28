#include "logger.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <mutex>

namespace openremote {

namespace {

std::mutex& LogMutex() {
    static std::mutex m;
    return m;
}

FILE*& LogFile() {
    static FILE* f = nullptr;
    return f;
}

std::string& LogPathStore() {
    static std::string p;
    return p;
}

std::string ResolveLogPath(const std::string& profile) {
    namespace fs = std::filesystem;
    fs::path dir;
#ifdef _WIN32
    const char* local_app = std::getenv("LOCALAPPDATA");
    if (local_app && local_app[0]) {
        dir = fs::path(local_app) / "OpenRemote";
    } else {
        dir = fs::temp_directory_path() / "OpenRemote";
    }
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    if (home && home[0]) {
        dir = fs::path(home) / "Library" / "Logs" / "OpenRemote";
    } else {
        dir = fs::path("/tmp") / "OpenRemote";
    }
#else
    const char* home = std::getenv("HOME");
    if (home && home[0]) {
        dir = fs::path(home) / ".local" / "share" / "OpenRemote";
    } else {
        dir = fs::path("/tmp") / "OpenRemote";
    }
#endif
    std::error_code ec;
    fs::create_directories(dir, ec);

    std::string fname = (profile.empty() || profile == "default")
        ? "openremote.log"
        : ("openremote-" + profile + ".log");
    return (dir / fname).string();
}

void EnsureOpenLocked() {
    if (LogFile()) return;
    if (LogPathStore().empty()) {
        LogPathStore() = ResolveLogPath("default");
    }
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(LogPathStore(), ec) && fs::file_size(LogPathStore(), ec) > 2 * 1024 * 1024) {
        std::string bak = LogPathStore() + ".1";
        fs::remove(bak, ec);
        fs::rename(LogPathStore(), bak, ec);
    }
    LogFile() = std::fopen(LogPathStore().c_str(), "a");
}

} // namespace

void InitLogger(const std::string& profile) {
    std::lock_guard<std::mutex> lk(LogMutex());
    if (LogFile()) {
        std::fclose(LogFile());
        LogFile() = nullptr;
    }
    LogPathStore() = ResolveLogPath(profile);
    EnsureOpenLocked();
    if (LogFile()) {
        auto now = std::chrono::system_clock::now();
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tm_val{};
#ifdef _WIN32
        localtime_s(&tm_val, &tt);
#else
        localtime_r(&tt, &tm_val);
#endif
        std::fprintf(LogFile(), "\n=== OpenRemote Session Start %04d-%02d-%02d %02d:%02d:%02d (profile=%s) ===\n",
                     tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
                     tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec, profile.c_str());
        std::fflush(LogFile());
    }
}

std::string GetLogFilePath() {
    std::lock_guard<std::mutex> lk(LogMutex());
    if (LogPathStore().empty()) {
        LogPathStore() = ResolveLogPath("default");
    }
    return LogPathStore();
}

void Logf(const char* tag, const char* fmt, ...) {
    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_val{};
#ifdef _WIN32
    localtime_s(&tm_val, &tt);
#else
    localtime_r(&tt, &tm_val);
#endif

    char body[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(body, sizeof(body), fmt, args);
    va_end(args);

    char line[1200];
    std::snprintf(line, sizeof(line), "[%02d:%02d:%02d.%03d] [%s] %s\n",
                  tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec, static_cast<int>(ms.count()),
                  tag ? tag : "INFO", body);

    std::lock_guard<std::mutex> lk(LogMutex());
    EnsureOpenLocked();
    if (LogFile()) {
        std::fputs(line, LogFile());
        std::fflush(LogFile());
    }
    std::fputs(line, stderr);
    std::fflush(stderr);
}

} // namespace openremote
