#include "wave/lyrics/lyrics.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace wave::lyrics;
using namespace std::chrono_literals;

bool has_diagnostic(const ParseResult& r, DiagnosticCode code) {
    for (const auto& d : r.diagnostics) {
        if (d.code == code) {
            return true;
        }
    }
    return false;
}

void assert_snapshots_equal(const TimelineSnapshot& a, const TimelineSnapshot& b) {
    assert(a.phase == b.phase);
    assert(a.playback_position == b.playback_position);
    assert(a.total_offset == b.total_offset);
    assert(a.effective_position == b.effective_position);
    assert(a.current_line_index == b.current_line_index);
    assert(a.coincident_lines.begin == b.coincident_lines.begin);
    assert(a.coincident_lines.end == b.coincident_lines.end);
    assert(a.previous_line_index == b.previous_line_index);
    assert(a.next_line_index == b.next_line_index);
    assert(a.active_word_index == b.active_word_index);
    assert(std::abs(a.line_progress - b.line_progress) < 1e-12);
    assert(std::abs(a.word_progress - b.word_progress) < 1e-12);
    assert(a.active_instrumental.has_value() == b.active_instrumental.has_value());
    if (a.active_instrumental && b.active_instrumental) {
        assert(a.active_instrumental->start == b.active_instrumental->start);
        assert(a.active_instrumental->end == b.active_instrumental->end);
        assert(a.active_instrumental->kind == b.active_instrumental->kind);
        assert(a.active_instrumental->line_index == b.active_instrumental->line_index);
    }
    assert(a.next_boundary == b.next_boundary);
}

void test_standard_and_millisecond_timestamps() {
    const std::string lrc =
        "[00:05]First line without fraction\n"
        "[00:12.5]One fractional digit\n"
        "[00:20.05]Two fractional digits\n"
        "[00:30.123]Three fractional digits\n"
        "[00:40,45]Comma decimal\n"
        "[00:50:67]Colon centiseconds\n"
        "[01:02.123999]Sub-millisecond truncated\n"
        "[125:09.008]Long track over 99 minutes\n";

    const auto res = parse_lrc(lrc);
    assert(!res.has_errors());
    assert(res.diagnostics.empty());
    assert(res.document.kind == SyncKind::line_synced);
    assert(res.document.lines.size() == 8);

    assert(res.document.lines[0].start == 5000ms);
    assert(res.document.lines[1].start == 12500ms);
    assert(res.document.lines[2].start == 20050ms);
    assert(res.document.lines[3].start == 30123ms);
    assert(res.document.lines[4].start == 40450ms);
    assert(res.document.lines[5].start == 50670ms);
    assert(res.document.lines[6].start == 62123ms);
    assert(res.document.lines[7].start == Timestamp{(125 * 60 + 9) * 1000 + 8});
    assert(res.document.lines[7].text == "Long track over 99 minutes");
}

void test_metadata_and_signed_offsets() {
    const std::string lrc =
        "[TI:Signal: Part II]\r\n"
        "[ar:Synth Ensemble]\r\n"
        "[al:Night Horizon]\r\n"
        "[au:Composer A]\r\n"
        "[lr:Lyricist B]\r\n"
        "[by:Waveledge Fixture]\r\n"
        "[length:03:45.50]\r\n"
        "[re:WaveledgeEditor]\r\n"
        "[ve:1.2]\r\n"
        "[la:en]\r\n"
        "[mood:ambient]\r\n"
        "[offset:+350]\r\n"
        "[00:10.00]Opening line\r\n"
        "[offset:-250]\r\n"
        "[00:20.00]Second line\r\n"
        "[offset:invalid]\r\n";

    ParseOptions opts;
    opts.record_info_diagnostics = true;
    const auto res = parse_lrc(lrc, opts);
    const auto& m = res.document.metadata;
    assert(m.title == "Signal: Part II");
    assert(m.artist == "Synth Ensemble");
    assert(m.album == "Night Horizon");
    assert(m.author == "Composer A");
    assert(m.lyricist == "Lyricist B");
    assert(m.creator == "Waveledge Fixture");
    assert(m.length == "03:45.50");
    assert(m.parsed_length == Timestamp{(3 * 60 + 45) * 1000 + 500});
    assert(m.tool == "WaveledgeEditor");
    assert(m.version == "1.2");
    assert(m.language == "en");
    assert(m.extra_tags.size() == 1);
    assert(m.extra_tags[0].key == "mood");
    assert(m.extra_tags[0].value == "ambient");
    assert(m.tag_offset == Timestamp{-250});
    assert(has_diagnostic(res, DiagnosticCode::duplicate_offset_tag));
    assert(has_diagnostic(res, DiagnosticCode::invalid_offset_tag));
    assert(has_diagnostic(res, DiagnosticCode::unknown_metadata_tag));
}

