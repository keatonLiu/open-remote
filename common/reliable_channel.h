#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

#include "bytes.h"
#include "clock.h"
#include "protocol.h"
#include "udp_transport.h"

namespace openremote {

// Lightweight ARQ reliable ordered message multiplexer over UdpP2PTransport (PKT_SVC_DATA / PKT_SVC_ACK).
// Supports arbitrary message sizes (auto-segmented into 1140B packets), selective ACK, and fast 45ms retransmit.
class ReliableChannel {
public:
    using MessageCallback = std::function<void(uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data)>;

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
    bool Send(uint8_t svc_id, uint8_t op, uint32_t stream_id, Bytes data) {
        constexpr size_t kMaxSeg = kMaxUdpPayload - sizeof(ReliableFrameHeader) - 16; // ~1172B

        std::lock_guard<std::mutex> lk(mtx_);
        if (!transport_) return false;

        const int64_t now = NowMs();
        do { // once even without data: some messages are just that
            const Bytes chunk = data.first(std::min(kMaxSeg, data.size()));
            data = data.subspan(chunk.size());
            const ReliableFrameHeader fh{
                .msg_seq = next_tx_seq_++,
                .svc_id = svc_id,
                .op = op,
                .flags = static_cast<uint16_t>(data.empty() ? 0 : kSvcFlagMore),
                .stream_id = stream_id,
            };

            std::vector<uint8_t> pkt;
            pkt.reserve(sizeof(fh) + chunk.size());
            Append(pkt, fh);
            Append(pkt, chunk);
            transport_->SendAppPacket(PKT_SVC_DATA, FLAG_NONE, pkt, fh.msg_seq);
            in_flight_.insert_or_assign(uint32_t{fh.msg_seq}, TxEntry{.raw_pkt = std::move(pkt), .last_send_ms = now});
        } while (!data.empty());

        return true;
    }

    bool SendString(uint8_t svc_id, uint8_t op, uint32_t stream_id, std::string_view text) {
        return Send(svc_id, op, stream_id, BytesOf(text));
    }

    // Periodic tick (call every ~15-30ms from host/viewer loop) to retransmit unacked segments
    void TickRetransmit() {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!transport_ || in_flight_.empty()) return;
        int64_t now = NowMs();
        int sent = 0;
        for (auto& [seq, entry] : in_flight_) {
            const int64_t rto = std::min<int64_t>(400, 50 + static_cast<int64_t>(entry.retries) * 35);
            if (now - entry.last_send_ms < rto) continue;
            transport_->SendAppPacket(PKT_SVC_DATA, FLAG_RTX, entry.raw_pkt, seq);
            entry.last_send_ms = now;
            entry.retries++;
            if (++sent == 16) break;
        }
    }

    void OnDataPacket(Bytes payload) {
        const auto fh = ReadAs<ReliableFrameHeader>(payload);
        if (!fh) return;
        const Bytes body = payload.subspan(sizeof(*fh));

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
            // The segment everything else waits for is always taken, however many of the later ones are kept already:
            // without it none of them could ever be delivered
            const uint32_t seq = fh->msg_seq;
            if (seq == next_rx_seq_ || (seq > next_rx_seq_ && rx_ooo_.size() < kMaxOutOfOrder)) {
                rx_ooo_.try_emplace(seq, RxSeg{
                    .svc_id = fh->svc_id,
                    .op = fh->op,
                    .flags = fh->flags,
                    .stream_id = fh->stream_id,
                    .body = {body.begin(), body.end()},
                });
            }

            for (auto node = rx_ooo_.extract(next_rx_seq_); node; node = rx_ooo_.extract(next_rx_seq_)) {
                const RxSeg& seg = node.mapped();
                next_rx_seq_++;

                if (!std::exchange(rx_reasm_active_, true)) {
                    rx_reasm_svc_ = seg.svc_id;
                    rx_reasm_op_ = seg.op;
                    rx_reasm_stream_ = seg.stream_id;
                }
                Append(rx_reasm_, seg.body);

                if ((seg.flags & kSvcFlagMore) == 0) {
                    ready.push_back({rx_reasm_svc_, rx_reasm_op_, rx_reasm_stream_, std::exchange(rx_reasm_, {})});
                    rx_reasm_active_ = false;
                }
            }

            // Send cumulative + selective ACK immediately
            if (transport_) {
                ReliableAckHeader ack{.ack_seq = next_rx_seq_ - 1};
                for (uint32_t i = 0; i < 32; ++i) {
                    if (rx_ooo_.contains(next_rx_seq_ + i)) ack.sack_mask |= 1u << i;
                }
                transport_->SendAppPacket(PKT_SVC_ACK, FLAG_NONE, BytesOf(ack), ack.ack_seq);
            }
        }

        if (cb) {
            for (const auto& d : ready) cb(d.svc_id, d.op, d.stream_id, d.data);
        }
    }

    void OnAckPacket(Bytes payload) {
        const auto ack = ReadAs<ReliableAckHeader>(payload);
        if (!ack) return;

        std::lock_guard<std::mutex> lk(mtx_);
        std::erase_if(in_flight_, [&ack](const auto& entry) {
            const uint32_t seq = entry.first;
            if (seq <= ack->ack_seq) return true;
            const uint32_t ahead = seq - ack->ack_seq - 1;
            return ahead < 32 && ((ack->sack_mask >> ahead) & 1u) != 0;
        });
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

    static constexpr size_t kMaxOutOfOrder = 256;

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
