// The program is started again after a hang or a crash, and only then
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include "logger.h"
#include "self_heal.h"

using namespace openremote;
namespace fs = std::filesystem;

namespace {

int Child(const std::string& mode, const std::string& mark) {
    self_heal::Options o;
#ifdef _WIN32
    o.command = "echo hidden>\"" + mark + "\"";
    o.command_visible = "echo open>\"" + mark + "\"";
#else
    o.command = "echo hidden > '" + mark + "'";
    o.command_visible = "echo open > '" + mark + "'";
#endif
    o.round_ms = 100;
    o.rounds = 5;
    o.min_uptime_ms = mode == "early" ? 60000 : 0;
    o.crash_quietly = true;
    self_heal::Start(o);
    for (int i = 0; i < 15; ++i) { // works for a while, longer than it takes to call it hung
        self_heal::Beat(mode == "open");
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
    }
    if (mode == "hang" || mode == "open") std::this_thread::sleep_for(std::chrono::seconds(20));
    if (mode == "crash" || mode == "early") { volatile int* p = nullptr; *p = 1; }
    if (mode == "restart") self_heal::Restart("test");
    self_heal::Quitting();
    if (mode == "slowquit") std::this_thread::sleep_for(std::chrono::seconds(20));
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3) {
        InitLogger("healtest");
        return Child(argv[1], argv[2]);
    }
    const struct { const char* mode; const char* expect; const char* what; } cases[] = {
        {"hang", "hidden", "hung in the background: started again in the background"},
        {"open", "open", "hung with its window open: started again with the window"},
        {"crash", "hidden", "crashed: started again"},
        {"early", "", "crashed right after the start: not started over and over"},
        {"restart", "hidden", "asked to: started again"},
        {"quit", "", "closed: stays closed"},
        {"slowquit", "", "closed but stuck: ended, stays closed"},
    };
    bool all = true;
    { // only what this run writes counts
        InitLogger("healtest");
        std::ofstream(GetLogFilePath(), std::ios::trunc);
    }
    for (const auto& c : cases) {
        const std::string mark = (fs::temp_directory_path() / (std::string("or_heal_") + c.mode)).string();
        std::error_code ec;
        fs::remove(mark, ec);
        std::string cmd = std::string("\"") + argv[0] + "\" " + c.mode + " \"" + mark + "\"";
#ifdef _WIN32
        cmd = "\"" + cmd + "\"";
#endif
        const auto t0 = std::chrono::steady_clock::now();
        std::fflush(stdout);
        (void)!std::system(cmd.c_str());
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::string got;
        for (int i = 0; i < (*c.expect ? 30 : 6) && got.empty(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            std::ifstream(mark) >> got;
        }
        fs::remove(mark, ec);
        const bool ok = got == c.expect && s < 8;
        all = all && ok;
        std::printf("%s %s (%.1f s)\n", ok ? "ok  " : "FAIL", c.what, s);
    }
    std::ifstream log(GetLogFilePath());
    const std::string text((std::istreambuf_iterator<char>(log)), {});
    log.close();
    bool told = true;
    auto expect = [&](const char* what, bool ok) {
        told = told && ok;
        std::printf("%s the log %s\n", ok ? "ok  " : "FAIL", what);
    };
    expect("tells of the hang", text.find("main thread does not respond") != std::string::npos);
    expect("tells of the crash", text.find("Crashed") != std::string::npos);
#ifndef _WIN32
    // Names of functions may be gone after optimizing, the program's own name in the frames is not
    const auto frames_after = [&text](const char* title) {
        const size_t at = text.find(title);
        if (at == std::string::npos) return false;
        const size_t own = text.find("self_heal_test", at);
        return own != std::string::npos && own - at < 4000;
    };
    expect("shows where the main thread was", frames_after("The main thread is here"));
    expect("shows where it crashed", frames_after("Crashed, signal"));
#endif
    return all && told ? 0 : 1;
}
