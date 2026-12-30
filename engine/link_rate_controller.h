#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <mutex>

namespace openremote {

// Decides how much video the link can take right now.
// The viewer acknowledges every complete frame, so the host sees how long each one really took. When frames
// take clearly longer than their size explains, a queue is building up somewhere: lower the rate at once and,
// if too much is still on the way, skip frames (the next one is fresher anyway). While frames arrive on time
// and the rate is actually being used, raise it step by step up to the user's setting.
class LinkRateController {
public:
    static constexpr uint32_t kMinKbps = 1500;

    void Reset(uint32_t max_kbps, bool relay) {
        std::lock_guard<std::mutex> lk(mtx_);
        max_kbps_ = std::max(kMinKbps, max_kbps);
        start_cap_kbps_ = relay ? 10000.0 : 1e9; // feel out a relay instead of flooding it
        rate_kbps_ = std::min<double>(max_kbps_, start_cap_kbps_);
        sent_.clear();
        acked_.clear();
        in_flight_ = 0;
        has_acks_ = false;
        base_ms_ = next_base_ms_ = kNoBase;
        base_since_ms_ = last_down_ms_ = last_up_ms_ = last_ack_ms_ = last_sent_ms_ = 0;
        late_ = 0;
    }

    void SetMax(uint32_t max_kbps) {
        std::lock_guard<std::mutex> lk(mtx_);
        const uint32_t m = std::max(kMinKbps, max_kbps);
        if (!has_acks_) rate_kbps_ = std::min<double>(m, start_cap_kbps_);
        rate_kbps_ = std::min<double>(rate_kbps_, m); // a higher setting is reached step by step
        max_kbps_ = m;
    }

    void OnFrameSent(uint32_t id, size_t bytes, int64_t now_ms) {
        std::lock_guard<std::mutex> lk(mtx_);
        sent_.push_back({id, bytes, now_ms});
        in_flight_ += bytes;
        last_sent_ms_ = now_ms;
        while (sent_.size() > 240) PopFront();
    }

    void OnFrameAck(uint32_t id, int64_t now_ms) {
        std::lock_guard<std::mutex> lk(mtx_);
        while (!sent_.empty() && sent_.front().id < id) PopFront(); // lost or superseded
        if (sent_.empty() || sent_.front().id != id) return;
        const Sent f = sent_.front();
        PopFront();
        has_acks_ = true;
        last_ack_ms_ = now_ms;

        acked_.push_back({now_ms, f.bytes});
        while (!acked_.empty() && now_ms - acked_.front().at_ms > kWindowMs) acked_.pop_front();

        const double took = static_cast<double>(now_ms - f.at_ms);
        // Smallest delay of the last 5-10 s = the empty link
        if (now_ms - base_since_ms_ > 5000) {
            base_ms_ = next_base_ms_;
            next_base_ms_ = kNoBase;
            base_since_ms_ = now_ms;
        }
        next_base_ms_ = std::min(next_base_ms_, took);
        base_ms_ = std::min(base_ms_, took);

        // bits / kbps = ms: the frame's own transmission time. Everything beyond that is waiting in a queue.
        const double fair = static_cast<double>(f.bytes) * 8.0 / rate_kbps_;
        const double extra = took - base_ms_ - fair;
        if (extra > 40.0) {
            if (++late_ >= 2 && now_ms - last_down_ms_ > 300) {
                const double seen = AckedKbps();
                rate_kbps_ = std::max<double>(kMinKbps, std::min(rate_kbps_, std::max(rate_kbps_ * 0.7, seen * 0.85)));
                last_down_ms_ = now_ms;
                late_ = 0;
            }
        } else {
            late_ = 0;
            if (extra < 15.0 && now_ms - last_down_ms_ > 800 && now_ms - last_up_ms_ > 150 &&
                AckedKbps() > rate_kbps_ * 0.25) {
                rate_kbps_ = std::min<double>(max_kbps_, rate_kbps_ * 1.08);
                last_up_ms_ = now_ms;
            }
        }
    }

    // True while so much is on its way that another frame would only wait in a queue
    bool ShouldHold(int64_t now_ms) const {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!has_acks_ || sent_.empty()) return false; // older viewers do not acknowledge
        if (now_ms - std::max(last_ack_ms_, last_sent_ms_) > 250) return false; // ACKs may be lost: keep going
        // Many small frames fit the byte limit below, yet each one adds to the delay if the viewer cannot keep up
        if (sent_.size() >= 4 + static_cast<size_t>(std::min(base_ms_, 200.0) / 16.0)) return true;
        const double limit = std::max(60000.0, rate_kbps_ / 8.0 * (std::min(base_ms_, 200.0) + 80.0));
        return static_cast<double>(in_flight_) > limit;
    }

    uint32_t RateKbps() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return static_cast<uint32_t>(rate_kbps_);
    }

    // The link carries all that was asked for, and that is enough for full-size motion: no reason to blur anything
    bool Ample() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return max_kbps_ >= 15000 && rate_kbps_ >= max_kbps_ * 0.9;
    }

private:
    static constexpr double kNoBase = 1e9;
    static constexpr int64_t kWindowMs = 500;
    struct Sent { uint32_t id; size_t bytes; int64_t at_ms; };
    struct Acked { int64_t at_ms; size_t bytes; };

    void PopFront() {
        in_flight_ -= std::min(in_flight_, sent_.front().bytes);
        sent_.pop_front();
    }
    double AckedKbps() const {
        size_t sum = 0;
        for (const auto& a : acked_) sum += a.bytes;
        return static_cast<double>(sum) * 8.0 / static_cast<double>(kWindowMs);
    }

    mutable std::mutex mtx_;
    std::deque<Sent> sent_;
    std::deque<Acked> acked_;
    size_t in_flight_ = 0;
    uint32_t max_kbps_ = 8000;
    double rate_kbps_ = 8000;
    double start_cap_kbps_ = 1e9;
    bool has_acks_ = false;
    double base_ms_ = kNoBase, next_base_ms_ = kNoBase;
    int64_t base_since_ms_ = 0, last_down_ms_ = 0, last_up_ms_ = 0, last_ack_ms_ = 0, last_sent_ms_ = 0;
    int late_ = 0;
};

} // namespace openremote
