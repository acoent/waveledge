#include "wave/lyrics/local_provider.h"
#include "wave/lyrics/matching.h"
#include "wave/lyrics/parser.h"

#include <algorithm>
#include <array>
#include <fstream>
#include <system_error>
#include <vector>

namespace wave::lyrics {
namespace {

bool is_invalid_windows_filename_char(unsigned char c) noexcept {
    if (c < 0x20u) {
        return true;
    }
    switch (c) {
    case '<':
    case '>':
    case ':':
    case '"':
    case '/':
    case '\\':
    case '|':
    case '?':
    case '*':
        return true;
    default:
        return false;
    }
}

std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path path_from_utf8(std::string_view utf8) {
    const std::u16string u16 = utf8_to_utf16(utf8);
    return std::filesystem::path(u16);
}

bool ascii_iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
        const char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

bool embedded_artist_compatible(std::string_view query_artist, std::string_view file_artist) {
    if (query_artist.empty() || file_artist.empty()) {
        return true;
    }
    const auto q = analyze_track_metadata("t", query_artist, "");
    const auto f = analyze_track_metadata("t", file_artist, "");
    if (q.core_artist == f.core_artist) {
        return true;
    }
    if (!q.all_artists.empty() && !f.all_artists.empty() &&
        q.all_artists.front() == f.all_artists.front()) {
        return true;
    }
    return false;
}

} // namespace

std::string sanitize_filename_component(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    std::string clean = sanitize_utf8(utf8);
    std::string out;
    out.reserve(clean.size());
    for (unsigned char c : clean) {
        if (is_invalid_windows_filename_char(c)) {
            out.push_back('_');
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) {
        out.erase(out.begin());
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) {
        out.pop_back();
    }
    if (out == "." || out == "..") {
        return {};
    }
    // Guard Windows reserved device names (CON, PRN, AUX, NUL, COM1..9, LPT1..9).
    static constexpr std::array<std::string_view, 22> kReserved = {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"
    };
    for (auto r : kReserved) {
        if (ascii_iequals(out, r)) {
            out.insert(out.begin(), '_');
            break;
        }
    }
    return out;
}

LocalLyricsProvider::LocalLyricsProvider(LocalProviderConfig config)
    : config_(std::move(config)) {}

LyricsResult LocalLyricsProvider::load_specific_file(
    const std::filesystem::path& path,
    const LyricsRequest& request,
    ProviderKind source_kind,
    bool check_embedded_artist,
    std::stop_token stop) const {
    LyricsResult out;
    out.requested_track = request.track;
    out.provider = source_kind;
    out.provider_name = std::string{name()};
    out.source_id = path_to_utf8(path);

    if (stop.stop_requested()) {
        out.status = LyricsStatus::cancelled;
        out.error = {ErrorCode::cancelled, 0, std::nullopt, "Local lookup cancelled"};
        return out;
    }

    std::error_code ec;
    const auto st = std::filesystem::status(path, ec);
    if (ec) {
        if (ec == std::errc::no_such_file_or_directory) {
            out.status = LyricsStatus::not_found;
            out.error = {ErrorCode::file_not_found, 0, std::nullopt, "Local lyrics file not found"};
        } else if (ec == std::errc::permission_denied) {
            out.status = LyricsStatus::provider_unavailable;
            out.error = {ErrorCode::file_access_denied, 0, std::nullopt, "Local lyrics access denied"};
        } else {
            out.status = LyricsStatus::provider_unavailable;
            out.error = {ErrorCode::file_access_denied, 0, std::nullopt, ec.message()};
        }
        return out;
    }

    if (!std::filesystem::is_regular_file(st)) {
        out.status = LyricsStatus::not_found;
        out.error = {ErrorCode::file_not_found, 0, std::nullopt, "Path is not a regular file"};
        return out;
    }

    const std::uintmax_t sz = std::filesystem::file_size(path, ec);
    if (ec) {
        out.status = LyricsStatus::provider_unavailable;
        out.error = {ErrorCode::file_access_denied, 0, std::nullopt, ec.message()};
        return out;
    }
    if (sz > config_.max_file_bytes) {
        out.status = LyricsStatus::provider_unavailable;
        out.error = {
            ErrorCode::file_too_large,
            0,
            std::nullopt,
            "Local lyrics file exceeds maximum size limit"
        };
        return out;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        out.status = LyricsStatus::provider_unavailable;
        out.error = {ErrorCode::file_access_denied, 0, std::nullopt, "Failed to open local lyrics file"};
        return out;
    }

    std::string contents;
    contents.reserve(static_cast<std::size_t>(std::min<std::uintmax_t>(sz, config_.max_file_bytes)));
    std::array<char, 8192> chunk{};
    while (file) {
        if (stop.stop_requested()) {
            out.status = LyricsStatus::cancelled;
            out.error = {ErrorCode::cancelled, 0, std::nullopt, "Local file read cancelled"};
            return out;
        }
        file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const auto got = static_cast<std::size_t>(file.gcount());
        if (got == 0) {
            break;
        }
        if (contents.size() + got > config_.max_file_bytes) {
            out.status = LyricsStatus::provider_unavailable;
            out.error = {
                ErrorCode::file_too_large,
                0,
                std::nullopt,
                "Local lyrics file grew past maximum size limit while reading"
            };
            return out;
        }
        contents.append(chunk.data(), got);
    }

    if (file.bad()) {
        out.status = LyricsStatus::provider_unavailable;
        out.error = {ErrorCode::file_access_denied, 0, std::nullopt, "I/O error while reading local file"};
        return out;
    }

    ParseOptions popts = config_.parse_options;
    popts.limits.max_input_bytes = std::min(popts.limits.max_input_bytes, config_.max_file_bytes);

    const std::string ext = path_to_utf8(path.extension());
    ParseResult parsed = ascii_iequals(ext, ".txt")
                             ? parse_plain(contents, popts)
                             : parse_lrc(contents, popts);

    out.parse_diagnostics = std::move(parsed.diagnostics);

    if (check_embedded_artist &&
        !embedded_artist_compatible(request.track.artist, parsed.document.metadata.artist)) {
        out.status = LyricsStatus::not_found;
        out.match.confidence = MatchConfidence::rejected;
        out.match.summary = "Local title-only file rejected due to embedded [ar:] mismatch";
        return out;
    }

    if (parsed.document.empty()) {
        out.status = LyricsStatus::not_found;
        out.match.confidence = MatchConfidence::none;
        out.match.summary = "Local lyrics file contained no usable lyrics";
        return out;
    }

    if (parsed.document.is_synced()) {
        out.status = LyricsStatus::synced;
    } else if (request.allow_plain_fallback) {
        out.status = LyricsStatus::plain;
    } else {
        out.status = LyricsStatus::not_found;
        out.match.confidence = MatchConfidence::rejected;
        out.match.summary = "Local file had plain lyrics only while plain fallback is disabled";
        return out;
    }

    out.document = std::make_shared<const LyricsDocument>(std::move(parsed.document));
    out.match.confidence = (source_kind == ProviderKind::local_file)
                               ? MatchConfidence::exact
                               : MatchConfidence::high;
    out.match.candidates_considered = 1;
    out.match.summary = (source_kind == ProviderKind::local_file)
                            ? "Loaded user-selected local lyrics file"
                            : "Matched local lyrics file in configured directory";
    return out;
}

LyricsResult LocalLyricsProvider::fetch(
    const LyricsRequest& request,
    std::stop_token stop) {
    if (stop.stop_requested()) {
        LyricsResult cancelled;
        cancelled.requested_track = request.track;
        cancelled.provider = kind();
        cancelled.provider_name = std::string{name()};
        cancelled.status = LyricsStatus::cancelled;
        cancelled.error = {ErrorCode::cancelled, 0, std::nullopt, "Request cancelled"};
        return cancelled;
    }

    if (!request.directory.empty() && config_.lyrics_directory != request.directory) {
        auto scoped = config_;
        scoped.lyrics_directory = request.directory;
        return LocalLyricsProvider(std::move(scoped)).fetch(request, stop);
    }
    // 1. User-selected explicit local file override.
    if (request.track.explicit_local_file.has_value()) {
        return load_specific_file(
            *request.track.explicit_local_file,
            request,
            ProviderKind::local_file,
            false,
            stop);
    }

    // 2. Non-recursive deterministic lookup inside an explicitly configured directory.
    if (!config_.lyrics_directory.has_value() || config_.lyrics_directory->empty()) {
        LyricsResult miss;
        miss.requested_track = request.track;
        miss.provider = ProviderKind::local_directory;
        miss.provider_name = std::string{name()};
        miss.status = LyricsStatus::not_found;
        return miss;
    }

    std::error_code dir_ec;
    if (!std::filesystem::is_directory(*config_.lyrics_directory, dir_ec)) {
        LyricsResult unavailable;
        unavailable.requested_track = request.track;
        unavailable.provider = ProviderKind::local_directory;
        unavailable.provider_name = std::string{name()};
        if (dir_ec == std::errc::no_such_file_or_directory || !dir_ec) {
            unavailable.status = LyricsStatus::not_found;
            unavailable.error = {
                ErrorCode::file_not_found,
                0,
                std::nullopt,
                "Configured local lyrics directory does not exist"
            };
        } else {
            unavailable.status = LyricsStatus::provider_unavailable;
            unavailable.error = {
                ErrorCode::file_access_denied,
                0,
                std::nullopt,
                dir_ec.message()
            };
        }
        return unavailable;
    }

    const std::string safe_title = sanitize_filename_component(request.track.title);
    const std::string safe_artist = sanitize_filename_component(request.track.artist);
    if (safe_title.empty()) {
        LyricsResult miss;
        miss.requested_track = request.track;
        miss.provider = ProviderKind::local_directory;
        miss.provider_name = std::string{name()};
        miss.status = LyricsStatus::not_found;
        miss.error = {ErrorCode::invalid_request, 0, std::nullopt, "Track title is empty"};
        return miss;
    }

    struct CandidatePath {
        std::filesystem::path path;
        bool check_artist{};
    };
    std::vector<CandidatePath> candidates;
    auto add_candidate = [&](std::string_view filename, bool check_artist) {
        if (filename.empty()) {
            return;
        }
        const std::filesystem::path full = *config_.lyrics_directory / path_from_utf8(filename);
        for (const auto& existing : candidates) {
            if (existing.path == full) {
                return;
            }
        }
        candidates.push_back(CandidatePath{full, check_artist});
    };

    if (!safe_artist.empty()) {
        add_candidate(safe_artist + " - " + safe_title + ".lrc", false);
        add_candidate(safe_title + " - " + safe_artist + ".lrc", false);
    }
    add_candidate(safe_title + ".lrc", config_.verify_embedded_artist_on_title_only && !safe_artist.empty());

    if (config_.allow_plain_txt_fallback && request.allow_plain_fallback) {
        if (!safe_artist.empty()) {
            add_candidate(safe_artist + " - " + safe_title + ".txt", false);
            add_candidate(safe_title + " - " + safe_artist + ".txt", false);
        }
        add_candidate(safe_title + ".txt", false);
    }

    LyricsResult last_error;
    bool had_non_missing_error = false;
    LyricsResult last_rejected;
    bool had_rejected = false;
    for (const auto& cand : candidates) {
        if (stop.stop_requested()) {
            LyricsResult cancelled;
            cancelled.requested_track = request.track;
            cancelled.provider = ProviderKind::local_directory;
            cancelled.provider_name = std::string{name()};
            cancelled.status = LyricsStatus::cancelled;
            cancelled.error = {ErrorCode::cancelled, 0, std::nullopt, "Request cancelled"};
            return cancelled;
        }

        LyricsResult res = load_specific_file(
            cand.path,
            request,
            ProviderKind::local_directory,
            cand.check_artist,
            stop);
        if (res.status == LyricsStatus::cancelled || res.has_lyrics()) {
            return res;
        }
        if (res.status == LyricsStatus::provider_unavailable && !had_non_missing_error) {
            last_error = std::move(res);
            had_non_missing_error = true;
        } else if (res.match.confidence == MatchConfidence::rejected && !had_rejected) {
            last_rejected = std::move(res);
            had_rejected = true;
        }
    }

    if (had_non_missing_error) {
        return last_error;
    }
    if (had_rejected) {
        return last_rejected;
    }

    LyricsResult miss;
    miss.requested_track = request.track;
    miss.provider = ProviderKind::local_directory;
    miss.provider_name = std::string{name()};
    miss.status = LyricsStatus::not_found;
    miss.match.summary = "No matching local lyrics file found in configured directory";
    return miss;
}

} // namespace wave::lyrics
