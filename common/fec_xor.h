#pragma once

#include <cstdint>
#include <vector>
#include <algorithm>
#include <span>

#include "bytes.h"

namespace openremote {

// Lightweight block-level XOR FEC (single-loss instant recovery per group).
// For each group of up to G fragments, produces 1 parity packet containing:
//   [uint16_t xor_length] + [xor_data bytes padded to max_len]
// If any 1 data fragment in the group is lost, it is reconstructed immediately
// without waiting 1 RTT for NACK retransmission.
struct FecParityPacket {
    uint16_t group_start_idx = 0;
    uint16_t group_count     = 0;
    uint16_t max_frag_len    = 0;
    uint16_t xor_len         = 0;
    std::vector<uint8_t> parity_data;
};

inline FecParityPacket BuildXorFecParity(std::span<const Bytes> frags, uint16_t group_start_idx) {
    FecParityPacket out;
    out.group_start_idx = group_start_idx;
    out.group_count = static_cast<uint16_t>(frags.size());
    for (const Bytes frag : frags) {
        out.xor_len ^= static_cast<uint16_t>(frag.size());
        out.max_frag_len = std::max(out.max_frag_len, static_cast<uint16_t>(frag.size()));
    }
    out.parity_data.assign(out.max_frag_len, 0);
    for (const Bytes frag : frags) {
        for (size_t b = 0; b < frag.size(); ++b) out.parity_data[b] ^= frag[b];
    }
    return out;
}

inline bool TryRecoverMissingFrag(
    const FecParityPacket& parity,
    const std::vector<std::vector<uint8_t>>& received_frags,
    const std::vector<bool>& received_mask,
    uint16_t& recovered_idx,
    std::vector<uint8_t>& recovered_data)
{
    int missing_pos = -1;
    for (uint16_t offset = 0; offset < parity.group_count; ++offset) {
        uint16_t idx = parity.group_start_idx + offset;
        if (idx >= received_mask.size()) return false;
        if (!received_mask[idx]) {
            if (missing_pos != -1) {
                return false; // More than 1 missing in this group -> rely on NACK
            }
            missing_pos = idx;
        }
    }
    if (missing_pos == -1) return false; // Already complete

    uint16_t rec_len = parity.xor_len;
    std::vector<uint8_t> buf = parity.parity_data;
    for (uint16_t offset = 0; offset < parity.group_count; ++offset) {
        uint16_t idx = parity.group_start_idx + offset;
        if (idx == missing_pos) continue;
        const auto& f = received_frags[idx];
        rec_len ^= static_cast<uint16_t>(f.size());
        if (f.size() > buf.size()) buf.resize(f.size(), 0);
        for (size_t b = 0; b < f.size(); ++b) {
            buf[b] ^= f[b];
        }
    }

    if (rec_len > buf.size() || rec_len == 0) return false;
    buf.resize(rec_len);
    recovered_idx = static_cast<uint16_t>(missing_pos);
    recovered_data = std::move(buf);
    return true;
}

} // namespace openremote
