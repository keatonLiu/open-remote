#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <vector>

#include "protocol.h"
#include "udp_transport.h"

namespace openremote {

// Lightweight ARQ reliable ordered message multiplexer over UdpP2PTransport (PKT_SVC_DATA / PKT_SVC_ACK).
// Supports arbitrary message sizes (auto-segmented into 1140B packets), selective ACK, and fast 45ms retransmit.
class ReliableChannel {
public:
    using MessageCallback = std::function<void(uint8_t svc_id, uint8_t op, uint32_t stream_id,
                                               const uint8_t* data, size_t len)>;

    void Reset(UdpP2PTransport* transport, MessageCallback on_msg) {
        std::lock_guard<std::mutex> lk(mtx_);
        transport_ = transport;
        on_msg_ = std::move(on_msg);
        next_tx_seq_ = 1;
        next_rx_seq_ = 1;
        in_flight_.clear();
        rx_ooo_.clear();
        rx_reasm_.clear();
        rx_reasm_active_ = false;
    }

    void Clear() {
        std::lock_guard<std::mutex> lk(mtx_);
        transport_ = nullptr;
        on_msg_ = nullptr;
        in_flight_.clear();
        rx_ooo_.clear();
        rx_reasm_.clear();
        rx_reasm_active_ = false;
    }

    size_t InFlightCount() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return in_flight_.size();
    }

    // Send a reliable message of arbitrary length (automatically split into ordered segments)
    bool Send(uint8_t svc_id, uint8_t op, uint32_t stream_id, const void* data, size_t len) {
        constexpr size_t kMaxSeg = kMaxUdpPayload - sizeof(ReliableFrameHeader) - 16; // ~1172B
        const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data);

        std::lock_guard<std::mutex> lk(mtx_);
        if (!transport_) return false;

        int64_t now = NowMs();
        size_t offset = 0;
        do {
            size_t chunk = (len > offset) ? std::min(kMaxSeg, len - offset) : 0;
            bool more = (offset + chunk < len);
            uint32_t seq = next_tx_seq_++;

            ReliableFrameHeader fh{};
            fh.msg_seq = seq;
            fh.svc_id = svc_id;
            fh.op = op;
            fh.flags = more ? kSvcFlagMore : 0;
            fh.stream_id = stream_id;

            std::vector<uint8_t> pkt(sizeof(ReliableFrameHeader) + chunk);
            std::memcpy(pkt.data(), &fh, sizeof(fh));
            if (chunk > 0 && bytes) {
                std::memcpy(pkt.data() + sizeof(fh), bytes + offset, chunk);
            }

            transport_->SendAppPacket(PKT_SVC_DATA, FLAG_NONE, pkt.data(),
                                      static_cast<uint16_t>(pkt.size()), seq);

            TxEntry te;
            te.raw_pkt = std::move(pkt);
            te.last_send_ms = now;
            te.retries = 0;
            in_flight_[seq] = std::move(te);

            offset += chunk;
        } while (offset < len);

