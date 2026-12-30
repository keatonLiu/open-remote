#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace openremote {

using Bytes = std::span<const uint8_t>;

// What can be copied to and from the network as it is. Ranges are left out because a span or string_view is
// trivially copyable too, but what counts is what it points to.
template <class T>
concept Wire = std::is_trivially_copyable_v<T> && !std::is_pointer_v<T> && !std::ranges::range<T>;

// The T at this place in received data, or nothing if the data ends before. A copy: its alignment does not matter.
template <Wire T>
std::optional<T> ReadAs(Bytes data, size_t offset = 0) {
    if (offset > data.size() || data.size() - offset < sizeof(T)) return std::nullopt;
    T value;
    std::memcpy(&value, data.data() + offset, sizeof(T));
    return value;
}

template <Wire T>
Bytes BytesOf(const T& value) {
    return {reinterpret_cast<const uint8_t*>(&value), sizeof(T)};
}

inline Bytes BytesOf(std::string_view text) {
    return {reinterpret_cast<const uint8_t*>(text.data()), text.size()};
}

inline std::string_view TextOf(Bytes data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

inline void Append(std::vector<uint8_t>& out, Bytes data) { out.insert(out.end(), data.begin(), data.end()); }

template <Wire T>
void Append(std::vector<uint8_t>& out, const T& value) { Append(out, BytesOf(value)); }

// Fills a text field of a packet; what does not fit is cut off, and it always ends with a zero
template <size_t N>
void CopyText(char (&out)[N], std::string_view text) {
    const size_t n = std::min(text.size(), N - 1);
    std::memcpy(out, text.data(), n);
    std::memset(out + n, 0, N - n);
}

} // namespace openremote
