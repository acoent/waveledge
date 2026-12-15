#include "wave/lyrics/types.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace wave::lyrics {
namespace {

constexpr char kUtf8Replacement[] = "\xEF\xBF\xBD";

bool is_cont(unsigned char b) noexcept {
    return (b & 0xC0u) == 0x80u;
}

// Decodes one UTF-8 codepoint using Unicode maximal-subpart rules.
// Returns {codepoint, byte_length_consumed, valid}.
struct DecodedCodepoint {
    std::uint32_t cp{};
    std::size_t consumed{};
    bool valid{};
};

DecodedCodepoint decode_next_utf8(std::string_view text, std::size_t pos) noexcept {
    const auto b0 = static_cast<unsigned char>(text[pos]);
    const std::size_t rem = text.size() - pos;

    if (b0 <= 0x7Fu) {
        return {b0, 1, true};
    }

    if (b0 >= 0xC2u && b0 <= 0xDFu) {
        if (rem >= 2) {
            const auto b1 = static_cast<unsigned char>(text[pos + 1]);
            if (is_cont(b1)) {
                const std::uint32_t cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
                return {cp, 2, true};
            }
        }
        return {0xFFFDu, 1, false};
    }

    if (b0 >= 0xE0u && b0 <= 0xEFu) {
        if (rem >= 2) {
            const auto b1 = static_cast<unsigned char>(text[pos + 1]);
            const bool valid_b1 =
                (b0 == 0xE0u) ? (b1 >= 0xA0u && b1 <= 0xBFu) :
                (b0 == 0xEDu) ? (b1 >= 0x80u && b1 <= 0x9Fu) :
                                is_cont(b1);
            if (!valid_b1) {
                return {0xFFFDu, 1, false};
            }
            if (rem >= 3) {
                const auto b2 = static_cast<unsigned char>(text[pos + 2]);
                if (is_cont(b2)) {
                    const std::uint32_t cp =
                        ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
                    return {cp, 3, true};
                }
            }
            return {0xFFFDu, 2, false};
        }
        return {0xFFFDu, 1, false};
    }

    if (b0 >= 0xF0u && b0 <= 0xF4u) {
        if (rem >= 2) {
            const auto b1 = static_cast<unsigned char>(text[pos + 1]);
            const bool valid_b1 =
                (b0 == 0xF0u) ? (b1 >= 0x90u && b1 <= 0xBFu) :
                (b0 == 0xF4u) ? (b1 >= 0x80u && b1 <= 0x8Fu) :
                                is_cont(b1);
            if (!valid_b1) {
                return {0xFFFDu, 1, false};
            }
            if (rem >= 3) {
                const auto b2 = static_cast<unsigned char>(text[pos + 2]);
                if (!is_cont(b2)) {
                    return {0xFFFDu, 2, false};
                }
                if (rem >= 4) {
                    const auto b3 = static_cast<unsigned char>(text[pos + 3]);
                    if (is_cont(b3)) {
                        const std::uint32_t cp = ((b0 & 0x07u) << 18) |
                                                 ((b1 & 0x3Fu) << 12) |
                                                 ((b2 & 0x3Fu) << 6) |
                                                 (b3 & 0x3Fu);
                        return {cp, 4, true};
                    }
                }
                return {0xFFFDu, 3, false};
            }
            return {0xFFFDu, 2, false};
        }
        return {0xFFFDu, 1, false};
    }

    return {0xFFFDu, 1, false};
}

std::uint32_t utf16_units_for_codepoint(std::uint32_t cp) noexcept {
    return cp > 0xFFFFu ? 2u : 1u;
}

} // namespace

Timestamp saturating_add(Timestamp a, Timestamp b) noexcept {
    const auto av = a.count();
    const auto bv = b.count();
    constexpr auto kMax = std::numeric_limits<Timestamp::rep>::max();
    constexpr auto kMin = std::numeric_limits<Timestamp::rep>::min();
    if (bv > 0 && av > kMax - bv) {
        return Timestamp{kMax};
    }
    if (bv < 0 && av < kMin - bv) {
        return Timestamp{kMin};
    }
    return Timestamp{av + bv};
}

Timestamp saturating_sub(Timestamp a, Timestamp b) noexcept {
    const auto av = a.count();
    const auto bv = b.count();
    constexpr auto kMax = std::numeric_limits<Timestamp::rep>::max();
    constexpr auto kMin = std::numeric_limits<Timestamp::rep>::min();
    if (bv < 0 && av > kMax + bv) {
        return Timestamp{kMax};
    }
    if (bv > 0 && av < kMin + bv) {
        return Timestamp{kMin};
    }
    return Timestamp{av - bv};
}

std::optional<Timestamp> try_seconds_to_timestamp(double seconds) noexcept {
    if (!std::isfinite(seconds)) {
        return std::nullopt;
    }
    const double ms = std::round(seconds * 1000.0);
    // Use exact powers of two slightly inside int64_t range to avoid float->int64 UB.
    constexpr double kMaxSafe = 9.0e18;
    if (ms >= kMaxSafe) {
        return Timestamp{std::numeric_limits<Timestamp::rep>::max()};
    }
    if (ms <= -kMaxSafe) {
        return Timestamp{std::numeric_limits<Timestamp::rep>::min()};
    }
    return Timestamp{static_cast<Timestamp::rep>(ms)};
}

Timestamp seconds_to_timestamp(double seconds) noexcept {
    return try_seconds_to_timestamp(seconds).value_or(Timestamp{0});
}