void test_multi_timestamp_lines() {
    const std::string lrc =
        "[00:10.00]Verse one\n"
        "[00:20.00][01:10.00][02:00.500]Synthetic chorus refrain\n"
        "[00:40.00]Bridge line\n";

    const auto res = parse_lrc(lrc);
    assert(res.document.lines.size() == 5);
    assert(res.document.lines[0].start == 10000ms);
    assert(res.document.lines[1].start == 20000ms);
    assert(res.document.lines[1].text == "Synthetic chorus refrain");
    assert(res.document.lines[2].start == 40000ms);
    assert(res.document.lines[3].start == 70000ms);
    assert(res.document.lines[3].text == "Synthetic chorus refrain");
    assert(res.document.lines[4].start == 120500ms);
    assert(res.document.lines[4].text == "Synthetic chorus refrain");
    assert(has_diagnostic(res, DiagnosticCode::unsorted_timestamp));

    // Multi-timestamp with enhanced word tags: do not fabricate shifted word timings.
    const std::string mixed =
        "[00:10.00][00:50.00]<00:50.00>Echo <00:50.50>word\n";
    const auto res2 = parse_lrc(mixed);
    assert(has_diagnostic(res2, DiagnosticCode::word_timestamps_on_multi_timestamp_line));
    assert(res2.document.lines.size() == 2);
    assert(res2.document.lines[0].words.empty());
    assert(res2.document.lines[1].words.size() == 2);
}

void test_enhanced_word_timestamps() {
    const std::string lrc =
        "[00:10.00]<00:10.00>Bright <00:10.40>lanterns <00:10.90>glow<00:11.50>\n"
        "[00:15.00]Oh <00:15.50>yeah\n"
        "[00:20.00]<00:20.00>Value <00:20.50>3 < 5 and > 1\n"
        "[00:25.00]<00:26.00>Late <00:25.20>Early\n";

    ParseOptions opts;
    opts.record_info_diagnostics = true;
    const auto res = parse_lrc(lrc, opts);
    assert(res.document.kind == SyncKind::word_synced);
    assert(res.document.lines.size() == 4);

    // Line 0: clean text, 3 words, explicit_end on last word and line.
    const auto& l0 = res.document.lines[0];
    assert(l0.text == "Bright lanterns glow");
    assert(l0.words.size() == 3);
    assert(l0.word_text(0) == "Bright");
    assert(l0.words[0].start == 10000ms && l0.words[0].explicit_end == 10400ms);
    assert(l0.word_text(1) == "lanterns");
    assert(l0.words[1].start == 10400ms && l0.words[1].explicit_end == 10900ms);
    assert(l0.word_text(2) == "glow");
    assert(l0.words[2].start == 10900ms && l0.words[2].explicit_end == 11500ms);
    assert(l0.explicit_end == 11500ms);

    // Line 1: untimed prefix preserved without fabricating a word timestamp.
    const auto& l1 = res.document.lines[1];
    assert(l1.text == "Oh yeah");
    assert(l1.words.size() == 1);
    assert(l1.word_text(0) == "yeah");
    assert(l1.words[0].start == 15500ms);
    assert(has_diagnostic(res, DiagnosticCode::partial_word_timestamps));

    // Line 2: literal '<' and '>' preserved without warnings.
    const auto& l2 = res.document.lines[2];
    assert(l2.text == "Value 3 < 5 and > 1");
    assert(l2.words.size() == 2);
    assert(l2.word_text(0) == "Value");
    assert(l2.word_text(1) == "3 < 5 and > 1");
    assert(!has_diagnostic(res, DiagnosticCode::malformed_word_timestamp));

    // Line 3: out-of-order word timestamps sorted chronologically.
    const auto& l3 = res.document.lines[3];
    assert(l3.text == "Late Early");
    assert(l3.words.size() == 2);
    assert(l3.words[0].start == 25200ms && l3.word_text(0) == "Early");
    assert(l3.words[1].start == 26000ms && l3.word_text(1) == "Late");
    assert(has_diagnostic(res, DiagnosticCode::out_of_order_word_timestamp));
}

