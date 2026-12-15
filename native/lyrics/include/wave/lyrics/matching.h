#pragma once

#include "wave/lyrics/provider.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wave::lyrics {

/// Structured recording/version flags extracted conservatively without erasing meaning.
struct VersionFlags {
    bool is_live{};
    bool is_remix{};
    bool is_acoustic{};
    bool is_instrumental{};
    bool is_radio_edit{};
    bool is_demo{};
    bool is_remaster{};
    bool is_explicit{};
    bool is_clean{};
    bool is_cover{};
    bool is_sped_up_slowed{};
    bool is_re_recording{};
    std::string remaster_label;  // e.g. "2011" if a specific remaster year was specified
    std::string language_tag;    // e.g. "japanese", "english" if specified as a version tag
};

struct ParsedMetadata {
    std::string core_title;
    std::string core_artist;
    std::string normalized_album;
    std::vector<std::string> all_artists; // Primary + featured/collaborating artists (lowercased)
    std::vector<std::string> featured_artists;
    VersionFlags flags{};
};

struct TrackCandidate {
    std::string id;
    std::string title;
    std::string artist;
    std::string album;
    std::optional<Timestamp> duration;
    bool instrumental{};
    bool has_word_sync{};
    bool has_synced{};
    bool has_plain{};
    std::string content_fingerprint; // Optional fingerprint used to distinguish ambiguous vs duplicate records
};

struct MatchOptions {
    Timestamp tight_duration_delta = Timestamp{2000};
    Timestamp max_duration_delta = Timestamp{8000};
    int min_accept_score = 150;
    int ambiguity_margin = 12;
    bool allow_plain_fallback{true};
    std::size_t max_diagnostics_candidates = 5;
};

struct CandidateEvaluation {
    bool accepted{};
    int score{};
    MatchConfidence confidence{MatchConfidence::none};
    std::optional<Timestamp> duration_delta;
    std::vector<std::string> reasons;
};

struct SelectionResult {
    std::optional<std::size_t> selected_index;
    bool ambiguous{};
    MatchDiagnostics diagnostics;
};

/// Normalizes metadata conservatively while extracting version flags and featured artists.
[[nodiscard]] ParsedMetadata analyze_track_metadata(
    std::string_view title,
    std::string_view artist,
    std::string_view album);

/// Produces a stable cache key component that preserves version distinctions.
[[nodiscard]] std::string normalize_cache_text(std::string_view utf8);

/// Evaluates a single candidate against the requested TrackIdentity.
[[nodiscard]] CandidateEvaluation evaluate_track_match(
    const TrackIdentity& query,
    const TrackCandidate& candidate,
    const MatchOptions& options = {});

/// Selects a single confident winner from candidates, or rejects / flags ambiguity.
[[nodiscard]] SelectionResult select_best_candidate(
    const TrackIdentity& query,
    const std::vector<TrackCandidate>& candidates,
    const MatchOptions& options = {});

} // namespace wave::lyrics
