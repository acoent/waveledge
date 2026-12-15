#include "wave/lyrics/matching.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <utility>

namespace wave::lyrics {
namespace {

bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

std::string_view trim_sv(std::string_view sv) noexcept {
    while (!sv.empty() && is_space(sv.front())) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && is_space(sv.back())) {
        sv.remove_suffix(1);
    }
    return sv;
}

std::string fold_unicode_lowercase(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const std::u16string u16 = utf8_to_utf16(utf8);
    const wchar_t* src = reinterpret_cast<const wchar_t*>(u16.data());
    const int src_len = static_cast<int>(u16.size());
    const int needed = LCMapStringEx(
        LOCALE_NAME_INVARIANT,
        LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING,
        src,
        src_len,
        nullptr,
        0,
        nullptr,
        nullptr,
        0);
    if (needed <= 0) {
        std::string fallback;
        fallback.reserve(utf8.size());
        for (char c : utf8) {
            fallback.push_back(
                (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
        }
        return fallback;
    }
    std::wstring mapped(static_cast<std::size_t>(needed), L'\0');
    const int written = LCMapStringEx(
        LOCALE_NAME_INVARIANT,
        LCMAP_LOWERCASE | LCMAP_LINGUISTIC_CASING,
        src,
        src_len,
        mapped.data(),
        needed,
        nullptr,
        nullptr,
        0);
    if (written <= 0) {
        return std::string{utf8};
    }
    mapped.resize(static_cast<std::size_t>(written));
    // Compare canonically equivalent credits (e.g. decomposed accents in local tags).
    int count=FoldStringW(MAP_PRECOMPOSED,mapped.data(),written,nullptr,0);
    if (count>0) {
        std::wstring normalized(size_t(count),L'\0');
        count=FoldStringW(MAP_PRECOMPOSED,mapped.data(),written,normalized.data(),count);
        if (count>0) mapped.assign(normalized.data(),size_t(count));
    }
    return utf16_to_utf8(
        std::u16string_view{reinterpret_cast<const char16_t*>(mapped.data()), mapped.size()});
}

// Replaces common typographic punctuation variants and collapses whitespace without stripping non-ASCII letters.
std::string normalize_punctuation_and_spaces(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    bool prev_space = true;

    for (std::size_t i = 0; i < text.size();) {
        const auto b0 = static_cast<unsigned char>(text[i]);
        // UTF-8 sequences for curly quotes/dashes/fullwidth spaces:
        // U+2018..U+2019 (E2 80 98/99) -> '
        // U+201C..U+201D (E2 80 9C/9D) -> "
        // U+2010..U+2014 (E2 80 90..94) -> -
        // U+00A0 (C2 A0), U+3000 (E3 80 80) -> space
        if (i + 2 < text.size() && b0 == 0xE2u &&
            static_cast<unsigned char>(text[i + 1]) == 0x80u) {
            const auto b2 = static_cast<unsigned char>(text[i + 2]);
            if (b2 == 0x98u || b2 == 0x99u) {
                out.push_back('\'');
                prev_space = false;
                i += 3;
                continue;
            }
            if (b2 == 0x9Cu || b2 == 0x9Du) {
                out.push_back('"');
                prev_space = false;
                i += 3;
                continue;
            }
            if (b2 >= 0x90u && b2 <= 0x94u) {
                out.push_back('-');
                prev_space = false;
                i += 3;
                continue;
            }
        }
        if (i + 1 < text.size() && b0 == 0xC2u &&
            static_cast<unsigned char>(text[i + 1]) == 0xA0u) {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
            i += 2;
            continue;
        }
        if (i + 2 < text.size() && b0 == 0xE3u &&
            static_cast<unsigned char>(text[i + 1]) == 0x80u &&
            static_cast<unsigned char>(text[i + 2]) == 0x80u) {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
            i += 3;
            continue;
        }

        const char c = text[i];
        if (is_space(c)) {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
            ++i;
            continue;
        }
        out.push_back(c);
        prev_space = false;
        ++i;
    }

    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

bool contains_word(std::string_view haystack, std::string_view needle) noexcept {
    std::size_t pos = 0;
    while (pos < haystack.size()) {
        const std::size_t found = haystack.find(needle, pos);
        if (found == std::string_view::npos) {
            return false;
        }
        const bool left_ok =
            found == 0 ||
            (!std::isalnum(static_cast<unsigned char>(haystack[found - 1])) &&
             static_cast<unsigned char>(haystack[found - 1]) < 0x80u);
        const std::size_t end = found + needle.size();
        const bool right_ok =
            end == haystack.size() ||
            (!std::isalnum(static_cast<unsigned char>(haystack[end])) &&
             static_cast<unsigned char>(haystack[end]) < 0x80u);
        if (left_ok && right_ok) {
            return true;
        }
        pos = found + 1;
    }
    return false;
}

std::string extract_year_token(std::string_view text) {
    for (std::size_t i = 0; i + 4 <= text.size(); ++i) {
        if ((i == 0 || !is_digit(text[i - 1])) &&
            (text[i] == '1' || text[i] == '2') &&
            is_digit(text[i + 1]) && is_digit(text[i + 2]) && is_digit(text[i + 3]) &&
            (i + 4 == text.size() || !is_digit(text[i + 4]))) {
            return std::string{text.substr(i, 4)};
        }
    }
    return {};
}

bool is_featured_prefix(std::string_view segment, std::string_view& out_artists) noexcept {
    segment = trim_sv(segment);
    static constexpr std::array<std::string_view, 5> kPrefixes = {
        "featuring ", "feat. ", "feat ", "ft. ", "ft "
    };
    for (auto p : kPrefixes) {
        if (segment.size() > p.size() && segment.substr(0, p.size()) == p) {
            out_artists = trim_sv(segment.substr(p.size()));
            return !out_artists.empty();
        }
    }
    if (segment.size() > 5 && segment.substr(0, 5) == "with ") {
        out_artists = trim_sv(segment.substr(5));
        return !out_artists.empty();
    }
    return false;
}

void push_unique_artist(std::vector<std::string>& dest, std::string_view item) {
    item = trim_sv(item);
    if (item.empty()) {
        return;
    }
    for (const auto& existing : dest) {
        if (existing == item) {
            return;
        }
    }
    dest.emplace_back(item);
}

void split_artist_list(std::string_view text, std::vector<std::string>& out) {
    text = trim_sv(text);
    if (text.empty()) {
        return;
    }

    // First split explicit feat./ft./featuring markers anywhere in the artist string.
    std::size_t pos = 0;
    std::vector<std::string_view> segments;
    static constexpr std::array<std::string_view, 5> kFeatMarkers = {
        " featuring ", " feat. ", " feat ", " ft. ", " ft "
    };
    while (pos < text.size()) {
        std::size_t best_pos = std::string_view::npos;
        std::size_t best_len = 0;
        for (auto m : kFeatMarkers) {
            const std::size_t f = text.find(m, pos);
            if (f != std::string_view::npos && f < best_pos) {
                best_pos = f;
                best_len = m.size();
            }
        }
        if (best_pos == std::string_view::npos) {
            segments.push_back(trim_sv(text.substr(pos)));
            break;
        }
        segments.push_back(trim_sv(text.substr(pos, best_pos - pos)));
        pos = best_pos + best_len;
    }

    for (auto seg : segments) {
        // Split comma / semicolon / slash / " & " / " x " collaborators.
        std::size_t start = 0;
        while (start < seg.size()) {
            std::size_t next = std::string_view::npos;
            std::size_t sep_len = 0;
            auto check_sep = [&](std::string_view sep) {
                const std::size_t f = seg.find(sep, start);
                if (f != std::string_view::npos && f < next) {
                    next = f;
                    sep_len = sep.size();
                }
            };
            check_sep(", ");
            check_sep("; ");
            check_sep(" / ");
            check_sep(" & ");
            check_sep(" x ");
            check_sep(" + ");
            if (next == std::string_view::npos) {
                push_unique_artist(out, seg.substr(start));
                break;
            }
            push_unique_artist(out, seg.substr(start, next - start));
            start = next + sep_len;
        }
    }
}

// Classifies a descriptor fragment; returns true if it represents a recognized version/featured tag.
bool classify_descriptor(
    std::string_view segment,
    VersionFlags& flags,
    std::vector<std::string>& featured) {
    segment = trim_sv(segment);
    if (segment.empty()) {
        return false;
    }

    std::string_view feat_list;
    if (is_featured_prefix(segment, feat_list)) {
        split_artist_list(feat_list, featured);
        return true;
    }

    bool matched_descriptor = false;
    auto check = [&](std::initializer_list<std::string_view> words, bool& target) {
        for (auto w : words) {
            if (contains_word(segment, w)) {
                target = true;
                matched_descriptor = true;
            }
        }
    };

    check({"live", "unplugged", "concert", "in concert", "en vivo"}, flags.is_live);
    if (segment.find("\xE3\x83\xA9\xE3\x82\xA4\xE3\x83\x96") != std::string_view::npos) { // "ライブ"
        flags.is_live = true;
        matched_descriptor = true;
    }
    check({"remix", "dub", "vip", "club mix", "bootleg", "rework", "extended mix", "extended version"}, flags.is_remix);
    check({"acoustic", "stripped", "piano version", "orchestral", "symphonic"}, flags.is_acoustic);
    check({"instrumental", "off vocal", "no vocal", "backing track"}, flags.is_instrumental);
    check({"radio edit", "single edit", "tv size", "short ver", "short version", "abridged"}, flags.is_radio_edit);
    check({"demo", "rough mix", "worktape"}, flags.is_demo);
    check({"explicit"}, flags.is_explicit);
    check({"clean", "censored", "radio version"}, flags.is_clean);
    check({"cover", "tribute", "karaoke", "originally performed", "made famous"}, flags.is_cover);
    check({"sped up", "speed up", "slowed", "nightcore", "reverb", "8d"}, flags.is_sped_up_slowed);
    check({"re-recorded", "re-recording", "taylor's version"}, flags.is_re_recording);

    if (contains_word(segment, "remaster") || contains_word(segment, "remastered")) {
        flags.is_remaster = true;
        matched_descriptor = true;
        if (flags.remaster_label.empty()) {
            flags.remaster_label = extract_year_token(segment);
        }
    }

    static constexpr std::array<std::string_view, 9> kLangs = {
        "japanese", "english", "korean", "chinese", "spanish", "french", "german", "italian", "portuguese"
    };
    for (auto lang : kLangs) {
        if (contains_word(segment, lang) &&
            (contains_word(segment, "ver") || contains_word(segment, "version") || segment == lang)) {
            flags.language_tag = std::string{lang};
            matched_descriptor = true;
        }
    }

    // Check inline "feat." inside a combined descriptor like "Acoustic feat. Artist B".
    static constexpr std::array<std::string_view, 4> kInlineFeat = {
        " featuring ", " feat. ", " ft. ", " feat "
    };
    for (auto m : kInlineFeat) {
        const std::size_t f = segment.find(m);
        if (f != std::string_view::npos) {
            split_artist_list(segment.substr(f + m.size()), featured);
            matched_descriptor = true;
            break;
        }
    }

    return matched_descriptor;
}

std::string strip_recognized_descriptors(
    std::string_view normalized_title,
    VersionFlags& flags,
    std::vector<std::string>& featured) {
    std::string core;
    core.reserve(normalized_title.size());

    std::size_t i = 0;
    while (i < normalized_title.size()) {
        const char ch = normalized_title[i];
        if (ch == '(' || ch == '[') {
            const char close_ch = (ch == '(') ? ')' : ']';
            const std::size_t close = normalized_title.find(close_ch, i + 1);
            if (close != std::string_view::npos) {
                const std::string_view inner = normalized_title.substr(i + 1, close - (i + 1));
                if (classify_descriptor(inner, flags, featured)) {
                    i = close + 1;
                    continue;
                }
            }
        }
        core.push_back(ch);
        ++i;
    }

    core = normalize_punctuation_and_spaces(core);

    // Inspect trailing " - <suffix>" only if it classifies as a recognized version/feat descriptor.
    for (;;) {
        const std::size_t dash = core.rfind(" - ");
        if (dash == std::string::npos || dash == 0) {
            break;
        }
        const std::string_view tail = trim_sv(std::string_view{core}.substr(dash + 3));
        if (classify_descriptor(tail, flags, featured)) {
            core = std::string{trim_sv(std::string_view{core}.substr(0, dash))};
        } else {
            break;
        }
    }

    // Also inspect unparenthesized trailing " feat. Artist B" at end of core title.
    static constexpr std::array<std::string_view, 5> kTrailingFeat = {
        " featuring ", " feat. ", " feat ", " ft. ", " ft "
    };
    for (auto m : kTrailingFeat) {
        const std::size_t f = core.find(m);
        if (f != std::string::npos && f > 0) {
            split_artist_list(std::string_view{core}.substr(f + m.size()), featured);
            core = std::string{trim_sv(std::string_view{core}.substr(0, f))};
            break;
        }
    }

    return normalize_punctuation_and_spaces(core);
}

std::string strip_bracketed_feat_from_artist(
    std::string_view normalized_artist,
    VersionFlags& flags,
    std::vector<std::string>& featured) {
    std::string clean;
    clean.reserve(normalized_artist.size());
    std::size_t i = 0;
    while (i < normalized_artist.size()) {
        const char ch = normalized_artist[i];
        if (ch == '(' || ch == '[') {
            const char close_ch = (ch == '(') ? ')' : ']';
            const std::size_t close = normalized_artist.find(close_ch, i + 1);
            if (close != std::string_view::npos) {
                const std::string_view inner = normalized_artist.substr(i + 1, close - (i + 1));
                if (classify_descriptor(inner, flags, featured)) {
                    i = close + 1;
                    continue;
                }
            }
        }
        clean.push_back(ch);
        ++i;
    }
    return normalize_punctuation_and_spaces(clean);
}

// Extracts primary artist before any feat./separator without destroying bands like "Simon & Garfunkel".
std::string extract_base_artist(std::string_view artist) {
    static constexpr std::array<std::string_view, 5> kFeatMarkers = {
        " featuring ", " feat. ", " feat ", " ft. ", " ft "
    };
    std::size_t cut = artist.size();
    for (auto m : kFeatMarkers) {
        const std::size_t f = artist.find(m);
        if (f != std::string::npos && f < cut) {
            cut = f;
        }
    }
    return std::string{trim_sv(artist.substr(0, cut))};
}

bool contains_all_elements(
    const std::vector<std::string>& superset,
    const std::vector<std::string>& subset) noexcept {
    for (const auto& item : subset) {
        if (std::find(superset.begin(), superset.end(), item) == superset.end()) {
            return false;
        }
    }
    return true;
}

bool equal_sets(
    const std::vector<std::string>& a,
    const std::vector<std::string>& b) noexcept {
    return a.size() == b.size() && contains_all_elements(a, b);
}

bool starts_with_prefix_token(std::string_view a, std::string_view b) noexcept {
    if (a == b) {
        return true;
    }
    if (a.empty() || b.empty()) {
        return false;
    }
    return (a.size() < b.size() && b.substr(0, a.size()) == a && b[a.size()] == ' ') ||
           (b.size() < a.size() && a.substr(0, b.size()) == b && a[b.size()] == ' ');
}

} // namespace

std::string normalize_cache_text(std::string_view utf8) {
    return normalize_punctuation_and_spaces(fold_unicode_lowercase(utf8));
}

ParsedMetadata analyze_track_metadata(
    std::string_view title,
    std::string_view artist,
    std::string_view album) {
    ParsedMetadata out;
    const std::string norm_title = normalize_punctuation_and_spaces(fold_unicode_lowercase(title));
    const std::string norm_artist = normalize_punctuation_and_spaces(fold_unicode_lowercase(artist));
    out.normalized_album = normalize_punctuation_and_spaces(fold_unicode_lowercase(album));

    out.core_title = strip_recognized_descriptors(norm_title, out.flags, out.featured_artists);

    std::vector<std::string> artist_extra_features;
    const std::string clean_artist =
        strip_bracketed_feat_from_artist(norm_artist, out.flags, artist_extra_features);
    out.core_artist = extract_base_artist(clean_artist);

    split_artist_list(clean_artist, out.all_artists);
    for (const auto& f : artist_extra_features) {
        push_unique_artist(out.featured_artists, f);
    }
    for (const auto& f : out.featured_artists) {
        push_unique_artist(out.all_artists, f);
    }

    // Detect hidden cover/karaoke/live/instrumental markers inside album titles.
    if (!out.normalized_album.empty()) {
        VersionFlags album_flags{};
        std::vector<std::string> ignored_feat;
        classify_descriptor(out.normalized_album, album_flags, ignored_feat);
        if (album_flags.is_cover) {
            out.flags.is_cover = true;
        }
        if (album_flags.is_instrumental) {
            out.flags.is_instrumental = true;
        }
    }

    return out;
}

CandidateEvaluation evaluate_track_match(
    const TrackIdentity& query,
    const TrackCandidate& candidate,
    const MatchOptions& options) {
    CandidateEvaluation eval;

    if (!candidate.instrumental && !candidate.has_word_sync && !candidate.has_synced &&
        !(options.allow_plain_fallback && candidate.has_plain)) {
        eval.reasons.emplace_back("Candidate has no usable lyrics or instrumental flag");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }

    const ParsedMetadata q = analyze_track_metadata(query.title, query.artist, query.album);
    const ParsedMetadata c = analyze_track_metadata(candidate.title, candidate.artist, candidate.album);

    if (q.core_title.empty() || c.core_title.empty()) {
        eval.reasons.emplace_back("Empty core title");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }

    // 1. Strict core title equality (never substring-match unrelated songs).
    if (q.core_title != c.core_title) {
        eval.reasons.emplace_back("Core title mismatch");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }
    int score = 100;
    eval.reasons.emplace_back("Core title matches (+100)");

    // 2. Conservative version/recording flags validation.
    auto check_flag = [&](bool qf, bool cf, const char* label) -> bool {
        if (qf != cf) {
            eval.reasons.push_back(std::string("Version mismatch: ") + label);
            eval.confidence = MatchConfidence::rejected;
            return false;
        }
        return true;
    };

    if (!check_flag(q.flags.is_live, c.flags.is_live, "live")) return eval;
    if (!check_flag(q.flags.is_cover, c.flags.is_cover, "cover/tribute/karaoke")) return eval;
    if (!check_flag(q.flags.is_remix, c.flags.is_remix, "remix")) return eval;
    if (!check_flag(q.flags.is_acoustic, c.flags.is_acoustic, "acoustic")) return eval;
    if (!check_flag(q.flags.is_demo, c.flags.is_demo, "demo")) return eval;
    if (!check_flag(q.flags.is_radio_edit, c.flags.is_radio_edit, "radio/short edit")) return eval;
    if (!check_flag(q.flags.is_sped_up_slowed, c.flags.is_sped_up_slowed, "sped-up/slowed")) return eval;
    if (!check_flag(q.flags.is_re_recording, c.flags.is_re_recording, "re-recording")) return eval;

    if (q.flags.language_tag != c.flags.language_tag) {
        eval.reasons.emplace_back("Language version mismatch");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }

    if (!q.flags.is_instrumental && c.flags.is_instrumental) {
        eval.reasons.emplace_back("Candidate title/album indicates instrumental");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }

    if (q.flags.is_explicit && c.flags.is_clean) {
        eval.reasons.emplace_back("Rejected clean lyrics for explicit track");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }
    if (q.flags.is_clean != c.flags.is_clean) {
        eval.reasons.emplace_back("Clean/censored version mismatch");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }

    // 3. Artist & featured artist matching.
    bool artist_exact = false;
    bool artist_collab_set = false;
    if (!q.core_artist.empty()) {
        if (c.core_artist.empty()) {
            eval.reasons.emplace_back("Candidate missing artist");
            eval.confidence = MatchConfidence::rejected;
            return eval;
        }
        if (q.core_artist == c.core_artist && equal_sets(q.all_artists, c.all_artists)) {
            score += 100;
            artist_exact = true;
            eval.reasons.emplace_back("Exact primary + collaborator artist match (+100)");
        } else if (equal_sets(q.all_artists, c.all_artists)) {
            score += 95;
            artist_collab_set = true;
            eval.reasons.emplace_back("Collaborator/featured artist set match (+95)");
        } else if (q.core_artist == c.core_artist &&
                   q.featured_artists.empty() && !c.featured_artists.empty()) {
            eval.reasons.emplace_back("Candidate includes unrequested featured artist");
            eval.confidence = MatchConfidence::rejected;
            return eval;
        } else if (q.core_artist == c.core_artist &&
                   !q.featured_artists.empty() && c.featured_artists.empty() &&
                   contains_all_elements(q.all_artists, c.all_artists)) {
            // Candidate has primary artist only while query lists featured artists: allow only with tight duration & penalty.
            if (query.duration && candidate.duration &&
                std::chrono::abs(*query.duration - *candidate.duration) <= options.tight_duration_delta) {
                score += 65;
                eval.reasons.emplace_back("Primary artist match with omitted featured credit (+65)");
            } else {
                eval.reasons.emplace_back("Featured artist mismatch without tight duration verification");
                eval.confidence = MatchConfidence::rejected;
                return eval;
            }
        } else if (!q.all_artists.empty() && !c.all_artists.empty() &&
                   q.all_artists.front() == c.all_artists.front() &&
                   starts_with_prefix_token(q.core_artist, c.core_artist) &&
                   equal_sets(q.all_artists, c.all_artists)) {
            score += 90;
            artist_collab_set = true;
            eval.reasons.emplace_back("Primary + collaborator match (+90)");
        } else {
            eval.reasons.emplace_back("Artist mismatch");
            eval.confidence = MatchConfidence::rejected;
            return eval;
        }
    } else {
        eval.reasons.emplace_back("Query omitted artist; cannot verify artist safely");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }

    // 4. Remaster / edition comparison.
    bool remaster_penalized = false;
    if (q.flags.is_remaster != c.flags.is_remaster) {
        if (query.duration && candidate.duration &&
            std::chrono::abs(*query.duration - *candidate.duration) <= options.tight_duration_delta) {
            score -= 8;
            remaster_penalized = true;
            eval.reasons.emplace_back("Remaster vs original studio edition within tight duration (-8)");
        } else {
            eval.reasons.emplace_back("Remaster mismatch without tight duration confirmation");
            eval.confidence = MatchConfidence::rejected;
            return eval;
        }
    } else if (q.flags.is_remaster && c.flags.is_remaster) {
        if (!q.flags.remaster_label.empty() && !c.flags.remaster_label.empty() &&
            q.flags.remaster_label != c.flags.remaster_label) {
            score -= 10;
            remaster_penalized = true;
            eval.reasons.emplace_back("Different remaster year label (-10)");
        } else {
            score += 10;
            eval.reasons.emplace_back("Matching remaster edition (+10)");
        }
    }

    // 5. Duration validation.
    bool tight_duration = false;
    bool moderate_duration_penalty = false;
    if (query.duration && candidate.duration &&
        *query.duration > Timestamp{0} && *candidate.duration > Timestamp{0}) {
        const Timestamp delta = std::chrono::abs(*query.duration - *candidate.duration);
        eval.duration_delta = delta;
        if (delta > options.max_duration_delta) {
            eval.reasons.emplace_back("Duration mismatch exceeds maximum tolerance");
            eval.confidence = MatchConfidence::rejected;
            return eval;
        }
        if (delta <= options.tight_duration_delta) {
            score += 40;
            tight_duration = true;
            eval.reasons.emplace_back("Duration within tight tolerance (+40)");
        } else if (delta <= Timestamp{5000}) {
            score -= 15;
            moderate_duration_penalty = true;
            eval.reasons.emplace_back("Moderate duration delta 2-5s (-15)");
        } else {
            if (q.normalized_album.empty() || q.normalized_album != c.normalized_album) {
                eval.reasons.emplace_back("Large duration delta (>5s) without matching album");
                eval.confidence = MatchConfidence::rejected;
                return eval;
            }
            score -= 40;
            moderate_duration_penalty = true;
            eval.reasons.emplace_back("Large duration delta 5-8s with album match (-40)");
        }
    } else {
        // Missing duration prevents exact confidence.
        eval.reasons.emplace_back("Duration unavailable on query or candidate (+0)");
    }

    // 6. Album bonus / mismatch handling.
    bool album_matched = false;
    if (!q.normalized_album.empty() && !c.normalized_album.empty()) {
        if (q.normalized_album == c.normalized_album) {
            score += 25;
            album_matched = true;
            eval.reasons.emplace_back("Album matches (+25)");
        } else {
            score -= 10;
            eval.reasons.emplace_back("Different album release (-10)");
        }
    }

    // 7. Gentle tie-breaker for richer sync level on equally valid recordings.
    if (candidate.has_word_sync) {
        score += 4;
    } else if (candidate.has_synced) {
        score += 3;
    } else if (candidate.has_plain) {
        score += 1;
    }

    eval.score = score;
    if (score < options.min_accept_score) {
        eval.reasons.emplace_back("Score below minimum acceptance threshold");
        eval.confidence = MatchConfidence::rejected;
        return eval;
    }

    eval.accepted = true;
    if (artist_exact && tight_duration && !remaster_penalized &&
        (album_matched || q.normalized_album.empty())) {
        eval.confidence = MatchConfidence::exact;
    } else if ((artist_exact || artist_collab_set) && !moderate_duration_penalty &&
               (tight_duration || !query.duration.has_value())) {
        eval.confidence = MatchConfidence::high;
    } else {
        eval.confidence = MatchConfidence::medium;
    }
    return eval;
}

SelectionResult select_best_candidate(
    const TrackIdentity& query,
    const std::vector<TrackCandidate>& candidates,
    const MatchOptions& options) {
    SelectionResult result;
    result.diagnostics.candidates_considered = candidates.size();
    if (candidates.empty()) {
        result.diagnostics.summary = "No candidates returned";
        return result;
    }

    struct ScoredEntry {
        std::size_t index{};
        CandidateEvaluation eval;
    };
    std::vector<ScoredEntry> accepted;
    std::vector<ScoredEntry> all_scored;
    all_scored.reserve(candidates.size());

    for (std::size_t i = 0; i < candidates.size(); ++i) {
        auto ev = evaluate_track_match(query, candidates[i], options);
        if (ev.accepted) {
            accepted.push_back(ScoredEntry{i, ev});
        } else {
            ++result.diagnostics.candidates_rejected;
        }
        all_scored.push_back(ScoredEntry{i, std::move(ev)});
    }

    std::sort(
        all_scored.begin(),
        all_scored.end(),
        [](const ScoredEntry& a, const ScoredEntry& b) {
            if (a.eval.accepted != b.eval.accepted) {
                return a.eval.accepted > b.eval.accepted;
            }
            return a.eval.score > b.eval.score;
        });

    const std::size_t diag_count =
        std::min(all_scored.size(), options.max_diagnostics_candidates);
    result.diagnostics.inspected_candidates.reserve(diag_count);
    for (std::size_t i = 0; i < diag_count; ++i) {
        const auto& entry = all_scored[i];
        const auto& c = candidates[entry.index];
        result.diagnostics.inspected_candidates.push_back(CandidateScoreSummary{
            c.id,
            c.title,
            c.artist,
            c.album,
            c.duration,
            entry.eval.score,
            entry.eval.confidence,
            entry.eval.reasons
        });
    }

    if (accepted.empty()) {
        result.diagnostics.confidence = MatchConfidence::rejected;
        result.diagnostics.summary = "All candidates rejected by conservative matching rules";
        return result;
    }

    std::sort(
        accepted.begin(),
        accepted.end(),
        [](const ScoredEntry& a, const ScoredEntry& b) {
            return a.eval.score > b.eval.score;
        });

    const auto& top1 = accepted[0];
    if (accepted.size() >= 2) {
        const auto& top2 = accepted[1];
        if (top1.eval.score - top2.eval.score <= options.ambiguity_margin) {
            const auto& c1 = candidates[top1.index];
            const auto& c2 = candidates[top2.index];
            const bool duration_conflicts =
                c1.duration && c2.duration &&
                std::chrono::abs(*c1.duration - *c2.duration) > Timestamp{3000};
            const bool instrumental_conflicts = (c1.instrumental != c2.instrumental);
            const bool content_conflicts =
                !c1.content_fingerprint.empty() && !c2.content_fingerprint.empty() &&
                c1.content_fingerprint != c2.content_fingerprint;
            const bool unknown_dur_album_conflicts =
                !query.duration.has_value() &&
                normalize_cache_text(c1.album) != normalize_cache_text(c2.album);

            if (instrumental_conflicts || duration_conflicts || content_conflicts ||
                unknown_dur_album_conflicts) {
                result.ambiguous = true;
                result.diagnostics.confidence = MatchConfidence::ambiguous;
                result.diagnostics.summary =
                    "Multiple plausible candidates conflict in duration, content, or release";
                return result;
            }
        }
    }

    result.selected_index = top1.index;
    result.diagnostics.confidence = top1.eval.confidence;
    result.diagnostics.duration_delta = top1.eval.duration_delta;
    result.diagnostics.summary = "Selected highest-scoring confident candidate";
    return result;
}

} // namespace wave::lyrics