bool is_valid_utf8(std::string_view text) noexcept {
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto d = decode_next_utf8(text, pos);
        if (!d.valid) {
            return false;
        }
        pos += d.consumed;
    }
    return true;
}

std::string sanitize_utf8(std::string_view text, bool* replaced) {
    if (replaced) {
        *replaced = false;
    }
    std::string out;
    out.reserve(text.size());

    std::size_t pos = 0;
    std::size_t clean_start = 0;
    while (pos < text.size()) {
        const auto d = decode_next_utf8(text, pos);
        if (!d.valid) {
            if (replaced) {
                *replaced = true;
            }
            if (pos > clean_start) {
                out.append(text.substr(clean_start, pos - clean_start));
            }
            out.append(kUtf8Replacement, sizeof(kUtf8Replacement) - 1);
            pos += d.consumed;
            clean_start = pos;
        } else {
            pos += d.consumed;
        }
    }

    if (clean_start == 0) {
        return std::string{text};
    }
    if (clean_start < text.size()) {
        out.append(text.substr(clean_start));
    }
    return out;
}

std::size_t utf8_codepoint_count(std::string_view utf8) noexcept {
    std::size_t count = 0;
    std::size_t pos = 0;
    while (pos < utf8.size()) {
        const auto d = decode_next_utf8(utf8, pos);
        pos += d.consumed;
        ++count;
    }
    return count;
}

std::size_t utf8_truncate_boundary(std::string_view utf8, std::size_t max_bytes) noexcept {
    if (utf8.size() <= max_bytes) {
        return utf8.size();
    }
    std::size_t pos = 0;
    while (pos < max_bytes) {
        const auto d = decode_next_utf8(utf8, pos);
        if (pos + d.consumed > max_bytes) {
            break;
        }
        pos += d.consumed;
    }
    return pos;
}

std::u16string utf8_to_utf16(std::string_view utf8) {
    std::u16string out;
    out.reserve(utf8.size());
    std::size_t pos = 0;
    while (pos < utf8.size()) {
        const auto d = decode_next_utf8(utf8, pos);
        pos += d.consumed;
        if (d.cp <= 0xFFFFu) {
            out.push_back(static_cast<char16_t>(d.cp));
        } else {
            const std::uint32_t v = d.cp - 0x10000u;
            out.push_back(static_cast<char16_t>(0xD800u + (v >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00u + (v & 0x3FFu)));
        }
    }
    return out;
}

std::string utf16_to_utf8(std::u16string_view utf16) {
    std::string out;
    out.reserve(utf16.size());

    auto append_cp = [&](std::uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    };

    for (std::size_t i = 0; i < utf16.size(); ++i) {
        const std::uint32_t u0 = static_cast<std::uint16_t>(utf16[i]);
        if (u0 >= 0xD800u && u0 <= 0xDBFFu) {
            if (i + 1 < utf16.size()) {
                const std::uint32_t u1 = static_cast<std::uint16_t>(utf16[i + 1]);
                if (u1 >= 0xDC00u && u1 <= 0xDFFFu) {
                    const std::uint32_t cp =
                        0x10000u + (((u0 - 0xD800u) << 10) | (u1 - 0xDC00u));
                    append_cp(cp);
                    ++i;
                    continue;
                }
            }
            append_cp(0xFFFDu);
        } else if (u0 >= 0xDC00u && u0 <= 0xDFFFu) {
            append_cp(0xFFFDu);
        } else {
            append_cp(u0);
        }
    }
    return out;
}

Utf16Range utf8_byte_range_to_utf16(
    std::string_view utf8,
    std::uint32_t byte_offset,
    std::uint32_t byte_length) noexcept {
    const std::size_t start_byte = std::min<std::size_t>(byte_offset, utf8.size());
    const std::size_t end_byte =
        start_byte + std::min<std::size_t>(byte_length, utf8.size() - start_byte);

    std::size_t pos = 0;
    std::uint32_t utf16_pos = 0;
    while (pos < start_byte) {
        const auto d = decode_next_utf8(utf8, pos);
        if (pos + d.consumed > start_byte) {
            break;
        }
        pos += d.consumed;
        utf16_pos += utf16_units_for_codepoint(d.cp);
    }

    const std::uint32_t utf16_start = utf16_pos;
    while (pos < end_byte) {
        const auto d = decode_next_utf8(utf8, pos);
        if (pos + d.consumed > end_byte) {
            break;
        }
        pos += d.consumed;
        utf16_pos += utf16_units_for_codepoint(d.cp);
    }

    return Utf16Range{utf16_start, utf16_pos - utf16_start};
}

std::vector<std::string> LyricsDocument::extract_plain_lines() const {
    if (!is_synced()) {
        return plain_lines;
    }
    std::vector<std::string> out;
    out.reserve(lines.size());
    for (const auto& line : lines) {
        out.push_back(line.text);
    }
    return out;
}

std::string LyricsDocument::to_plain_text(std::string_view newline) const {
    const auto extracted = extract_plain_lines();
    std::string out;
    std::size_t total = 0;
    for (const auto& line : extracted) {
        total += line.size() + newline.size();
    }
    out.reserve(total);
    for (std::size_t i = 0; i < extracted.size(); ++i) {
        if (i > 0) {
            out.append(newline);
        }
        out.append(extracted[i]);
    }
    return out;
}

} // namespace wave::lyrics
