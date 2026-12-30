#pragma once

#include <algorithm>
#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "bytes.h"
#include "protocol.h"
#include "reliable_channel.h"

namespace openremote {

// The clipboard text of one session, in both directions. It goes piece by piece over the reliable channel, so its
// length does not matter and it does not get in the way of the picture or a file transfer.
class ClipboardSync {
public:
    static constexpr size_t kMaxText = 4 * 1024 * 1024;

    void Reset() {
        std::lock_guard lk(mtx_);
        tx_.clear();
        sent_ = 0;
        too_long_ = false;
        rx_.clear();
        rx_total_ = 0;
        peer_sends_pieces_ = false;
    }

    // Takes the place of a text that is still being sent. False if it is too long; the other side is told then.
    bool Offer(std::string text) {
        std::lock_guard lk(mtx_);
        too_long_ = text.size() > kMaxText;
        tx_ = too_long_ ? std::string() : std::move(text);
        sent_ = 0;
        return !too_long_;
    }

    // To be called regularly: sends the next piece if the line has room for it
    void SendPiece(ReliableChannel& channel) {
        std::lock_guard lk(mtx_);
        if ((tx_.empty() && !too_long_) || channel.InFlightCount() > 48) return; // more than file transfers leave free
        if (std::exchange(too_long_, false)) {
            channel.Send(SVC_CLIPBOARD, CLIP_TOO_LONG, 0, {});
            return;
        }
        const Bytes left = BytesOf(tx_).subspan(sent_);
        const Bytes piece = left.first(std::min(kPiece, left.size()));
        if (!channel.Send(SVC_CLIPBOARD, sent_ == 0 ? CLIP_BEGIN : CLIP_MORE, static_cast<uint32_t>(tx_.size()), piece)) return;
        sent_ += piece.size();
        if (sent_ == tx_.size()) tx_ = {};
    }

    // A received piece; returns the whole text with its last one
    std::optional<std::string> OnPiece(uint8_t op, uint32_t total, Bytes piece) {
        std::lock_guard lk(mtx_);
        peer_sends_pieces_ = true;
        if (op == CLIP_BEGIN) {
            rx_.clear();
            rx_total_ = total <= kMaxText ? total : 0;
        }
        if ((op != CLIP_BEGIN && op != CLIP_MORE) || rx_total_ == 0 || total != rx_total_) return std::nullopt;
        if (piece.size() > rx_total_ - rx_.size()) {
            rx_total_ = 0; // damaged; wait for the next text
            return std::nullopt;
        }
        rx_ += TextOf(piece);
        if (rx_.size() < rx_total_) return std::nullopt;
        rx_total_ = 0;
        return std::exchange(rx_, {});
    }

    // Short texts come as a PKT_CLIPBOARD too, for versions that know nothing else. Whoever gets the pieces ignores it.
    bool PeerSendsPieces() const { return peer_sends_pieces_; }

private:
    static constexpr size_t kPiece = 8 * 1100;

    std::mutex mtx_;
    std::string tx_;
    size_t sent_ = 0;
    bool too_long_ = false;
    std::string rx_;
    size_t rx_total_ = 0;
    std::atomic<bool> peer_sends_pieces_{false};
};

} // namespace openremote
