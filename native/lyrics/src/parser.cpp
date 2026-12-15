#include "wave/lyrics/parser.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <utility>

namespace wave::lyrics {
namespace {

constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

bool is_ascii_space(char c) noexcept {
    return c == ' ' || c == '\t';
}

bool is_ascii_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

bool is_ascii_alpha(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

char to_ascii_lower(char c) noexcept {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

std::string_view trim_ascii(std::string_view sv) noexcept {
    while (!sv.empty() && is_ascii_space(sv.front())) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && is_ascii_space(sv.back())) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(to_ascii_lower(c));
    }
    return out;
}

bool is_valid_metadata_key(std::string_view key) noexcept {
    if (key.empty() || key.size() > 64) {
        return false;
    }
    if (!is_ascii_alpha(key.front()) && key.front() != '_') {
        return false;
    }
    for (char c : key) {
        if (!is_ascii_alpha(c) && !is_ascii_digit(c) && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

bool looks_like_timestamp_attempt(std::string_view body) noexcept {
    if (body.empty()) {
        return false;
    }
    std::size_t i = 0;
    if (body[i] == '-' || body[i] == '+') {
        ++i;
    }
    if (i >= body.size() || !is_ascii_digit(body[i])) {
        return false;
    }
    return body.find(':', i) != std::string_view::npos;
}

enum class TimestampParseStatus {
    not_timestamp,
    ok,
    malformed,
    limit_exceeded
};

TimestampParseStatus parse_timestamp_body(
    std::string_view body,
    Timestamp max_timestamp,
    Timestamp& out_ts) noexcept {
    if (body.empty()) {
        return TimestampParseStatus::not_timestamp;
    }

    const std::size_t colon = body.find(':');
    if (colon == std::string_view::npos || colon == 0) {
        return looks_like_timestamp_attempt(body) ? TimestampParseStatus::malformed
                                                  : TimestampParseStatus::not_timestamp;
    }

    const std::string_view min_part = body.substr(0, colon);
    for (char c : min_part) {
        if (!is_ascii_digit(c)) {
            return looks_like_timestamp_attempt(body) ? TimestampParseStatus::malformed
                                                      : TimestampParseStatus::not_timestamp;
        }
    }

    const std::string_view rest = body.substr(colon + 1);
    if (rest.size() < 2 || !is_ascii_digit(rest[0]) || !is_ascii_digit(rest[1])) {
        return TimestampParseStatus::malformed;
    }

    const std::uint64_t seconds =
        static_cast<std::uint64_t>(rest[0] - '0') * 10u +
        static_cast<std::uint64_t>(rest[1] - '0');
    if (seconds >= 60u) {
        return TimestampParseStatus::malformed;
    }

    std::uint64_t millis = 0;
    if (rest.size() > 2) {
        const char sep = rest[2];
        const std::string_view frac = rest.substr(3);
        if (sep == '.' || sep == ',') {
            if (frac.empty()) {
                return TimestampParseStatus::malformed;
            }
            for (char c : frac) {
                if (!is_ascii_digit(c)) {
                    return TimestampParseStatus::malformed;
                }
            }
            const std::uint64_t d0 = static_cast<std::uint64_t>(frac[0] - '0');
            const std::uint64_t d1 = frac.size() >= 2 ? static_cast<std::uint64_t>(frac[1] - '0') : 0u;
            const std::uint64_t d2 = frac.size() >= 3 ? static_cast<std::uint64_t>(frac[2] - '0') : 0u;
            millis = d0 * 100u + d1 * 10u + d2;
        } else if (sep == ':') {
            // Legacy mm:ss:cc or mm:ss:mmm variant.
            if (frac.size() < 2 || frac.size() > 3) {
                return TimestampParseStatus::malformed;
            }
            for (char c : frac) {
                if (!is_ascii_digit(c)) {
                    return TimestampParseStatus::malformed;
                }
            }
            const std::uint64_t d0 = static_cast<std::uint64_t>(frac[0] - '0');
            const std::uint64_t d1 = static_cast<std::uint64_t>(frac[1] - '0');
            const std::uint64_t d2 = frac.size() == 3 ? static_cast<std::uint64_t>(frac[2] - '0') : 0u;
            millis = d0 * 100u + d1 * 10u + d2;
        } else {
            return TimestampParseStatus::malformed;
        }
    }

    const std::uint64_t max_ms =
        max_timestamp.count() > 0 ? static_cast<std::uint64_t>(max_timestamp.count()) : 0u;
    std::uint64_t minutes = 0;
    for (char c : min_part) {
        const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
        if (minutes > (std::numeric_limits<std::uint64_t>::max() - digit) / 10u) {
            return TimestampParseStatus::limit_exceeded;
        }
        minutes = minutes * 10u + digit;
        if (minutes > max_ms / 60'000u + 1u) {
            return TimestampParseStatus::limit_exceeded;
        }
    }

    if (minutes > (std::numeric_limits<std::uint64_t>::max() - seconds * 1'000u - millis) / 60'000u) {
        return TimestampParseStatus::limit_exceeded;
    }
    const std::uint64_t total_ms = minutes * 60'000u + seconds * 1'000u + millis;
    if (total_ms > max_ms) {
        return TimestampParseStatus::limit_exceeded;
    }

    out_ts = Timestamp{static_cast<Timestamp::rep>(total_ms)};
    return TimestampParseStatus::ok;
}

bool parse_signed_int64(std::string_view sv, Timestamp max_abs, Timestamp& out_ms) noexcept {
    sv = trim_ascii(sv);
    if (sv.empty()) {
        return false;
    }
    bool negative = false;
    std::size_t pos = 0;
    if (sv[0] == '+') {
        ++pos;
    } else if (sv[0] == '-') {
        negative = true;
        ++pos;
    }
    if (pos >= sv.size()) {
        return false;
    }
    const std::uint64_t limit =
        max_abs.count() > 0 ? static_cast<std::uint64_t>(max_abs.count()) : 0u;
    std::uint64_t mag = 0;
    for (; pos < sv.size(); ++pos) {
        const char c = sv[pos];
        if (!is_ascii_digit(c)) {
            return false;
        }
        const std::uint64_t d = static_cast<std::uint64_t>(c - '0');
        if (mag > (limit - d) / 10u) {
            return false;
        }
        mag = mag * 10u + d;
    }
    const auto signed_val = negative ? -static_cast<Timestamp::rep>(mag)
                                     : static_cast<Timestamp::rep>(mag);
    out_ms = Timestamp{signed_val};
    return true;
}

void emit_diagnostic(
    ParseResult& result,
    const ParseOptions& options,
    DiagnosticSeverity severity,
    DiagnosticCode code,
    std::size_t line_number,
    std::size_t column,
    std::string message) {
    if (severity == DiagnosticSeverity::info && !options.record_info_diagnostics) {
        return;
    }
    if (result.diagnostics.size() < options.limits.max_diagnostics) {
        result.diagnostics.push_back(ParseDiagnostic{
            severity,
            code,
            line_number,
            column,
            std::move(message)
        });
    } else {
        ++result.suppressed_diagnostics;
    }
}

struct LineSplit {
    std::string_view line;
    std::size_t next_pos{};
};

LineSplit next_physical_line(std::string_view text, std::size_t pos) noexcept {
    std::size_t end = pos;
    while (end < text.size() && text[end] != '\n' && text[end] != '\r') {
        ++end;
    }
    std::size_t next = end;
    if (next < text.size()) {
        if (text[next] == '\r') {
            ++next;
            if (next < text.size() && text[next] == '\n') {
                ++next;
            }
        } else if (text[next] == '\n') {
            ++next;
        }
    }
    return {text.substr(pos, end - pos), next};
}

struct EnhancedParseOutput {
    std::string text;
    std::vector<LyricWord> words;
    std::optional<Timestamp> explicit_end;
};

EnhancedParseOutput parse_enhanced_content(
    std::string_view content,
    std::size_t line_number,
    std::size_t base_col,
    std::size_t& total_words,
    const ParseOptions& options,
    ParseResult& result) {
    EnhancedParseOutput out;
    out.text.reserve(content.size());

    bool has_open_word = false;
    Timestamp open_word_start{};
    std::size_t open_word_text_start = 0;
    bool had_untimed_prefix_text = false;
    bool warned_partial = false;
    bool warned_word_limit = false;
    bool saw_trailing_empty_tag = false;
    Timestamp trailing_tag_ts{};

    auto finalize_open_word = [&](std::optional<Timestamp> closing_ts) {
        if (!has_open_word) {
            return;
        }
        std::size_t raw_start = open_word_text_start;
        std::size_t raw_end = out.text.size();
        while (raw_start < raw_end && is_ascii_space(out.text[raw_start])) {
            ++raw_start;
        }
        while (raw_end > raw_start && is_ascii_space(out.text[raw_end - 1])) {
            --raw_end;
        }
        if (raw_end > raw_start) {
            if (out.words.size() < options.limits.max_words_per_line &&
                total_words < options.limits.max_total_words) {
                std::optional<Timestamp> end_ts;
                if (closing_ts && *closing_ts >= open_word_start) {
                    end_ts = *closing_ts;
                }
                out.words.push_back(LyricWord{
                    open_word_start,
                    end_ts,
                    static_cast<std::uint32_t>(raw_start),
                    static_cast<std::uint32_t>(raw_end - raw_start)
                });
                ++total_words;
            } else if (!warned_word_limit) {
                warned_word_limit = true;
                emit_diagnostic(
                    result,
                    options,
                    DiagnosticSeverity::warning,
                    DiagnosticCode::word_limit_reached,
                    line_number,
                    base_col,
                    "Word timestamp limit reached; remaining word timestamps dropped while preserving text");
            }
            saw_trailing_empty_tag = false;
        } else if (closing_ts.has_value()) {
            // Trailing or consecutive empty timestamp tag marks end of previous word/line.
            saw_trailing_empty_tag = true;
            trailing_tag_ts = open_word_start;
        } else {
            saw_trailing_empty_tag = true;
            trailing_tag_ts = open_word_start;
        }
        has_open_word = false;
    };

    std::size_t pos = 0;
    while (pos < content.size()) {
        if (content[pos] == '<') {
            const std::size_t close = content.find('>', pos + 1);
            const std::size_t next_open = content.find('<', pos + 1);
            if (close != std::string_view::npos &&
                (next_open == std::string_view::npos || close < next_open)) {
                const std::string_view body = content.substr(pos + 1, close - (pos + 1));
                Timestamp word_ts{};
                const auto status = parse_timestamp_body(body, options.limits.max_timestamp, word_ts);
                if (status == TimestampParseStatus::ok) {
                    if (had_untimed_prefix_text && !warned_partial) {
                        warned_partial = true;
                        emit_diagnostic(
                            result,
                            options,
                            DiagnosticSeverity::info,
                            DiagnosticCode::partial_word_timestamps,
                            line_number,
                            base_col + pos,
                            "Line contains text before its first word timestamp; prefix left untimed");
                    }
                    if (has_open_word && word_ts < open_word_start) {
                        emit_diagnostic(
                            result,
                            options,
                            DiagnosticSeverity::warning,
                            DiagnosticCode::out_of_order_word_timestamp,
                            line_number,
                            base_col + pos,
                            "Out-of-order word timestamp encountered");
                    }
                    finalize_open_word(word_ts);
                    has_open_word = true;
                    open_word_start = word_ts;
                    open_word_text_start = out.text.size();
                    pos = close + 1;
                    continue;
                } else if (status == TimestampParseStatus::malformed ||
                           status == TimestampParseStatus::limit_exceeded) {
                    emit_diagnostic(
                        result,
                        options,
                        DiagnosticSeverity::warning,
                        status == TimestampParseStatus::limit_exceeded
                            ? DiagnosticCode::timestamp_limit_exceeded
                            : DiagnosticCode::malformed_word_timestamp,
                        line_number,
                        base_col + pos,
                        "Malformed or out-of-range word timestamp kept as literal text");
                }
            }
        }

        if (!has_open_word && !is_ascii_space(content[pos])) {
            had_untimed_prefix_text = true;
        }
        out.text.push_back(content[pos]);
        ++pos;
    }

    finalize_open_word(std::nullopt);
    if (saw_trailing_empty_tag && !out.words.empty()) {
        if (trailing_tag_ts >= out.words.back().start) {
            out.explicit_end = trailing_tag_ts;
            if (!out.words.back().explicit_end) {
                out.words.back().explicit_end = trailing_tag_ts;
            }
        }
    } else if (saw_trailing_empty_tag) {
        out.explicit_end = trailing_tag_ts;
    }

    if (options.trim_line_whitespace) {
        std::size_t leading = 0;
        while (leading < out.text.size() && is_ascii_space(out.text[leading])) {
            ++leading;
        }
        std::size_t trailing = out.text.size();
        while (trailing > leading && is_ascii_space(out.text[trailing - 1])) {
            --trailing;
        }
        if (leading > 0 || trailing < out.text.size()) {
            out.text = out.text.substr(leading, trailing - leading);
            for (auto& w : out.words) {
                const std::size_t old_start = w.text_offset;
                const std::size_t old_end = old_start + w.text_length;
                const std::size_t clipped_start = std::max(old_start, leading) - leading;
                const std::size_t clipped_end =
                    std::min(old_end, trailing) > leading
                        ? std::min(old_end, trailing) - leading
                        : 0;
                w.text_offset = static_cast<std::uint32_t>(clipped_start);
                w.text_length = static_cast<std::uint32_t>(
                    clipped_end > clipped_start ? clipped_end - clipped_start : 0);
            }
        }
    }

    if (out.words.size() > 1) {
        bool unsorted = false;
        for (std::size_t i = 1; i < out.words.size(); ++i) {
            if (out.words[i].start < out.words[i - 1].start) {
                unsorted = true;
                break;
            }
        }
        if (unsorted) {
            std::stable_sort(
                out.words.begin(),
                out.words.end(),
                [](const LyricWord& a, const LyricWord& b) noexcept {
                    return a.start < b.start;
                });
        }
        bool warned_dup = false;
        for (std::size_t i = 1; i < out.words.size(); ++i) {
            if (out.words[i].start == out.words[i - 1].start && !warned_dup) {
                warned_dup = true;
                emit_diagnostic(
                    result,
                    options,
                    DiagnosticSeverity::info,
                    DiagnosticCode::duplicate_word_timestamp,
                    line_number,
                    base_col,
                    "Duplicate word timestamp on line");
            }
        }
    }

    return out;
}

void apply_metadata_tag(
    std::string_view raw_key,
    std::string_view raw_value,
    std::size_t line_number,
    std::size_t column,
    const ParseOptions& options,
    ParseResult& result) {
    const std::string key = to_lower_ascii(raw_key);
    std::string value{trim_ascii(raw_value)};
    auto& meta = result.document.metadata;

    if (key == "ti") {
        meta.title = std::move(value);
    } else if (key == "ar") {
        meta.artist = std::move(value);
    } else if (key == "al") {
        meta.album = std::move(value);
    } else if (key == "au") {
        meta.author = std::move(value);
    } else if (key == "lr") {
        meta.lyricist = std::move(value);
    } else if (key == "by") {
        meta.creator = std::move(value);
    } else if (key == "length") {
        meta.length = value;
        Timestamp parsed{};
        if (parse_timestamp_body(value, options.limits.max_timestamp, parsed) ==
            TimestampParseStatus::ok) {
            meta.parsed_length = parsed;
        }
    } else if (key == "re" || key == "tool") {
        meta.tool = std::move(value);
    } else if (key == "ve") {
        meta.version = std::move(value);
    } else if (key == "la" || key == "lang") {
        meta.language = std::move(value);
    } else if (key == "offset") {
        Timestamp parsed_offset{};
        if (!parse_signed_int64(value, options.limits.max_abs_offset, parsed_offset)) {
            emit_diagnostic(
                result,
                options,
                DiagnosticSeverity::warning,
                DiagnosticCode::invalid_offset_tag,
                line_number,
                column,
                "Invalid or out-of-range [offset:] tag ignored");
            return;
        }
        if (meta.tag_offset.has_value()) {
            emit_diagnostic(
                result,
                options,
                DiagnosticSeverity::warning,
                DiagnosticCode::duplicate_offset_tag,
                line_number,
                column,
                "Duplicate [offset:] tag encountered; using latest value");
        }
        meta.tag_offset = parsed_offset;
    } else {
        if (meta.extra_tags.size() < options.limits.max_extra_tags) {
            meta.extra_tags.push_back(MetadataTag{key, std::move(value)});
        }
        emit_diagnostic(
            result,
            options,
            DiagnosticSeverity::info,
            DiagnosticCode::unknown_metadata_tag,
            line_number,
            column,
            "Preserved non-standard metadata tag");
    }
}

std::string_view prepare_input(
    std::string_view input,
    const ParseOptions& options,
    ParseResult& result) {
    if (input.size() >= kUtf8Bom.size() && input.substr(0, kUtf8Bom.size()) == kUtf8Bom) {
        input.remove_prefix(kUtf8Bom.size());
        result.document.had_utf8_bom = true;
        emit_diagnostic(
            result,
            options,
            DiagnosticSeverity::info,
            DiagnosticCode::utf8_bom_stripped,
            0,
            1,
            "Stripped leading UTF-8 BOM");
    }

    if (input.size() > options.limits.max_input_bytes) {
        const std::size_t cut = utf8_truncate_boundary(input, options.limits.max_input_bytes);
        input = input.substr(0, cut);
        result.truncated = true;
        emit_diagnostic(
            result,
            options,
            DiagnosticSeverity::error,
            DiagnosticCode::input_truncated_size_limit,
            0,
            cut,
            "Input exceeded max_input_bytes limit and was truncated");
    }
    return input;
}

std::string sanitize_line_utf8(
    std::string_view raw_line,
    std::size_t line_number,
    const ParseOptions& options,
    ParseResult& result) {
    if (raw_line.size() > options.limits.max_line_bytes) {
        const std::size_t cut = utf8_truncate_boundary(raw_line, options.limits.max_line_bytes);
        raw_line = raw_line.substr(0, cut);
        result.truncated = true;
        emit_diagnostic(
            result,
            options,
            DiagnosticSeverity::warning,
            DiagnosticCode::line_too_long_truncated,
            line_number,
            cut + 1,
            "Line exceeded max_line_bytes and was truncated");
    }
    bool replaced = false;
    std::string cleaned = sanitize_utf8(raw_line, &replaced);
    if (replaced) {
        result.document.had_invalid_utf8 = true;
        emit_diagnostic(
            result,
            options,
            DiagnosticSeverity::warning,
            DiagnosticCode::invalid_utf8_replaced,
            line_number,
            1,
            "Replaced invalid UTF-8 byte sequence with U+FFFD");
    }
    return cleaned;
}

void build_instrumental_intervals(
    LyricsDocument& doc,
    const ParseOptions& options) {
    doc.instrumental_intervals.clear();
    if (doc.lines.empty()) {
        return;
    }

    if (options.detect_intro_instrumental &&
        doc.lines.front().start >= options.intro_instrumental_threshold) {
        doc.instrumental_intervals.push_back(InstrumentalInterval{
            Timestamp{0},
            doc.lines.front().start,
            InstrumentalKind::intro,
            std::nullopt
        });
    }

    for (std::size_t i = 0; i < doc.lines.size();) {
        const Timestamp group_start = doc.lines[i].start;
        std::size_t group_end = i + 1;
        while (group_end < doc.lines.size() && doc.lines[group_end].start == group_start) {
            ++group_end;
        }
        // Only treat this timestamp as an instrumental cue if the active (last) coincident line is blank.
        const std::size_t active_idx = group_end - 1;
        if (doc.lines[active_idx].is_instrumental()) {
            if (group_end < doc.lines.size()) {
                doc.instrumental_intervals.push_back(InstrumentalInterval{
                    group_start,
                    doc.lines[group_end].start,
                    InstrumentalKind::explicit_break,
                    active_idx
                });
            } else {
                doc.instrumental_intervals.push_back(InstrumentalInterval{
                    group_start,
                    std::nullopt,
                    InstrumentalKind::outro,
                    active_idx
                });
            }
        }
        i = group_end;
    }
}

bool contains_lrc_marker(std::string_view input) noexcept {
    // Fast linear scan for '[' ... ']' containing ':' (timestamp or metadata).
    std::size_t pos = 0;
    while (pos < input.size()) {
        const std::size_t open = input.find('[', pos);
        if (open == std::string_view::npos) {
            return false;
        }
        const std::size_t close = input.find(']', open + 1);
        if (close == std::string_view::npos) {
            return false;
        }
        const std::size_t nl = input.find_first_of("\r\n", open + 1);
        if (nl != std::string_view::npos && nl < close) {
            pos = nl + 1;
            continue;
        }
        const std::string_view body = input.substr(open + 1, close - (open + 1));
        Timestamp dummy{};
        if (parse_timestamp_body(body, std::chrono::hours{24}, dummy) == TimestampParseStatus::ok) {
            return true;
        }
        const std::size_t colon = body.find(':');
        if (colon != std::string_view::npos && is_valid_metadata_key(trim_ascii(body.substr(0, colon)))) {
            return true;
        }
        pos = close + 1;
    }
    return false;
}

} // namespace

ParseResult parse_plain(std::string_view input, const ParseOptions& options) {
    ParseResult result;
    input = prepare_input(input, options, result);
    if (input.empty()) {
        return result;
    }

    std::size_t pos = 0;
    std::size_t line_number = 0;
    bool has_non_empty = false;

    while (pos < input.size()) {
        if (result.document.plain_lines.size() >= options.limits.max_lines) {
            result.truncated = true;
            emit_diagnostic(
                result,
                options,
                DiagnosticSeverity::error,
                DiagnosticCode::line_limit_reached,
                line_number + 1,
                1,
                "Maximum plain line limit reached");
            break;
        }
        ++line_number;
        const auto split = next_physical_line(input, pos);
        pos = split.next_pos;

        std::string clean = sanitize_line_utf8(split.line, line_number, options, result);
        if (options.trim_line_whitespace) {
            std::string_view tv = trim_ascii(clean);
            if (tv.size() != clean.size()) {
                clean.assign(tv);
            }
        }
        if (!clean.empty()) {
            has_non_empty = true;
        }
        result.document.plain_lines.push_back(std::move(clean));
    }

    // Trim trailing empty lines caused by trailing newlines while preserving internal stanza breaks.
    while (!result.document.plain_lines.empty() && result.document.plain_lines.back().empty()) {
        result.document.plain_lines.pop_back();
    }

    if (has_non_empty && !result.document.plain_lines.empty()) {
        result.document.kind = SyncKind::plain;
    } else {
        result.document.plain_lines.clear();
        result.document.kind = SyncKind::empty;
    }
    return result;
}

ParseResult parse_lrc(std::string_view input, const ParseOptions& options) {
    ParseResult result;
    input = prepare_input(input, options, result);
    if (input.empty()) {
        return result;
    }

    struct UntimedRecord {
        std::size_t line_number{};
        std::size_t column{};
        std::string text;
    };

    std::vector<UntimedRecord> untimed_lines;
    std::size_t pos = 0;
    std::size_t line_number = 0;
    std::size_t total_words = 0;
    bool line_limit_hit = false;
    bool has_any_word_timing = false;
    bool saw_unsorted = false;

    const std::size_t physical_line_cap =
        options.limits.max_lines <= std::numeric_limits<std::size_t>::max() / 8u
            ? options.limits.max_lines * 8u
            : std::numeric_limits<std::size_t>::max();

    while (pos < input.size()) {
        if (line_number >= physical_line_cap) {
            result.truncated = true;
            emit_diagnostic(
                result,
                options,
                DiagnosticSeverity::error,
                DiagnosticCode::line_limit_reached,
                line_number + 1,
                1,
                "Physical line limit exceeded");
            break;
        }
        ++line_number;
        const auto split = next_physical_line(input, pos);
        pos = split.next_pos;

        std::string clean_line = sanitize_line_utf8(split.line, line_number, options, result);
        std::string_view trimmed = trim_ascii(clean_line);
        if (trimmed.empty()) {
            if (untimed_lines.size() < options.limits.max_lines) {
                untimed_lines.push_back(UntimedRecord{line_number, 1, {}});
            }
            continue;
        }

        std::vector<Timestamp> line_timestamps;
        std::size_t cursor = 0;
        bool handled_as_metadata = false;
        bool had_fatal_malformed_prefix = false;

        while (cursor < trimmed.size()) {
            // Skip spaces only when peeking for another consecutive [...] timestamp tag.
            std::size_t probe = cursor;
            while (probe < trimmed.size() && is_ascii_space(trimmed[probe])) {
                ++probe;
            }
            if (probe >= trimmed.size() || trimmed[probe] != '[') {
                break;
            }
            const std::size_t close = trimmed.find(']', probe + 1);
            if (close == std::string_view::npos) {
                if (line_timestamps.empty() && looks_like_timestamp_attempt(trimmed.substr(probe + 1))) {
                    emit_diagnostic(
                        result,
                        options,
                        DiagnosticSeverity::warning,
                        DiagnosticCode::malformed_timestamp,
                        line_number,
                        probe + 1,
                        "Unclosed bracket in timestamp tag");
                    had_fatal_malformed_prefix = true;
                }
                break;
            }

            const std::string_view body = trimmed.substr(probe + 1, close - (probe + 1));
            Timestamp ts{};
            const auto status = parse_timestamp_body(body, options.limits.max_timestamp, ts);
            if (status == TimestampParseStatus::ok) {
                if (line_timestamps.size() < options.limits.max_timestamps_per_line) {
                    line_timestamps.push_back(ts);
                } else {
                    emit_diagnostic(
                        result,
                        options,
                        DiagnosticSeverity::warning,
                        DiagnosticCode::line_limit_reached,
                        line_number,
                        probe + 1,
                        "Per-line timestamp limit reached; excess timestamps ignored");
                }
                cursor = close + 1;
                continue;
            }

            // Not a valid timestamp tag.
            if (line_timestamps.empty() && close + 1 == trimmed.size()) {
                const std::size_t colon = body.find(':');
                if (colon != std::string_view::npos) {
                    const std::string_view raw_key = trim_ascii(body.substr(0, colon));
                    if (is_valid_metadata_key(raw_key)) {
                        apply_metadata_tag(
                            raw_key,
                            body.substr(colon + 1),
                            line_number,
                            probe + 1,
                            options,
                            result);
                        handled_as_metadata = true;
                        break;
                    }
                }
            }

            if (status == TimestampParseStatus::malformed ||
                status == TimestampParseStatus::limit_exceeded) {
                emit_diagnostic(
                    result,
                    options,
                    DiagnosticSeverity::warning,
                    status == TimestampParseStatus::limit_exceeded
                        ? DiagnosticCode::timestamp_limit_exceeded
                        : DiagnosticCode::malformed_timestamp,
                    line_number,
                    probe + 1,
                    "Malformed or out-of-range line timestamp");
                if (line_timestamps.empty()) {
                    had_fatal_malformed_prefix = true;
                }
            }
            break;
        }

        if (handled_as_metadata) {
            continue;
        }

        if (line_timestamps.empty()) {
            if (!had_fatal_malformed_prefix && untimed_lines.size() < options.limits.max_lines) {
                untimed_lines.push_back(UntimedRecord{line_number, 1, std::string{trimmed}});
            }
            continue;
        }

        std::string_view raw_content = trimmed.substr(cursor);
        if (options.trim_line_whitespace) {
            raw_content = trim_ascii(raw_content);
        }

        auto enhanced = parse_enhanced_content(
            raw_content,
            line_number,
            cursor + 1,
            total_words,
            options,
            result);

        std::optional<std::size_t> word_owner_idx;
        if (line_timestamps.size() > 1 && !enhanced.words.empty()) {
            emit_diagnostic(
                result,
                options,
                DiagnosticSeverity::warning,
                DiagnosticCode::word_timestamps_on_multi_timestamp_line,
                line_number,
                1,
                "Word timestamps on multi-timestamp line attached only to matching occurrence");
            const Timestamp first_word_ts = enhanced.words.front().start;
            std::size_t best_idx = 0;
            Timestamp::rep best_diff = std::numeric_limits<Timestamp::rep>::max();
            for (std::size_t i = 0; i < line_timestamps.size(); ++i) {
                const auto diff = first_word_ts >= line_timestamps[i]
                                        ? (first_word_ts - line_timestamps[i]).count()
                                        : (line_timestamps[i] - first_word_ts).count();
                if (diff < best_diff) {
                    best_diff = diff;
                    best_idx = i;
                }
            }
            word_owner_idx = best_idx;
        }

        for (std::size_t i = 0; i < line_timestamps.size(); ++i) {
            if (result.document.lines.size() >= options.limits.max_lines) {
                if (!line_limit_hit) {
                    line_limit_hit = true;
                    result.truncated = true;
                    emit_diagnostic(
                        result,
                        options,
                        DiagnosticSeverity::error,
                        DiagnosticCode::line_limit_reached,
                        line_number,
                        1,
                        "Maximum synced lyric line limit reached");
                }
                break;
            }

            LyricLine out_line;
            out_line.start = line_timestamps[i];
            out_line.text = enhanced.text;
            out_line.source_line = static_cast<std::uint32_t>(
                std::min<std::size_t>(line_number, std::numeric_limits<std::uint32_t>::max()));

            if (line_timestamps.size() == 1 || (word_owner_idx && *word_owner_idx == i)) {
                out_line.words = (line_timestamps.size() == 1)
                                     ? std::move(enhanced.words)
                                     : enhanced.words;
                out_line.explicit_end = enhanced.explicit_end;
            }
            if (!out_line.words.empty()) {
                has_any_word_timing = true;
            }

            if (!result.document.lines.empty() &&
                out_line.start < result.document.lines.back().start) {
                saw_unsorted = true;
            }
            result.document.lines.push_back(std::move(out_line));
        }

        if (line_limit_hit) {
            break;
        }
    }

    auto& lines = result.document.lines;
    if (lines.empty()) {
        bool has_non_empty_plain = false;
        for (const auto& u : untimed_lines) {
            if (!u.text.empty()) {
                has_non_empty_plain = true;
                break;
            }
        }
        if (has_non_empty_plain) {
            while (!untimed_lines.empty() && untimed_lines.back().text.empty()) {
                untimed_lines.pop_back();
            }
            std::size_t first_non_empty = 0;
            while (first_non_empty < untimed_lines.size() && untimed_lines[first_non_empty].text.empty()) {
                ++first_non_empty;
            }
            result.document.plain_lines.reserve(untimed_lines.size() - first_non_empty);
            for (std::size_t i = first_non_empty; i < untimed_lines.size(); ++i) {
                result.document.plain_lines.push_back(std::move(untimed_lines[i].text));
            }
            result.document.kind = SyncKind::plain;
        } else {
            result.document.kind = SyncKind::empty;
        }
        return result;
    }

    for (const auto& u : untimed_lines) {
        if (!u.text.empty()) {
            emit_diagnostic(
                result,
                options,
                DiagnosticSeverity::warning,
                DiagnosticCode::untimestamped_line_ignored,
                u.line_number,
                u.column,
                "Untimestamped line ignored in synchronized lyrics");
        }
    }

    if (saw_unsorted) {
        emit_diagnostic(
            result,
            options,
            DiagnosticSeverity::warning,
            DiagnosticCode::unsorted_timestamp,
            0,
            0,
            "Out-of-order line timestamps detected; sorted chronologically");
        std::stable_sort(
            lines.begin(),
            lines.end(),
            [](const LyricLine& a, const LyricLine& b) noexcept {
                return a.start < b.start;
            });
    }

    bool warned_dup_line = false;
    for (std::size_t i = 1; i < lines.size(); ++i) {
        if (lines[i].start == lines[i - 1].start && !warned_dup_line) {
            warned_dup_line = true;
            emit_diagnostic(
                result,
                options,
                DiagnosticSeverity::info,
                DiagnosticCode::duplicate_timestamp,
                lines[i].source_line,
                1,
                "Duplicate line timestamp encountered");
        }
    }

    result.document.kind = has_any_word_timing ? SyncKind::word_synced : SyncKind::line_synced;
    build_instrumental_intervals(result.document, options);
    return result;
}

ParseResult parse_auto(std::string_view input, const ParseOptions& options) {
    // Peek after optional BOM without mutating input for parse_lrc/parse_plain.
    std::string_view probe = input;
    if (probe.size() >= kUtf8Bom.size() && probe.substr(0, kUtf8Bom.size()) == kUtf8Bom) {
        probe.remove_prefix(kUtf8Bom.size());
    }
    if (probe.size() > options.limits.max_input_bytes) {
        probe = probe.substr(0, options.limits.max_input_bytes);
    }
    if (contains_lrc_marker(probe)) {
        return parse_lrc(input, options);
    }
    return parse_plain(input, options);
}

} // namespace wave::lyrics
