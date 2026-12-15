#pragma once

#include "wave/lyrics/types.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

namespace wave::lyrics {

enum class PlaybackPhase {
    empty,
    plain_only,
    before_first_line,
    active_line,
    gap,
    instrumental,
    after_last_line
};

struct LineRange {
    std::size_t begin{};
    std::size_t end{};

    [[nodiscard]] bool empty() const noexcept { return begin >= end; }
    [[nodiscard]] std::size_t size() const noexcept { return end > begin ? end - begin : 0; }
};

enum class WordTiming { none, usable, sparse, invalid };

struct TimelineSnapshot {
    WordTiming word_timing{WordTiming::none};
    PlaybackPhase phase{PlaybackPhase::empty};
    Timestamp playback_position{};
    Timestamp total_offset{};
    Timestamp effective_position{};

    std::optional<std::size_t> current_line_index;
    LineRange coincident_lines{};
    std::optional<std::size_t> previous_line_index;
    std::optional<std::size_t> next_line_index;

    std::optional<std::size_t> active_word_index;
    double line_progress{0.0};
    double word_progress{0.0};

    std::optional<InstrumentalInterval> active_instrumental;
    std::optional<Timestamp> next_boundary; // Playback position (ms) of next state/word/line change
};

/// Immutable, thread-safe lyrics timeline supporting O(log N) deterministic queries.
class LyricsTimeline {
public:
    LyricsTimeline() = default;
    explicit LyricsTimeline(LyricsDocument document);
    explicit LyricsTimeline(std::shared_ptr<const LyricsDocument> document);

    [[nodiscard]] const LyricsDocument& document() const noexcept;
    [[nodiscard]] std::shared_ptr<const LyricsDocument> document_ptr() const noexcept { return doc_; }
    [[nodiscard]] bool empty() const noexcept;

    /// Pure deterministic query for any playback position (supports arbitrary forward/backward seeks).
    [[nodiscard]] TimelineSnapshot query(
        Timestamp playback_position,
        Timestamp manual_offset = Timestamp{0},
        std::optional<Timestamp> track_duration = std::nullopt) const noexcept;

    /// Convenience overload accepting seconds from application playback clocks (e.g. wave::PlaybackClock).
    [[nodiscard]] TimelineSnapshot query_seconds(
        double playback_seconds,
        Timestamp manual_offset = Timestamp{0},
        std::optional<double> track_duration_seconds = std::nullopt) const noexcept;

private:
    friend class LyricsSynchronizer;

    std::shared_ptr<const LyricsDocument> doc_;
    std::vector<WordTiming> word_timing_;
    std::vector<std::size_t> group_begin_;
    std::vector<std::size_t> group_end_;
    std::vector<std::optional<std::size_t>> prev_non_blank_;
    std::vector<std::optional<std::size_t>> next_non_blank_from_;

    void build_index();
    [[nodiscard]] TimelineSnapshot build_snapshot_for_index(
        std::size_t idx,
        Timestamp clamped_pos,
        Timestamp total_offset,
        Timestamp effective_pos,
        std::optional<Timestamp> track_duration) const noexcept;
};

/// Stateful synchronization cursor with O(1) steady-playback fast path and O(log N) seek fallback.
/// Owns no clock, thread, or timer; driven purely by application playback positions.
class LyricsSynchronizer {
public:
    LyricsSynchronizer() = default;
    explicit LyricsSynchronizer(std::shared_ptr<const LyricsTimeline> timeline);
    explicit LyricsSynchronizer(LyricsDocument document);

    void set_timeline(std::shared_ptr<const LyricsTimeline> timeline);
    void set_document(LyricsDocument document);
    void clear() noexcept;

    void set_manual_offset(Timestamp offset) noexcept { manual_offset_ = offset; }
    void adjust_manual_offset(Timestamp delta) noexcept {
        manual_offset_ = saturating_add(manual_offset_, delta);
    }
    [[nodiscard]] Timestamp manual_offset() const noexcept { return manual_offset_; }

    void set_track_duration(std::optional<Timestamp> duration) noexcept {
        track_duration_ = duration;
    }
    [[nodiscard]] std::optional<Timestamp> track_duration() const noexcept {
        return track_duration_;
    }

    void reset_cursor() noexcept { hint_index_ = 0; }

    [[nodiscard]] std::shared_ptr<const LyricsTimeline> timeline() const noexcept {
        return timeline_;
    }

    [[nodiscard]] TimelineSnapshot update(Timestamp playback_position) noexcept;
    [[nodiscard]] TimelineSnapshot update_seconds(double playback_seconds) noexcept;

private:
    std::shared_ptr<const LyricsTimeline> timeline_;
    Timestamp manual_offset_{0};
    std::optional<Timestamp> track_duration_;
    std::size_t hint_index_{0};
};

} // namespace wave::lyrics