void test_unicode_bom_multilingual_and_newlines() {
    const std::string bom = "\xEF\xBB\xBF";
    const std::string lrc =
        bom +
        "[ti:Caf\xC3\xA9 \xC2\xB7 \xE5\xA4\x9C\xE7\xA9\xBA]\r"
        "[00:01.00]Caf\xC3\xA9 lumi\xC3\xA8re\r\n"
        "[00:03.00]\xE5\xA4\x9C\xE7\xA9\xBA\xE3\x81\xAE\xE6\x98\x9F\n"
        "[00:05.00]\xEB\xB3\x84\xEB\xB9\x9B \xEC\x95\x84\xEB\x9E\x98\r"
        "[00:07.00]\xD0\xA2\xD0\xB8\xD1\x85\xD0\xB8\xD0\xB9 \xD1\x81\xD0\xB2\xD0\xB5\xD1\x82\r\n"
        "[00:09.00]\xD9\x86\xD9\x88\xD8\xB1 \xD8\xA7\xD9\x84\xD9\x82\xD9\x85\xD8\xB1\n"
        "[00:11.00]<00:11.00>\xF0\x9F\x8E\xB5 <00:11.50>Pulse\n";

    ParseOptions opts;
    opts.record_info_diagnostics = true;
    const auto res = parse_lrc(lrc, opts);
    assert(res.document.had_utf8_bom);
    assert(!res.document.had_invalid_utf8);
    assert(has_diagnostic(res, DiagnosticCode::utf8_bom_stripped));
    assert(res.document.lines.size() == 6);
    assert(res.document.lines[0].text == "Caf\xC3\xA9 lumi\xC3\xA8re");
    assert(res.document.lines[1].text == "\xE5\xA4\x9C\xE7\xA9\xBA\xE3\x81\xAE\xE6\x98\x9F");
    assert(res.document.lines[2].text == "\xEB\xB3\x84\xEB\xB9\x9B \xEC\x95\x84\xEB\x9E\x98");
    assert(res.document.lines[3].text == "\xD0\xA2\xD0\xB8\xD1\x85\xD0\xB8\xD0\xB9 \xD1\x81\xD0\xB2\xD0\xB5\xD1\x82");
    assert(res.document.lines[4].text == "\xD9\x86\xD9\x88\xD8\xB1 \xD8\xA7\xD9\x84\xD9\x82\xD9\x85\xD8\xB1");

    // Verify UTF-16 range mapping across 4-byte emoji surrogate pair.
    const auto& l5 = res.document.lines[5];
    assert(l5.words.size() == 2);
    const auto r0 = utf8_byte_range_to_utf16(l5.text, l5.words[0].text_offset, l5.words[0].text_length);
    const auto r1 = utf8_byte_range_to_utf16(l5.text, l5.words[1].text_offset, l5.words[1].text_length);
    assert(r0.offset == 0 && r0.length == 2); // 1 emoji = 2 UTF-16 code units
    assert(r1.offset == 3 && r1.length == 5); // space at 2, "Pulse" at 3..8

    // Invalid UTF-8 handling: overlong, lone surrogate, truncated sequence, stray continuation.
    const std::string bad_utf8 =
        "[00:01.00]Good \xC0\xAF \xED\xA0\x80 \xE2\x82" "X \x80 end\n";
    const auto bad_res = parse_lrc(bad_utf8);
    assert(bad_res.document.had_invalid_utf8);
    assert(has_diagnostic(bad_res, DiagnosticCode::invalid_utf8_replaced));
    assert(is_valid_utf8(bad_res.document.lines[0].text));
    assert(bad_res.document.lines[0].text.find("Good ") == 0);
    assert(bad_res.document.lines[0].text.find(" end") != std::string::npos);
}

