#include "wave/lyrics/timeline.h"

#include <algorithm>
#include <utility>

namespace wave::lyrics {
namespace {

const LyricsDocument& empty_document() noexcept {
    static const LyricsDocument kEmpty{};
    return kEmpty;
}

// Validate once, before using upper_bound. Preserve the provider's original
// segments (including syllables). Never expand a partial annotation over text.
WordTiming inspect_words(const LyricLine& line,std::optional<Timestamp> limit) {
    if (line.words.empty()) return WordTiming::none;
    if (line.explicit_end && (!limit || *line.explicit_end<*limit)) limit=line.explicit_end;
    bool sparse=false;
    std::size_t cursor=0;
    const LyricWord* prior=nullptr;
    auto missing=[](std::string_view text) {
        return text.find_first_not_of(" \t\r\n.,!?;:\"-()")!=std::string_view::npos;
    };
    std::string_view text=line.text;
    for (auto const& w:line.words) {
        if (w.start<line.start || (limit && w.start>=*limit) ||
            (w.explicit_end && (*w.explicit_end<=w.start || (limit && *w.explicit_end>*limit))) ||
            (prior && (prior->start>=w.start || (prior->explicit_end && *prior->explicit_end>w.start))) ||
            !w.text_length || w.text_offset<cursor || w.text_offset>text.size() ||
            w.text_length>text.size()-w.text_offset) return WordTiming::invalid;
        if (missing(text.substr(cursor,w.text_offset-cursor))) sparse=true;
        // An open-ended point followed by a distant group is not a duration.
        if (prior && !prior->explicit_end && w.start-prior->start>=std::chrono::seconds(5)) sparse=true;
        cursor=std::size_t(w.text_offset)+w.text_length;
        prior=&w;
    }
    if (missing(text.substr(cursor)) || (line.words.size()==1 &&
        (!prior->explicit_end || prior->slice(text).find_first_of(" \t")!=text.npos))) sparse=true;
    return sparse?WordTiming::sparse:WordTiming::usable;
}

double compute_progress(Timestamp pos, Timestamp start, Timestamp end) noexcept {
    if (end <= start) {
        return 0.0;
    }
    if (pos <= start) {
        return 0.0;
    }
    if (pos >= end) {
        return 1.0;
    }
    const double num = static_cast<double>((pos - start).count());
    const double den = static_cast<double>((end - start).count());
    return std::clamp(num / den, 0.0, 1.0);
}

std::optional<Timestamp> min_opt(std::optional<Timestamp> a, std::optional<Timestamp> b) noexcept {
    if (!a.has_value()) {
        return b;
    }
    if (!b.has_value()) {
        return a;
    }
    return *a < *b ? a : b;
}

std::optional<Timestamp> to_playback_boundary(
    std::optional<Timestamp> effective_event,
    Timestamp total_offset,
    Timestamp current_pos,
    std::optional<Timestamp> track_duration) noexcept {
    std::optional<Timestamp> boundary;
    if (effective_event.has_value()) {
        const Timestamp raw = saturating_sub(*effective_event, total_offset);
        if (raw > current_pos) {
            boundary = raw;
        }
    }
    if (track_duration.has_value() && *track_duration > current_pos) {
        boundary = min_opt(boundary, track_duration);
    }
    return boundary;
}

} // namespace

LyricsTimeline::LyricsTimeline(LyricsDocument document)
    : doc_(std::make_shared<const LyricsDocument>(std::move(document))) {
    build_index();
}

LyricsTimeline::LyricsTimeline(std::shared_ptr<const LyricsDocument> document)
    : doc_(std::move(document)) {
    build_index();
}

const LyricsDocument& LyricsTimeline::document() const noexcept {
    return doc_ ? *doc_ : empty_document();
}

bool LyricsTimeline::empty() const noexcept {
    return !doc_ || doc_->empty();
}

void LyricsTimeline::build_index() {
    word_timing_.clear();
    group_begin_.clear();
    group_end_.clear();
    prev_non_blank_.clear();
    next_non_blank_from_.clear();

    if (!doc_ || !doc_->is_synced() || doc_->lines.empty()) {
        return;
    }

    const auto& lines = doc_->lines;
    const std::size_t n = lines.size();
    word_timing_.resize(n);
    group_begin_.resize(n);
    group_end_.resize(n);
    prev_non_blank_.resize(n);
    next_non_blank_from_.resize(n);

    for (std::size_t i = 0; i < n;) {
        std::size_t j = i + 1;
        while (j < n && lines[j].start == lines[i].start) {
            ++j;
        }
        for (std::size_t k = i; k < j; ++k) {
            word_timing_[k]=inspect_words(lines[k],j<n?std::optional{lines[j].start}:std::nullopt);
            group_begin_[k] = i;
            group_end_[k] = j;
        }
        i = j;
    }

    std::optional<std::size_t> last_lyric;
    for (std::size_t i = 0; i < n; ++i) {
        prev_non_blank_[i] = last_lyric;
        if (!lines[i].is_instrumental()) {
            last_lyric = i;
        }
    }

    std::optional<std::size_t> next_lyric;
    for (std::size_t rev = n; rev > 0; --rev) {
        const std::size_t i = rev - 1;
        if (!lines[i].is_instrumental()) {
            next_lyric = i;
        }
        next_non_blank_from_[i] = next_lyric;
    }
}

TimelineSnapshot LyricsTimeline::build_snapshot_for_index(
    std::size_t idx,
    Timestamp clamped_pos,
    Timestamp total_offset,
    Timestamp effective_pos,
    std::optional<Timestamp> track_duration) const noexcept {
    TimelineSnapshot snap;
    snap.playback_position = clamped_pos;
    snap.total_offset = total_offset;
    snap.effective_position = effective_pos;

    const auto& lines = doc_->lines;
    const std::size_t n = lines.size();
    const std::size_t g_begin = group_begin_[idx];
    const std::size_t g_end = group_end_[idx];
    const LyricLine& active = lines[idx];

    if (active.is_instrumental()) {
        if (g_end >= n) {
            snap.phase = PlaybackPhase::after_last_line;
            snap.previous_line_index = prev_non_blank_[g_begin];
            snap.active_instrumental = InstrumentalInterval{
                active.start,
                std::nullopt,
                InstrumentalKind::outro,
                idx
            };
            return snap;
        }
        snap.phase = PlaybackPhase::instrumental;
        snap.previous_line_index = prev_non_blank_[g_begin];
        snap.next_line_index = next_non_blank_from_[g_end];
        const Timestamp end_ts = lines[g_end].start;
        snap.active_instrumental = InstrumentalInterval{
            active.start,
            end_ts,
            InstrumentalKind::explicit_break,
            idx
        };
        snap.line_progress = compute_progress(effective_pos, active.start, end_ts);
        snap.next_boundary = to_playback_boundary(end_ts, total_offset, clamped_pos, track_duration);
        return snap;
    }

    if (g_end < n && active.explicit_end && *active.explicit_end > active.start &&
        effective_pos >= *active.explicit_end) {
        snap.phase = PlaybackPhase::gap;
        snap.previous_line_index = idx;
        snap.next_line_index = next_non_blank_from_[g_end];
        snap.next_boundary = to_playback_boundary(lines[g_end].start, total_offset, clamped_pos, track_duration);
        return snap;
    }
    // Last cue with an explicit end timestamp transitions to after_last_line once passed.
    if (g_end >= n && active.explicit_end.has_value() && effective_pos >= *active.explicit_end) {
        snap.phase = PlaybackPhase::after_last_line;
        snap.previous_line_index = idx;
        return snap;
    }

    snap.phase = PlaybackPhase::active_line;
    snap.current_line_index = idx;
    snap.coincident_lines = LineRange{g_begin, g_end};
    snap.previous_line_index = prev_non_blank_[g_begin];
    if (g_end < n) {
        snap.next_line_index = next_non_blank_from_[g_end];
    }

    std::optional<Timestamp> next_line_start;
    if (g_end < n) {
        next_line_start = lines[g_end].start;
    }

    std::optional<Timestamp> valid_explicit_end;
    if (active.explicit_end.has_value() && *active.explicit_end > active.start) {
        valid_explicit_end = active.explicit_end;
    }

    std::optional<Timestamp> effective_line_end;
    if (valid_explicit_end.has_value() && next_line_start.has_value()) {
        effective_line_end = std::min(*valid_explicit_end, *next_line_start);
    } else if (valid_explicit_end.has_value()) {
        effective_line_end = valid_explicit_end;
    } else if (next_line_start.has_value()) {
        effective_line_end = next_line_start;
    } else if (track_duration.has_value() && *track_duration > Timestamp{0}) {
        const Timestamp eff_track_end = saturating_add(*track_duration, total_offset);
        if (eff_track_end > active.start) {
            effective_line_end = eff_track_end;
        }
    }

    if (effective_line_end.has_value()) {
        snap.line_progress = compute_progress(effective_pos, active.start, *effective_line_end);
    }

    std::optional<Timestamp> next_effective_event = next_line_start;
    if (valid_explicit_end.has_value() && *valid_explicit_end > effective_pos) {
        next_effective_event = min_opt(next_effective_event, valid_explicit_end);
    }

    snap.word_timing=word_timing_[idx];
    if (snap.word_timing==WordTiming::usable) {
        const auto& words = active.words;
        const auto wit = std::upper_bound(
            words.begin(),
            words.end(),
            effective_pos,
            [](Timestamp t, const LyricWord& w) noexcept { return t < w.start; });

        if (wit == words.begin()) {
            if (words.front().start > effective_pos) {
                next_effective_event = min_opt(next_effective_event, words.front().start);
            }
        } else {
            const std::size_t widx = static_cast<std::size_t>((wit - words.begin()) - 1);
            const LyricWord& word = words[widx];

            std::optional<Timestamp> word_end;
            if (word.explicit_end.has_value() && *word.explicit_end >= word.start) {
                word_end = word.explicit_end;
            } else if (widx + 1 < words.size()) {
                word_end = words[widx + 1].start;
            } else {
                word_end = effective_line_end;
            }

            if (word.explicit_end.has_value() && effective_pos >= *word.explicit_end) {
                // Past an explicit word end (inter-word gap or post-singing tail).
                if (widx + 1 < words.size()) {
                    next_effective_event = min_opt(next_effective_event, words[widx + 1].start);
                }
            } else if (!word_end || (!word.explicit_end && widx+1==words.size() &&
                       *word_end-word.start>=std::chrono::seconds(5))) {
                // No reliable release point for the final word.
                snap.word_timing=WordTiming::sparse;
            } else {
                snap.active_word_index = widx;
                if (word_end.has_value()) {
                    snap.word_progress = compute_progress(effective_pos, word.start, *word_end);
                    if (*word_end > effective_pos) {
                        next_effective_event = min_opt(next_effective_event, word_end);
                    }
                }
                if (widx + 1 < words.size() && words[widx + 1].start > effective_pos) {
                    next_effective_event = min_opt(next_effective_event, words[widx + 1].start);
                }
            }
        }
    }

    snap.next_boundary = to_playback_boundary(
        next_effective_event,
        total_offset,
        clamped_pos,
        track_duration);
    return snap;
}

TimelineSnapshot LyricsTimeline::query(
    Timestamp playback_position,
    Timestamp manual_offset,
    std::optional<Timestamp> track_duration) const noexcept {
    TimelineSnapshot snap;
    const Timestamp clamped_pos = std::max(Timestamp{0}, playback_position);
    snap.playback_position = clamped_pos;

    if (!doc_ || doc_->empty()) {
        snap.phase = PlaybackPhase::empty;
        return snap;
    }

    const Timestamp total_offset = saturating_add(doc_->tag_offset(), manual_offset);
    const Timestamp effective_pos = saturating_add(clamped_pos, total_offset);
    snap.total_offset = total_offset;
    snap.effective_position = effective_pos;

    if (!doc_->is_synced()) {
        snap.phase = PlaybackPhase::plain_only;
        return snap;
    }

    const auto& lines = doc_->lines;
    const std::optional<Timestamp> valid_duration =
        (track_duration.has_value() && *track_duration > Timestamp{0})
            ? track_duration
            : std::nullopt;

    if (valid_duration.has_value() && clamped_pos >= *valid_duration) {
        snap.phase = PlaybackPhase::after_last_line;
        if (!lines.empty()) {
            const std::size_t last = lines.size() - 1;
            snap.previous_line_index =
                lines[last].is_instrumental() ? prev_non_blank_[last] : std::optional<std::size_t>{last};
        }
        return snap;
    }

    if (effective_pos < lines.front().start) {
        snap.phase = PlaybackPhase::before_first_line;
        snap.next_line_index = next_non_blank_from_[0];
        if (!doc_->instrumental_intervals.empty() &&
            doc_->instrumental_intervals.front().kind == InstrumentalKind::intro) {
            snap.active_instrumental = doc_->instrumental_intervals.front();
        }
        snap.next_boundary = to_playback_boundary(
            lines.front().start,
            total_offset,
            clamped_pos,
            valid_duration);
        return snap;
    }

    const auto it = std::upper_bound(
        lines.begin(),
        lines.end(),
        effective_pos,
        [](Timestamp t, const LyricLine& l) noexcept { return t < l.start; });
    const std::size_t idx = static_cast<std::size_t>((it - lines.begin()) - 1);

    return build_snapshot_for_index(idx, clamped_pos, total_offset, effective_pos, valid_duration);
}

TimelineSnapshot LyricsTimeline::query_seconds(
    double playback_seconds,
    Timestamp manual_offset,
    std::optional<double> track_duration_seconds) const noexcept {
    const Timestamp pos = seconds_to_timestamp(playback_seconds);
    std::optional<Timestamp> dur;
    if (track_duration_seconds.has_value()) {
        dur = try_seconds_to_timestamp(*track_duration_seconds);
    }
    return query(pos, manual_offset, dur);
}

LyricsSynchronizer::LyricsSynchronizer(std::shared_ptr<const LyricsTimeline> timeline)
    : timeline_(std::move(timeline)) {}

LyricsSynchronizer::LyricsSynchronizer(LyricsDocument document)
    : timeline_(std::make_shared<const LyricsTimeline>(std::move(document))) {}

void LyricsSynchronizer::set_timeline(std::shared_ptr<const LyricsTimeline> timeline) {
    timeline_ = std::move(timeline);
    hint_index_ = 0;
}

void LyricsSynchronizer::set_document(LyricsDocument document) {
    timeline_ = std::make_shared<const LyricsTimeline>(std::move(document));
    hint_index_ = 0;
}

void LyricsSynchronizer::clear() noexcept {
    timeline_.reset();
    hint_index_ = 0;
}

TimelineSnapshot LyricsSynchronizer::update(Timestamp playback_position) noexcept {
    if (!timeline_ || timeline_->empty()) {
        TimelineSnapshot empty_snap;
        empty_snap.playback_position = std::max(Timestamp{0}, playback_position);
        return empty_snap;
    }

    const auto& doc = timeline_->document();
    if (!doc.is_synced()) {
        return timeline_->query(playback_position, manual_offset_, track_duration_);
    }

    const Timestamp clamped_pos = std::max(Timestamp{0}, playback_position);
    const std::optional<Timestamp> valid_duration =
        (track_duration_.has_value() && *track_duration_ > Timestamp{0})
            ? track_duration_
            : std::nullopt;

    if (valid_duration.has_value() && clamped_pos >= *valid_duration) {
        return timeline_->query(clamped_pos, manual_offset_, valid_duration);
    }

    const Timestamp total_offset = saturating_add(doc.tag_offset(), manual_offset_);
    const Timestamp effective_pos = saturating_add(clamped_pos, total_offset);
    const auto& lines = doc.lines;
    const std::size_t n = lines.size();

    if (effective_pos < lines.front().start) {
        hint_index_ = 0;
        return timeline_->query(clamped_pos, manual_offset_, valid_duration);
    }

    if (hint_index_ < n) {
        const std::size_t g_end = timeline_->group_end_[hint_index_];
        const std::size_t cand = g_end - 1;
        if (lines[cand].start <= effective_pos) {
            if (g_end >= n || effective_pos < lines[g_end].start) {
                hint_index_ = cand;
                return timeline_->build_snapshot_for_index(
                    cand, clamped_pos, total_offset, effective_pos, valid_duration);
            }
            // Fast path for advancing cleanly to the next line.
            const std::size_t g2_end = timeline_->group_end_[g_end];
            const std::size_t cand2 = g2_end - 1;
            if (lines[cand2].start <= effective_pos &&
                (g2_end >= n || effective_pos < lines[g2_end].start)) {
                hint_index_ = cand2;
                return timeline_->build_snapshot_for_index(
                    cand2, clamped_pos, total_offset, effective_pos, valid_duration);
            }
        }
    }

    // Fallback binary search on arbitrary forward jumps or backward seeks.
    const auto it = std::upper_bound(
        lines.begin(),
        lines.end(),
        effective_pos,
        [](Timestamp t, const LyricLine& l) noexcept { return t < l.start; });
    const std::size_t idx = static_cast<std::size_t>((it - lines.begin()) - 1);
    hint_index_ = idx;
    return timeline_->build_snapshot_for_index(
        idx, clamped_pos, total_offset, effective_pos, valid_duration);
}

TimelineSnapshot LyricsSynchronizer::update_seconds(double playback_seconds) noexcept {
    return update(seconds_to_timestamp(playback_seconds));
}

} // namespace wave::lyrics
