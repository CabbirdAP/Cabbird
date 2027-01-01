// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// Shared by the original notification mailer and local offline exports.
namespace skd_encoding {
inline std::string Base64(const unsigned char* data, std::size_t size) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= size) {
        const unsigned v = (static_cast<unsigned>(data[i]) << 16) | (static_cast<unsigned>(data[i + 1]) << 8) |
                           static_cast<unsigned>(data[i + 2]);
        out += kTable[(v >> 18) & 63];
        out += kTable[(v >> 12) & 63];
        out += kTable[(v >> 6) & 63];
        out += kTable[v & 63];
        i += 3;
    }
    if (i < size) {
        unsigned v = static_cast<unsigned>(data[i]) << 16;
        if (i + 1 < size) v |= static_cast<unsigned>(data[i + 1]) << 8;
        out += kTable[(v >> 18) & 63];
        out += kTable[(v >> 12) & 63];
        out += (i + 1 < size) ? kTable[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

inline std::string Base64(std::string_view text) {
    return Base64(reinterpret_cast<const unsigned char*>(text.data()), text.size());
}
} // namespace skd_encoding