void test_malformed_and_partial_input() {
    const std::string lrc =
        "\n"
        "   \n"
        "[Chorus]\n"
        "[00:75.00]Invalid seconds\n"
        "[-00:05.00]Negative minute\n"
        "[00:12.]Trailing dot\n"
        "[00:15.00Unclosed bracket\n"
        "[00:20.00]Valid recovered line\n"
        "[00:25.00][99:99.00]Preserved text after bad tag\n"
        "Untimed stray line\n"
        "[00:30.00]<00:99.00>Kept literal bad word tag\n";

    const auto res = parse_lrc(lrc);
    assert(res.document.kind == SyncKind::line_synced);
    assert(res.document.lines.size() == 3);
    assert(res.document.lines[0].text == "Valid recovered line");
    assert(res.document.lines[1].text == "[99:99.00]Preserved text after bad tag");
    assert(res.document.lines[2].text == "<00:99.00>Kept literal bad word tag");
    assert(has_diagnostic(res, DiagnosticCode::malformed_timestamp));
    assert(has_diagnostic(res, DiagnosticCode::malformed_word_timestamp));
    assert(has_diagnostic(res, DiagnosticCode::untimestamped_line_ignored));
}

void test_plain_and_empty_documents() {
    const std::string plain =
        "Line one of plain lyrics\r\n"
        "\r\n"
        "[00:10.00] Literal brackets in plain mode\r\n";

    const auto p_res = parse_plain(plain);
    assert(p_res.document.kind == SyncKind::plain);
    assert(p_res.document.plain_lines.size() == 3);
    assert(p_res.document.plain_lines[1].empty());
    assert(p_res.document.plain_lines[2] == "[00:10.00] Literal brackets in plain mode");

    const auto auto_plain = parse_auto("Plain stanza A\n\nPlain stanza B\n");
    assert(auto_plain.document.kind == SyncKind::plain);
    assert(auto_plain.document.plain_lines.size() == 3);

    const auto auto_lrc = parse_auto("[00:01.00]Synced line\n");
    assert(auto_lrc.document.kind == SyncKind::line_synced);

    const auto empty_res = parse_lrc("\xEF\xBB\xBF\n\r\n[ti:Metadata Only]\n");
    assert(empty_res.document.kind == SyncKind::empty);
    assert(empty_res.document.metadata.title == "Metadata Only");

    LyricsTimeline tl(empty_res.document);
    const auto snap = tl.query(1000ms);
    assert(snap.phase == PlaybackPhase::empty);
    assert(!snap.next_boundary.has_value());

    LyricsTimeline plain_tl(p_res.document);
    const auto p_snap = plain_tl.query(1000ms);
    assert(p_snap.phase == PlaybackPhase::plain_only);
    assert(!p_snap.next_boundary.has_value());
}

