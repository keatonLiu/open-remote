#pragma once

#include <string>

namespace openremote {

// A computer that nobody sits at must not stay offline because this program hangs or crashed: starts it again, and
// leaves in the log where it was stuck.
namespace self_heal {

struct Options {
    std::string command;          // UTF-8, for the shell (cmd.exe on Windows); has to wait until this process is gone
    std::string command_visible;  // the same while the window is open; empty = no difference
    int round_ms = 5000;
    int rounds = 12;              // without a Beat() until the main thread counts as hung
    int quit_rounds = 2;          // after Quitting() until the process is ended the hard way
    int min_uptime_ms = 60000;    // a program that crashes right away is not started over and over
    bool crash_quietly = false;   // tests: no crash report
};

void Start(const Options& options); // on the main thread
void Beat(bool window_visible);     // from the main thread's event loop, once a second
void Quitting();                    // the user wants it closed: nothing is started any more
[[noreturn]] void Restart(const char* why);

} // namespace self_heal
} // namespace openremote
