#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wave::lyrics {

/// Millisecond-precision timestamp relative to media start.
using Timestamp = std::chrono::milliseconds;

/// Synchronization granularity represented by a parsed lyrics document.
enum class SyncKind {
    empty,
    plain,
    line_synced,
    word_synced
};

/// Key-value tag preserved from LRC metadata headers.
struct MetadataTag {
    std::string key;   // Normalized lowercase ASCII key
    std::string value; // Validated UTF-8 value
};

/// Metadata extracted from LRC header/footer tags.
struct LyricsMetadata {
    std::string title;     // [ti:...]
    std::string artist;    // [ar:...]
    std::string album;     // [al:...]
    std::string author;    // [au:...]
    std::string lyricist;  // [lr:...]
    std::string creator;   // [by:...]
    std::string length;    // [length:...] raw value
    std::string tool;      // [re:...] or [tool:...]
    std::string version;   // [ve:...]
    std::string language;  // [la:...] or [lang:...]
    std::optional<Timestamp> parsed_length;
    std::optional<Timestamp> tag_offset; // [offset:+/-ms], positive advances lyrics earlier
    std::vector<MetadataTag> extra_tags;
};

/// Single word/syllable timing span referencing a UTF-8 byte range in its owning LyricLine::text.
struct LyricWord {
    Timestamp start{};
    std::optional<Timestamp> explicit_end;
    std::uint32_t text_offset{};
    std::uint32_t text_length{};

    [[nodiscard]] std::string_view slice(std::string_view line_text) const noexcept {
        if (text_offset > line_text.size()) {
            return {};
        }
        const std::size_t available = line_text.size() - text_offset;
        const std::size_t count = text_length < available ? text_length : available;
        return line_text.substr(text_offset, count);
    }
};

/// Timestamped lyric cue, optionally carrying word-level timing spans.
struct LyricLine {
    Timestamp start{};
    std::optional<Timestamp> explicit_end;
    std::string text;
    std::vector<LyricWord> words;
    std::uint32_t source_line{}; // 1-based source line number (0 if synthetic)

    [[nodiscard]] bool is_instrumental() const noexcept { return text.empty(); }
    [[nodiscard]] bool has_words() const noexcept { return !words.empty(); }

    [[nodiscard]] std::string_view word_text(std::size_t index) const noexcept {
        if (index >= words.size()) {
            return {};
        }
        return words[index].slice(text);
    }
};

enum class InstrumentalKind {
    intro,
    explicit_break,
    outro
};

/// Represents an instrumental segment (intro gap or explicit blank timestamped cue).
struct InstrumentalInterval {
    Timestamp start{};
    std::optional<Timestamp> end;
    InstrumentalKind kind{InstrumentalKind::explicit_break};
    std::optional<std::size_t> line_index;
};

enum class DiagnosticSeverity {
    info,
    warning,
    error
};

enum class DiagnosticCode {
    utf8_bom_stripped,
    invalid_utf8_replaced,
    malformed_timestamp,
    malformed_word_timestamp,
    unsorted_timestamp,
    duplicate_timestamp,
    out_of_order_word_timestamp,
    duplicate_word_timestamp,
    word_timestamps_on_multi_timestamp_line,
    partial_word_timestamps,
    invalid_offset_tag,
    duplicate_offset_tag,
    untimestamped_line_ignored,
    unknown_metadata_tag,
    input_truncated_size_limit,
    line_limit_reached,
    line_too_long_truncated,
    word_limit_reached,
    timestamp_limit_exceeded
};

struct ParseDiagnostic {
    DiagnosticSeverity severity{DiagnosticSeverity::warning};
    DiagnosticCode code{DiagnosticCode::malformed_timestamp};
    std::size_t line_number{}; // 1-based, 0 for document-level diagnostics
    std::size_t column{};      // 1-based byte column, 0 if N/A
    std::string message;
};

/// Resource bounds protecting parser memory and runtime on pathological input.
struct ParseLimits {
    std::size_t max_input_bytes = 2u * 1024u * 1024u; // 2 MiB
    std::size_t max_lines = 10'000u;
    std::size_t max_line_bytes = 16u * 1024u; // 16 KiB
    std::size_t max_timestamps_per_line = 64u;
    std::size_t max_words_per_line = 512u;
    std::size_t max_total_words = 100'000u;
    std::size_t max_extra_tags = 128u;
    std::size_t max_diagnostics = 256u;
    Timestamp max_timestamp = std::chrono::hours{24};
    Timestamp max_abs_offset = std::chrono::hours{24};
};

struct ParseOptions {
    ParseLimits limits{};
    Timestamp intro_instrumental_threshold = Timestamp{5000};
    bool trim_line_whitespace = true;
    bool detect_intro_instrumental = true;
    bool record_info_diagnostics = false;
};

/// Canonical parsed lyrics representation.
struct LyricsDocument {
    SyncKind kind{SyncKind::empty};
    LyricsMetadata metadata;
    std::vector<LyricLine> lines;
    std::vector<std::string> plain_lines;
    std::vector<InstrumentalInterval> instrumental_intervals;
    bool had_utf8_bom{};
    bool had_invalid_utf8{};

    [[nodiscard]] bool empty() const noexcept {
        return kind == SyncKind::empty;
    }
    [[nodiscard]] bool is_synced() const noexcept {
        return kind == SyncKind::line_synced || kind == SyncKind::word_synced;
    }
    [[nodiscard]] bool has_word_timing() const noexcept {
        return kind == SyncKind::word_synced;
    }
    [[nodiscard]] Timestamp tag_offset() const noexcept {
        return metadata.tag_offset.value_or(Timestamp{0});
    }

    [[nodiscard]] std::vector<std::string> extract_plain_lines() const;
    [[nodiscard]] std::string to_plain_text(std::string_view newline = "\n") const;
};

struct ParseResult {
    LyricsDocument document;
    std::vector<ParseDiagnostic> diagnostics;
    std::size_t suppressed_diagnostics{};
    bool truncated{};

    [[nodiscard]] bool has_errors() const noexcept {
        for (const auto& diag : diagnostics) {
            if (diag.severity == DiagnosticSeverity::error) {
                return true;
            }
        }
        return false;
    }
};

struct Utf16Range {
    std::uint32_t offset{};
    std::uint32_t length{};
};

/// Overflow-safe timestamp arithmetic.
[[nodiscard]] Timestamp saturating_add(Timestamp a, Timestamp b) noexcept;
[[nodiscard]] Timestamp saturating_sub(Timestamp a, Timestamp b) noexcept;
[[nodiscard]] std::optional<Timestamp> try_seconds_to_timestamp(double seconds) noexcept;
[[nodiscard]] Timestamp seconds_to_timestamp(double seconds) noexcept;

/// UTF-8 validation, sanitization (U+FFFD replacement), and UTF-16 conversion helpers.
[[nodiscard]] bool is_valid_utf8(std::string_view text) noexcept;
[[nodiscard]] std::string sanitize_utf8(std::string_view text, bool* replaced = nullptr);
[[nodiscard]] std::size_t utf8_codepoint_count(std::string_view utf8) noexcept;
[[nodiscard]] std::size_t utf8_truncate_boundary(std::string_view utf8, std::size_t max_bytes) noexcept;
[[nodiscard]] std::u16string utf8_to_utf16(std::string_view utf8);
[[nodiscard]] std::string utf16_to_utf8(std::u16string_view utf16);
[[nodiscard]] Utf16Range utf8_byte_range_to_utf16(
    std::string_view utf8,
    std::uint32_t byte_offset,
    std::uint32_t byte_length) noexcept;

} // namespace wave::lyrics