void test_resource_limits_and_pathological_input() {
    // 1. UTF-8 boundary truncation when max_input_bytes cuts through a 4-byte emoji.
    ParseOptions small_bytes;
    small_bytes.limits.max_input_bytes = 12; // "[00:01.00]A" is 11 bytes + 4-byte emoji = 15 bytes
    const auto trunc_res = parse_lrc("[00:01.00]A\xF0\x9F\x8E\xB5\n", small_bytes);
    assert(trunc_res.truncated);
    assert(has_diagnostic(trunc_res, DiagnosticCode::input_truncated_size_limit));
    assert(is_valid_utf8(trunc_res.document.lines[0].text));
    assert(trunc_res.document.lines[0].text == "A");

    // 2. Line, timestamp-per-line, word, and diagnostic caps.
    ParseOptions tight;
    tight.limits.max_lines = 3;
    tight.limits.max_timestamps_per_line = 2;
    tight.limits.max_words_per_line = 2;
    tight.limits.max_diagnostics = 2;

    const std::string spam =
        "[00:01.00][00:02.00][00:03.00]Multi\n"
        "[00:04.00]<00:04.00>One <00:04.10>Two <00:04.20>Three\n"
        "[00:05.00]Dropped line\n";
    const auto tight_res = parse_lrc(spam, tight);
    assert(tight_res.truncated);
    assert(tight_res.document.lines.size() == 3);
    assert(tight_res.document.lines[2].text == "One Two Three");
    assert(tight_res.document.lines[2].words.size() == 2); // Text preserved, excess word tags capped
    assert(tight_res.diagnostics.size() == 2);
    assert(tight_res.suppressed_diagnostics > 0);

    // 3. Adversarial unclosed brackets / malformed tags (must stay O(N)).
    std::string hostile(20'000, '[');
    hostile.append("00:10.00");
    hostile.append(std::string(20'000, '<'));
    const auto hostile_res = parse_lrc(hostile);
    assert(hostile_res.truncated);
    assert(has_diagnostic(hostile_res, DiagnosticCode::line_too_long_truncated));

    // 4. Timestamp limit, offset limit, and total word limit across lines.
    ParseOptions word_cap;
    word_cap.limits.max_total_words = 3;
    word_cap.limits.max_timestamp = std::chrono::hours{1};
    word_cap.limits.max_abs_offset = std::chrono::seconds{60};
    const std::string cap_lrc =
        "[offset:+60001]\n"
        "[61:00.00]Exceeds 1h max_timestamp\n"
        "[00:01.00]<00:01.00>One <00:01.20>Two\n"
        "[00:02.00]<00:02.00>Three <00:02.20>Four\n";
    const auto cap_res = parse_lrc(cap_lrc, word_cap);
    assert(!cap_res.document.metadata.tag_offset.has_value());
    assert(has_diagnostic(cap_res, DiagnosticCode::invalid_offset_tag));
    assert(has_diagnostic(cap_res, DiagnosticCode::timestamp_limit_exceeded));
    assert(has_diagnostic(cap_res, DiagnosticCode::word_limit_reached));
    assert(cap_res.document.lines.size() == 2);
    assert(cap_res.document.lines[0].words.size() == 2);
    assert(cap_res.document.lines[1].words.size() == 1);
    assert(cap_res.document.lines[1].text == "Three Four");
}

void test_timeline_sync_boundaries_offsets_and_seeking() {
    const std::string lrc =
        "[offset:+500]\n"
        "[00:10.00]First line\n"
        "[00:15.00]<00:15.00>Word <00:15.50>one<00:16.00> <00:16.40>two<00:17.00>\n"
        "[00:20.00]\n" // explicit instrumental break [20s, 30s)
        "[00:30.00]Original line\n"
        "[00:30.00]Translated line\n"
        "[00:40.00]<00:40.00>Final <00:40.60>word<00:42.00>\n";

    const auto parsed = parse_lrc(lrc);
    assert(parsed.document.instrumental_intervals.size() == 2);
    assert(parsed.document.instrumental_intervals[0].kind == InstrumentalKind::intro);
    assert(parsed.document.instrumental_intervals[1].kind == InstrumentalKind::explicit_break);

    LyricsTimeline tl(parsed.document);
    // tag_offset = +500ms, manual_offset = 0ms -> line 0 at 10000ms activates at playback 9500ms.
    {
        const auto s = tl.query(5000ms);
        assert(s.phase == PlaybackPhase::before_first_line);
        assert(!s.current_line_index.has_value());
        assert(!s.previous_line_index.has_value());
        assert(s.next_line_index == 0);
        assert(s.active_instrumental.has_value());
        assert(s.active_instrumental->kind == InstrumentalKind::intro);
        assert(s.next_boundary == 9500ms);
    }

    // Exact transition to line 0 at playback 9500ms (effective 10000ms).
    {
        const auto s = tl.query(9500ms);
        assert(s.phase == PlaybackPhase::active_line);
        assert(s.current_line_index == 0);
        assert(!s.previous_line_index.has_value());
        assert(s.next_line_index == 1);
        assert(s.next_boundary == 14500ms);
    }

    // Manual offset -500ms cancels tag_offset +500ms -> total_offset = 0ms.
    {
        const auto s = tl.query(15250ms, Timestamp{-500});
        assert(s.total_offset == 0ms);
        assert(s.phase == PlaybackPhase::active_line);
        assert(s.current_line_index == 1);
        assert(s.active_word_index == 0); // "Word" [15000, 15500)
        assert(std::abs(s.word_progress - 0.5) < 1e-9);
        assert(s.next_boundary == 15500ms);
    }

    // Inter-word pause [16000, 16400) on line 1 (with total_offset = 0 via manual -500ms).
    {
        const auto s = tl.query(16200ms, Timestamp{-500});
        assert(s.phase == PlaybackPhase::active_line);
        assert(s.current_line_index == 1);
        assert(!s.active_word_index.has_value());
        assert(s.next_boundary == 16400ms);
    }

    // Explicit instrumental break [20000, 30000).
    {
        const auto s = tl.query(25000ms, Timestamp{-500});
        assert(s.phase == PlaybackPhase::instrumental);
        assert(!s.current_line_index.has_value());
        assert(s.previous_line_index == 1);
        assert(s.next_line_index == 3); // Skips blank line 2; points to first coincident line at 30s
        assert(s.active_instrumental.has_value());
        assert(s.active_instrumental->kind == InstrumentalKind::explicit_break);
        assert(std::abs(s.line_progress - 0.5) < 1e-9);
        assert(s.next_boundary == 30000ms);
    }

    // Duplicate timestamp coincident lines at 30000ms.
    {
        const auto s = tl.query(32000ms, Timestamp{-500});
        assert(s.phase == PlaybackPhase::active_line);
        assert(s.current_line_index == 4);
        assert(s.coincident_lines.begin == 3 && s.coincident_lines.end == 5);
        assert(s.previous_line_index == 1); // Skips blank cue at index 2
        assert(s.next_line_index == 5);
        assert(s.next_boundary == 40000ms);
    }

    // Last line explicit_end at 42000ms -> after_last_line.
    {
        const auto s1 = tl.query(41000ms, Timestamp{-500});
        assert(s1.phase == PlaybackPhase::active_line);
        assert(s1.current_line_index == 5);
        assert(s1.active_word_index == 1);
        assert(s1.next_boundary == 42000ms);

        const auto s2 = tl.query(42000ms, Timestamp{-500});
        assert(s2.phase == PlaybackPhase::after_last_line);
        assert(!s2.current_line_index.has_value());
        assert(s2.previous_line_index == 5);
        assert(!s2.next_line_index.has_value());
        assert(!s2.next_boundary.has_value());
    }

    // Track duration clamp on standard LRC without explicit_end.
    {
        const auto std_doc = parse_lrc("[00:10.00]Only line\n").document;
        LyricsTimeline std_tl(std_doc);
        const auto before_end = std_tl.query(25000ms, 0ms, Timestamp{30000});
        assert(before_end.phase == PlaybackPhase::active_line);
        assert(before_end.next_boundary == 30000ms);
        const auto at_end = std_tl.query(30000ms, 0ms, Timestamp{30000});
        assert(at_end.phase == PlaybackPhase::after_last_line);
        assert(at_end.previous_line_index == 0);
    }

    // Safe handling of non-finite / negative seconds.
    {
        const auto s_nan = tl.query_seconds(std::numeric_limits<double>::quiet_NaN());
        assert(s_nan.playback_position == 0ms);
        const auto s_neg = tl.query_seconds(-12.5);
        assert(s_neg.playback_position == 0ms);
    }

    // Verify LyricsSynchronizer matches stateless LyricsTimeline::query across
    // forward steps, backward seeks, random jumps, and manual offset mutations.
    LyricsSynchronizer sync(std::make_shared<const LyricsTimeline>(parsed.document));
    sync.set_track_duration(Timestamp{50000});

    std::mt19937 rng(42);
    std::uniform_int_distribution<int> pos_dist(-500, 52000);
    std::uniform_int_distribution<int> off_dist(-2000, 2000);

    // Sequential forward sweep + backward sweep.
    for (int t = 0; t <= 51000; t += 250) {
        assert_snapshots_equal(sync.update(Timestamp{t}), tl.query(Timestamp{t}, 0ms, Timestamp{50000}));
    }
    for (int t = 51000; t >= 0; t -= 333) {
        assert_snapshots_equal(sync.update(Timestamp{t}), tl.query(Timestamp{t}, 0ms, Timestamp{50000}));
    }

    // Random seeks + offset changes.
    for (int i = 0; i < 1000; ++i) {
        const Timestamp off{off_dist(rng)};
        const Timestamp pos{pos_dist(rng)};
        sync.set_manual_offset(off);
        assert_snapshots_equal(sync.update(pos), tl.query(pos, off, Timestamp{50000}));
    }
}

void test_duplicate_timestamp_with_blank_override() {
    const std::string lrc =
        "[00:10.00]\n"
        "[00:10.00]Actual lyric\n";
    const auto res = parse_lrc(lrc);
    assert(res.document.instrumental_intervals.size() == 1);
    assert(res.document.instrumental_intervals[0].kind == InstrumentalKind::intro);
    LyricsTimeline tl(res.document);
    const auto s = tl.query(10000ms);
    assert(s.phase == PlaybackPhase::active_line);
    assert(s.current_line_index == 1);
}

} // namespace

int main() {
    auto gap=parse_lrc("[00:01]A\n[00:05]B").document;
    gap.lines.front().explicit_end=2s;
    LyricsTimeline timeline(gap);
    assert(timeline.query(1s,100ms).next_boundary==1900ms);
    auto between=timeline.query(1900ms,100ms);
    assert(between.phase==PlaybackPhase::gap && !between.current_line_index && between.next_boundary==4900ms);
    assert(timeline.query(4900ms,100ms).current_line_index==1);
    auto dense=parse_lrc("[offset:+20]\n[00:10]<00:10.000>A<00:10.035>B<00:10.070>C<00:10.100>\n[00:12]End").document;
    LyricsSynchronizer word(dense);
    word.set_manual_offset(-10ms);
    auto first=word.update(9990ms);
    assert(first.word_timing==WordTiming::usable && first.active_word_index==0 && first.next_boundary==10025ms);
    assert(word.update(10024ms).active_word_index==0);
    assert(word.update(10025ms).active_word_index==1);
    assert(word.update(10060ms).active_word_index==2);
    assert(!word.update(10090ms).active_word_index);
    assert(word.update(10026ms).active_word_index==1);
    for (auto text:{"[00:10]<00:00>A<00:01>B", "[00:10]<00:10>A<00:10>B",
                    "[00:10]<00:11>A<00:10>B", "[00:10]<00:10>A<00:13>B\n[00:12]End"}) {
        auto check=LyricsTimeline(parse_lrc(text).document).query(10500ms);
        assert(check.current_line_index==0 && check.word_timing==WordTiming::invalid && !check.active_word_index);
    }
    auto sparse=LyricsTimeline(parse_lrc("[00:10]<00:10>Everything at once\n[00:15]New").document).query(11s);
    assert(sparse.word_timing==WordTiming::sparse && !sparse.active_word_index && sparse.next_boundary==15s);
    std::puts("PASS word timing: absolute milliseconds, 35 ms steps, combined offsets, sparse and invalid fallback");
    test_standard_and_millisecond_timestamps();
    test_metadata_and_signed_offsets();
    test_multi_timestamp_lines();
    test_enhanced_word_timestamps();
    test_unicode_bom_multilingual_and_newlines();
    test_malformed_and_partial_input();
    test_plain_and_empty_documents();
    test_resource_limits_and_pathological_input();
    test_timeline_sync_boundaries_offsets_and_seeking();
    test_duplicate_timestamp_with_blank_override();
    std::puts("PASS all native/lyrics unit tests");
    return 0;
}