        return true;
    }

    bool SendString(uint8_t svc_id, uint8_t op, uint32_t stream_id, const std::string& s) {
        return Send(svc_id, op, stream_id, s.data(), s.size());
    }

    // Periodic tick (call every ~15-30ms from host/viewer loop) to retransmit unacked segments
    void TickRetransmit() {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!transport_ || in_flight_.empty()) return;
        int64_t now = NowMs();
        int sent = 0;
        for (auto it = in_flight_.begin(); it != in_flight_.end() && sent < 16; ++it) {
            int64_t rto = std::min<int64_t>(400, 50 + static_cast<int64_t>(it->second.retries) * 35);
            if (now - it->second.last_send_ms >= rto) {
                transport_->SendAppPacket(PKT_SVC_DATA, FLAG_RTX,
                                          it->second.raw_pkt.data(),
                                          static_cast<uint16_t>(it->second.raw_pkt.size()),
                                          it->first);
                it->second.last_send_ms = now;
                it->second.retries++;
                sent++;
            }
        }
    }

    void OnDataPacket(const uint8_t* payload, size_t len) {
        if (!payload || len < sizeof(ReliableFrameHeader)) return;
        ReliableFrameHeader fh{};
        std::memcpy(&fh, payload, sizeof(fh));
        const uint8_t* body = payload + sizeof(fh);
        size_t body_len = len - sizeof(fh);

        struct Delivered {
            uint8_t svc_id;
            uint8_t op;
            uint32_t stream_id;
            std::vector<uint8_t> data;
        };
        std::vector<Delivered> ready;
        MessageCallback cb;

        {
            std::lock_guard<std::mutex> lk(mtx_);
            cb = on_msg_;
            if (fh.msg_seq >= next_rx_seq_) {
                if (rx_ooo_.find(fh.msg_seq) == rx_ooo_.end() && rx_ooo_.size() < 256) {
                    RxSeg seg;
                    seg.svc_id = fh.svc_id;
                    seg.op = fh.op;
                    seg.flags = fh.flags;
                    seg.stream_id = fh.stream_id;
                    seg.body.assign(body, body + body_len);
                    rx_ooo_[fh.msg_seq] = std::move(seg);
                }
            }

            while (true) {
                auto it = rx_ooo_.find(next_rx_seq_);
                if (it == rx_ooo_.end()) break;
                RxSeg seg = std::move(it->second);
                rx_ooo_.erase(it);
                next_rx_seq_++;

                if (!rx_reasm_active_) {
                    rx_reasm_svc_ = seg.svc_id;
                    rx_reasm_op_ = seg.op;
                    rx_reasm_stream_ = seg.stream_id;
                    rx_reasm_.clear();
                    rx_reasm_active_ = true;
                }
                rx_reasm_.insert(rx_reasm_.end(), seg.body.begin(), seg.body.end());

                if ((seg.flags & kSvcFlagMore) == 0) {
                    Delivered d;
                    d.svc_id = rx_reasm_svc_;
                    d.op = rx_reasm_op_;
                    d.stream_id = rx_reasm_stream_;
                    d.data = std::move(rx_reasm_);
                    rx_reasm_.clear();
                    rx_reasm_active_ = false;
                    ready.push_back(std::move(d));
                }
            }

            // Send cumulative + selective ACK immediately
            if (transport_) {
                ReliableAckHeader ack{};
                ack.ack_seq = (next_rx_seq_ > 1) ? (next_rx_seq_ - 1) : 0;
                uint32_t mask = 0;
                for (uint32_t i = 0; i < 32; ++i) {
                    if (rx_ooo_.find(ack.ack_seq + 1 + i) != rx_ooo_.end()) {
                        mask |= (1u << i);
                    }
                }
                ack.sack_mask = mask;
                transport_->SendAppPacket(PKT_SVC_ACK, FLAG_NONE, &ack, sizeof(ack), ack.ack_seq);
            }
        }

        if (cb) {
            for (const auto& d : ready) {
                cb(d.svc_id, d.op, d.stream_id, d.data.data(), d.data.size());
            }
        }
    }

    void OnAckPacket(const uint8_t* payload, size_t len) {
        if (!payload || len < sizeof(ReliableAckHeader)) return;
        ReliableAckHeader ack{};
        std::memcpy(&ack, payload, sizeof(ack));

        std::lock_guard<std::mutex> lk(mtx_);
        for (auto it = in_flight_.begin(); it != in_flight_.end();) {
            if (it->first <= ack.ack_seq) {
                it = in_flight_.erase(it);
            } else {
                uint32_t diff = it->first - ack.ack_seq;
                if (diff >= 1 && diff <= 32 && ((ack.sack_mask >> (diff - 1)) & 1u)) {
                    it = in_flight_.erase(it);
                } else {
                    ++it;
                }
            }
        }
    }

private:
    struct TxEntry {
        std::vector<uint8_t> raw_pkt;
        int64_t last_send_ms = 0;
        int retries = 0;
    };
    struct RxSeg {
        uint8_t svc_id = 0;
        uint8_t op = 0;
        uint16_t flags = 0;
        uint32_t stream_id = 0;
        std::vector<uint8_t> body;
    };

    static int64_t NowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    mutable std::mutex mtx_;
    UdpP2PTransport* transport_ = nullptr;
    MessageCallback on_msg_;
    uint32_t next_tx_seq_ = 1;
    uint32_t next_rx_seq_ = 1;
    std::map<uint32_t, TxEntry> in_flight_;
    std::map<uint32_t, RxSeg> rx_ooo_;

    bool rx_reasm_active_ = false;
    uint8_t rx_reasm_svc_ = 0;
    uint8_t rx_reasm_op_ = 0;
    uint32_t rx_reasm_stream_ = 0;
    std::vector<uint8_t> rx_reasm_;
};

} // namespace openremote
