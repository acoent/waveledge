#pragma once

#include "wave/lyrics/types.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace wave::lyrics {

/// Track identity passed by the application core for lyrics retrieval and stale-response validation.
struct TrackIdentity {
    std::uint64_t session_id{};  // Active media session generation
    std::uint64_t track_nonce{}; // Caller-assigned monotonic track revision
    std::string title;           // UTF-8 track title
    std::string artist;          // UTF-8 artist name(s)
    std::string album;           // UTF-8 album title (optional)
    std::optional<Timestamp> duration; // Known track duration
    std::optional<std::filesystem::path> explicit_local_file; // User-selected .lrc file path
};

enum class LyricsStatus {
    synced,
    plain,
    instrumental,
    not_found,
    ambiguous,
    provider_unavailable,
    rate_limited,
    cancelled
};

enum class MatchConfidence {
    none,
    exact,
    high,
    medium,
    ambiguous,
    rejected
};

enum class ProviderKind {
    none,
    local_file,
    local_directory,
    lrclib,
    cache
};

enum class ErrorCode {
    none,
    disabled,
    invalid_request,
    file_not_found,
    file_access_denied,
    file_too_large,
    network_unavailable,
    tls_error,
    timeout,
    http_error,
    rate_limited,
    malformed_response,
    response_too_large,
    cancelled
};

struct ProviderError {
    ErrorCode code{ErrorCode::none};
    int http_status{};
    std::optional<std::chrono::seconds> retry_after;
    std::string message;
};

struct CandidateScoreSummary {
    std::string provider_record_id;
    std::string title;
    std::string artist;
    std::string album;
    std::optional<Timestamp> duration;
    int score{};
    MatchConfidence confidence{MatchConfidence::none};
    std::vector<std::string> reasons;
};

struct MatchDiagnostics {
    MatchConfidence confidence{MatchConfidence::none};
    std::size_t candidates_considered{};
    std::size_t candidates_rejected{};
    std::optional<Timestamp> duration_delta;
    std::vector<CandidateScoreSummary> inspected_candidates;
    std::string summary;
};

struct LyricsRequest {
    TrackIdentity track;
    bool allow_plain_fallback{true};
    bool allow_search_fallback{true};
    std::chrono::milliseconds timeout{5000};
    std::filesystem::path directory; // immutable per-request local scope
};

struct LyricsResult {
    LyricsStatus status{LyricsStatus::not_found};
    TrackIdentity requested_track;
    ProviderKind provider{ProviderKind::none};
    std::string provider_name;
    std::string source_id;
    bool from_cache{};
    std::shared_ptr<const LyricsDocument> document;
    std::vector<ParseDiagnostic> parse_diagnostics;
    MatchDiagnostics match;
    ProviderError error;

    [[nodiscard]] bool has_lyrics() const noexcept {
        return (status == LyricsStatus::synced || status == LyricsStatus::plain) &&
               document && !document->empty();
    }
};

/// Lightweight provider interface supporting local files, online APIs, and future extensions.
class ILyricsProvider {
public:
    virtual ~ILyricsProvider() = default;

    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual ProviderKind kind() const noexcept = 0;
    [[nodiscard]] virtual bool is_online() const noexcept = 0;

    [[nodiscard]] virtual LyricsResult fetch(
        const LyricsRequest& request,
        std::stop_token stop) = 0;
};

} // namespace wave::lyrics
