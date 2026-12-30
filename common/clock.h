#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <stop_token>

namespace openremote {

// Time that only ever moves forward, for measuring; it has nothing to do with the time of day
inline int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

inline uint64_t NowUs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

// Sleeps, but wakes up at once when the thread is asked to stop; false in that case
inline bool SleepUnlessStopped(const std::stop_token& stop, std::chrono::milliseconds time) {
    std::mutex mtx;
    std::condition_variable_any cv;
    std::unique_lock lk(mtx);
    cv.wait_for(lk, stop, time, [] { return false; });
    return !stop.stop_requested();
}

} // namespace openremote
