#include "wave/lyrics/lyrics.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace wave::lyrics;
using namespace std::chrono_literals;

class MockHttpTransport final : public IHttpTransport {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&, std::stop_token)>;

    explicit MockHttpTransport(Handler handler) : handler_(std::move(handler)) {}

    HttpResponse get(const HttpRequest& request, std::stop_token stop) override {
        {
            std::lock_guard lock(mutex_);
            requests_.push_back(request);
        }
        total_calls_.fetch_add(1, std::memory_order_acq_rel);
        const int cur = active_calls_.fetch_add(1, std::memory_order_acq_rel) + 1;
        int prev_max = max_concurrent_calls_.load(std::memory_order_acquire);
        while (cur > prev_max &&
               !max_concurrent_calls_.compare_exchange_weak(prev_max, cur)) {}

        HttpResponse resp = handler_(request, stop);
        active_calls_.fetch_sub(1, std::memory_order_acq_rel);
        return resp;
    }

    int total_calls() const noexcept { return total_calls_.load(std::memory_order_acquire); }
    int max_concurrent_calls() const noexcept {
        return max_concurrent_calls_.load(std::memory_order_acquire);
    }

    std::vector<HttpRequest> captured_requests() const {
        std::lock_guard lock(mutex_);
        return requests_;
    }

private:
    Handler handler_;
    mutable std::mutex mutex_;
    std::vector<HttpRequest> requests_;
    std::atomic<int> total_calls_{0};
    std::atomic<int> active_calls_{0};
    std::atomic<int> max_concurrent_calls_{0};
};

class ManualClock {
public:
    LyricsService::TimePoint now() const {
        std::lock_guard lock(mutex_);
        return current_;
    }
    void advance(std::chrono::seconds s) {
        std::lock_guard lock(mutex_);
        current_ += s;
    }

private:
    mutable std::mutex mutex_;
    LyricsService::TimePoint current_{std::chrono::seconds{10'000}};
};

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(std::string_view name) {
        const auto u16 = utf8_to_utf16(name);
        path = std::filesystem::temp_directory_path() / std::filesystem::path(u16);
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
        assert(!ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void write_bytes_file(const std::filesystem::path& p, std::string_view bytes) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    assert(f.is_open());
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    assert(f.good());
}

void test_conservative_matching() {
    // 1. Exact match vs live, remix, acoustic, cover, clean/explicit, remaster, and duration.
    TrackIdentity query{1, 1, "Starlight Echo", "Synth Ensemble", "Horizon", 210s};

    TrackCandidate exact{"1", "Starlight Echo", "Synth Ensemble", "Horizon", 210s, false, false, true, true, "fp1"};
    assert(evaluate_track_match(query, exact).confidence == MatchConfidence::exact);

    auto unicode=exact;
    auto composed=query;
    composed.title="Café";
    unicode.title="Cafe\u0301";
    assert(evaluate_track_match(composed,unicode).accepted);
    // Live mismatch rejected.
    TrackCandidate live{"2", "Starlight Echo (Live at Hall)", "Synth Ensemble", "Live", 212s, false, false, true, true, "fp2"};
    assert(!evaluate_track_match(query, live).accepted);

    // Cover / karaoke in album rejected.
    TrackCandidate cover{"3", "Starlight Echo", "Synth Ensemble", "Karaoke Tribute Hits", 210s, false, false, true, true, "fp3"};
    assert(!evaluate_track_match(query, cover).accepted);

    // Acoustic / remix / clean rejected.
    TrackCandidate acoustic{"4", "Starlight Echo - Acoustic Version", "Synth Ensemble", "Horizon", 210s, false, false, true, true, "fp4"};
    assert(!evaluate_track_match(query, acoustic).accepted);

    TrackCandidate clean{"5", "Starlight Echo (Clean)", "Synth Ensemble", "Horizon", 210s, false, false, true, true, "fp5"};
    assert(!evaluate_track_match(query, clean).accepted);

    // Duration mismatch (>8s) rejected even if title/artist match.
    TrackCandidate wrong_dur{"6", "Starlight Echo", "Synth Ensemble", "Horizon", 225s, false, false, true, true, "fp6"};
    assert(!evaluate_track_match(query, wrong_dur).accepted);

    // 2. Remasters: exact remaster beats unmarked studio, and unmarked studio rejected when duration differs >2s.
    TrackIdentity remaster_q{1, 2, "Neon Signal (2011 Remaster)", "Synth Ensemble", "City", 195s};
    TrackCandidate remaster_exact{"10", "Neon Signal (2011 Remaster)", "Synth Ensemble", "City", 195s, false, false, true, true, "a"};
    TrackCandidate studio_orig{"11", "Neon Signal", "Synth Ensemble", "City", 195s, false, false, true, true, "a"};
    TrackCandidate studio_drifted{"12", "Neon Signal", "Synth Ensemble", "City", 199s, false, false, true, true, "b"};
    assert(evaluate_track_match(remaster_q, remaster_exact).confidence == MatchConfidence::exact);
    assert(evaluate_track_match(remaster_q, studio_orig).accepted);
    assert(!evaluate_track_match(remaster_q, studio_drifted).accepted);
    const auto rem_sel = select_best_candidate(remaster_q, {studio_orig, remaster_exact});
    assert(rem_sel.selected_index == 1);

    // 3. Featured artists & band names with '&' / ','.
    TrackIdentity feat_q{1, 3, "Midnight Pulse (feat. Guest Vocal)", "Artist One", "", 180s};
    TrackCandidate feat_in_artist{"20", "Midnight Pulse", "Artist One, Guest Vocal", "Single", 180s, false, false, true, true, "f1"};
    TrackCandidate wrong_feat{"21", "Midnight Pulse (feat. Other Vocal)", "Artist One", "Single", 180s, false, false, true, true, "f2"};
    assert(evaluate_track_match(feat_q, feat_in_artist).accepted);
    assert(!evaluate_track_match(feat_q, wrong_feat).accepted);

    // Query without feat. rejects candidate adding an unrequested featured artist.
    TrackIdentity solo_q{1, 4, "Midnight Pulse", "Artist One", "", 180s};
    assert(!evaluate_track_match(solo_q, feat_in_artist).accepted);

    // Band name containing '&' preserved.
    TrackIdentity band_q{1, 5, "Bridge Over Calm", "Echo & The Waves", "", 200s};
    TrackCandidate band_c{"22", "Bridge Over Calm", "Echo & The Waves", "Waves", 200s, false, false, true, true, "b1"};
    assert(evaluate_track_match(band_q, band_c).confidence == MatchConfidence::exact);

    // 4. Multilingual case folding and punctuation normalization.
    TrackIdentity uni_q{1, 6, "Caf\xC3\xA9 \xE2\x80\x99" "99 \xC2\xB7 \xE5\xA4\x9C\xE7\xA9\xBA", "\xD0\xA2\xD0\xB8\xD1\x85\xD0\xB8\xD0\xB9 \xD0\xA1\xD0\xB2\xD0\xB5\xD1\x82", "", 160s};
    TrackCandidate uni_c{"30", "CAF\xC3\x89 '99 \xC2\xB7 \xE5\xA4\x9C\xE7\xA9\xBA", "\xD1\x82\xD0\xB8\xD1\x85\xD0\xB8\xD0\xB9 \xD1\x81\xD0\xB2\xD0\xB5\xD1\x82", "Album", 160s, false, false, true, true, "u1"};
    assert(evaluate_track_match(uni_q, uni_c).confidence == MatchConfidence::exact);

    // 5. Ambiguity vs duplicate release detection.
    TrackIdentity no_dur_q{1, 7, "Drift", "Ensemble", "", std::nullopt};
    TrackCandidate dup_a{"40", "Drift", "Ensemble", "Album A", 180s, false, false, true, true, "same_lyrics"};
    TrackCandidate dup_b{"41", "Drift", "Ensemble", "Album A", 180s, false, false, true, true, "same_lyrics"};
    const auto dup_sel = select_best_candidate(no_dur_q, {dup_a, dup_b});
    assert(!dup_sel.ambiguous && dup_sel.selected_index.has_value());

    TrackCandidate conflict_a{"42", "Drift", "Ensemble", "Single", 180s, false, false, true, true, "lyrics_v1"};
    TrackCandidate conflict_b{"43", "Drift", "Ensemble", "LP", 240s, false, false, true, true, "lyrics_v2"};
    const auto amb_sel = select_best_candidate(no_dur_q, {conflict_a, conflict_b});
    assert(amb_sel.ambiguous && !amb_sel.selected_index.has_value());
    assert(amb_sel.diagnostics.confidence == MatchConfidence::ambiguous);

    // 6. Language version tags rejected when mismatched.
    TrackIdentity lang_q{1, 8, "Skyline (Japanese Ver.)", "Ensemble", "", 200s};
    TrackCandidate lang_c{"44", "Skyline (English Ver.)", "Ensemble", "", 200s, false, false, true, true, "lang"};
    assert(!evaluate_track_match(lang_q, lang_c).accepted);
}

void test_lrclib_provider_mocked_responses() {
    // 1. Synced LRC + URL encoding + User-Agent check.
    {
        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest& req, std::stop_token) {
            bool has_ua = false;
            for (const auto& [k, v] : req.headers) {
                if (k == "User-Agent" && v.find("Waveledge/") != std::string::npos) {
                    has_ua = true;
                }
            }
            assert(has_ua);
            assert(req.url.find("https://lrclib.net/api/get?") == 0);
            assert(req.url.find("track_name=Caf%C3%A9%20Sky") != std::string::npos);
            assert(req.url.find("duration=205") != std::string::npos);

            HttpResponse resp;
            resp.status_code = 200;
            resp.body = R"JSON({
                "id": 1001,
                "trackName": "Café Sky",
                "artistName": "Synth Wave",
                "albumName": "Dawn",
                "duration": 205,
                "instrumental": false,
                "plainLyrics": "Line one\nLine two",
                "syncedLyrics": "[00:05.00]Line one\n[00:10.50]Line two\n"
            })JSON";
            return resp;
        });

        LrcLibProvider provider({}, mock);
        LyricsRequest req;
        req.track = {1, 1, "Caf\xC3\xA9 Sky", "Synth Wave", "Dawn", 205s};
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::synced);
        assert(res.source_id == "1001");
        assert(res.document && res.document->lines.size() == 2);
        assert(res.document->lines[0].text == "Line one");
    }

    // 2. Word-level lyricsfile YAML v1.0 response.
    {
        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            HttpResponse resp;
            resp.status_code = 200;
            resp.body = R"JSON({
                "id": 1002,
                "trackName": "Pulse",
                "artistName": "Synth Wave",
                "albumName": "Dawn",
                "duration": 180,
                "instrumental": false,
                "hasWordSync": true,
                "syncedLyrics": "[00:12.00]Bright star",
                "lyricsfile": "version: \"1.0\"\nlines:\n  - text: \"Bright star\"\n    start_ms: 12000\n    end_ms: 13500\n    words:\n      - text: \"Bright \"\n        start_ms: 12000\n        end_ms: 12600\n      - text: \"star\"\n        start_ms: 12600\n        end_ms: 13500\n"
            })JSON";
            return resp;
        });

        LrcLibProvider provider({}, mock);
        LyricsRequest req;
        req.track = {1, 2, "Pulse", "Synth Wave", "Dawn", 180s};
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::synced);
        assert(res.document && res.document->kind == SyncKind::word_synced);
        assert(res.document->lines.size() == 1);
        assert(res.document->lines[0].words.size() == 2);
        assert(res.document->lines[0].word_text(0) == "Bright");
        assert(res.document->lines[0].word_text(1) == "star");
    }

    // 3. Plain-only and Instrumental responses.
    {
        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            HttpResponse resp;
            resp.status_code = 200;
            resp.body = R"({
                "id": 1003,
                "trackName": "Calm Horizon",
                "artistName": "Synth Wave",
                "duration": 150,
                "instrumental": true,
                "plainLyrics": null,
                "syncedLyrics": null
            })";
            return resp;
        });
        LrcLibProvider provider({}, mock);
        LyricsRequest req;
        req.track = {1, 3, "Calm Horizon", "Synth Wave", "", 150s};
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::instrumental);
        assert(res.document && res.document->metadata.title == "Calm Horizon");
    }

    {
        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            HttpResponse resp;
            resp.status_code = 200;
            resp.body = R"({
                "id": 1004,
                "trackName": "Spoken",
                "artistName": "Synth Wave",
                "duration": 150,
                "instrumental": false,
                "plainLyrics": "Plain verse one\nPlain verse two",
                "syncedLyrics": null
            })";
            return resp;
        });
        LrcLibProvider provider({}, mock);
        LyricsRequest req;
        req.track = {1, 4, "Spoken", "Synth Wave", "", 150s};
        req.allow_plain_fallback = true;
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::plain);
        assert(res.document && res.document->plain_lines.size() == 2);

        req.allow_plain_fallback = false;
        req.allow_search_fallback = false;
        const auto no_plain = provider.fetch(req, {});
        assert(no_plain.status == LyricsStatus::not_found);
    }

    // 4. /api/get returns 404 -> fallback /api/search selects valid match & rejects live/wrong versions.
    {
        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest& req, std::stop_token) {
            HttpResponse resp;
            if (req.url.find("/api/get?") != std::string::npos) {
                resp.status_code = 404;
                return resp;
            }
            resp.status_code = 200;
            resp.body = R"JSON([
                {"id": 1, "trackName": "Aurora (Live)", "artistName": "Ensemble", "duration": 200, "syncedLyrics": "[00:01.00]Live banter"},
                {"id": 2, "trackName": "Aurora", "artistName": "Ensemble", "albumName": "Sky", "duration": 201, "syncedLyrics": "[00:05.00]Studio line"}
            ])JSON";
            return resp;
        });
        LrcLibProvider provider({}, mock);
        LyricsRequest req;
        req.track = {1, 5, "Aurora", "Ensemble", "", 200s};
        const auto res = provider.fetch(req, {});
        assert(mock->total_calls() == 2);
        assert(res.status == LyricsStatus::synced);
        assert(res.source_id == "2");
        assert(res.document->lines[0].text == "Studio line");
    }

    // 5. Ambiguous /api/search response.
    {
        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest& req, std::stop_token) {
            HttpResponse resp;
            if (req.url.find("/api/get?") != std::string::npos) {
                resp.status_code = 404;
                return resp;
            }
            resp.status_code = 200;
            resp.body = R"JSON([
                {"id": 10, "trackName": "Mirror", "artistName": "Duo", "albumName": "A", "duration": 180, "syncedLyrics": "[00:01.00]Version A"},
                {"id": 11, "trackName": "Mirror", "artistName": "Duo", "albumName": "B", "duration": 240, "syncedLyrics": "[00:01.00]Version B"}
            ])JSON";
            return resp;
        });
        LrcLibProvider provider({}, mock);
        LyricsRequest req;
        req.track = {1, 6, "Mirror", "Duo", "", std::nullopt};
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::ambiguous);
        assert(res.match.confidence == MatchConfidence::ambiguous);
    }

    // 6. Rate limiting (429), malformed JSON, oversized body, HTTP 500, timeout, cancel.
    {
        auto mock_429 = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            HttpResponse r;
            r.status_code = 429;
            r.retry_after = 45s;
            return r;
        });
        LrcLibProvider p({}, mock_429);
        const auto r = p.fetch({{1, 7, "Song", "Artist", "", 180s}}, {});
        assert(r.status == LyricsStatus::rate_limited);
        assert(r.error.retry_after == 45s);
        assert(mock_429->total_calls() == 1); // Never sends /api/search after 429!
    }

    {
        auto mock_bad_json = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            HttpResponse r;
            r.status_code = 200;
            r.body = "{broken json";
            return r;
        });
        LrcLibProvider p({}, mock_bad_json);
        const auto r = p.fetch({{1, 8, "Song", "Artist", "", 180s}}, {});
        assert(r.status == LyricsStatus::provider_unavailable);
        assert(r.error.code == ErrorCode::malformed_response);
    }

    {
        auto mock_big = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            HttpResponse r;
            r.status_code = 200;
            r.body = std::string(4096, 'a');
            return r;
        });
        LrcLibConfig cfg;
        cfg.max_response_bytes = 512;
        LrcLibProvider p(cfg, mock_big);
        const auto r = p.fetch({{1, 9, "Song", "Artist", "", 180s}}, {});
        assert(r.status == LyricsStatus::provider_unavailable);
        assert(r.error.code == ErrorCode::response_too_large);
    }

    {
        auto mock_timeout = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            HttpResponse r;
            r.transport_error = ErrorCode::timeout;
            r.error_message = "Timed out";
            return r;
        });
        LrcLibProvider p({}, mock_timeout);
        const auto r = p.fetch({{1, 10, "Song", "Artist", "", 180s}}, {});
        assert(r.status == LyricsStatus::provider_unavailable);
        assert(r.error.code == ErrorCode::timeout);
    }
}

void test_local_provider() {
    TempDirGuard dir("waveledge_lyrics_test_\xE5\xA4\x9C\xE7\xA9\xBA");

    const std::filesystem::path unicode_file =
        dir.path / std::filesystem::path(utf8_to_utf16("Artist \xC3\xA9 - \xE5\xA4\x9C\xE7\xA9\xBA.lrc"));
    write_bytes_file(unicode_file, "[00:02.00]Synthetic local unicode lyric\n");

    // Put a file in an unrelated nested subdir to prove non-recursive behavior.
    const std::filesystem::path nested_file =
        dir.path / "nested" / "OtherArtist - NestedTrack.lrc";
    write_bytes_file(nested_file, "[00:01.00]Should not be found recursively\n");

    // Title-only file with conflicting [ar:] metadata.
    const std::filesystem::path title_only = dir.path / "SharedTitle.lrc";
    write_bytes_file(title_only, "[ar:Someone Else]\n[00:01.00]Wrong artist lyrics\n");

    LocalProviderConfig cfg;
    cfg.lyrics_directory = dir.path;
    cfg.max_file_bytes = 256;
    LocalLyricsProvider provider(cfg);

    // 1. Directory match with Unicode filename.
    {
        LyricsRequest req;
        req.track = {1, 1, "\xE5\xA4\x9C\xE7\xA9\xBA", "Artist \xC3\xA9", "", 120s};
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::synced);
        assert(res.provider == ProviderKind::local_directory);
        assert(res.document->lines[0].text == "Synthetic local unicode lyric");
    }

    // 2. Non-recursive lookup ignores nested subdirectory.
    {
        LyricsRequest req;
        req.track = {1, 2, "NestedTrack", "OtherArtist", "", 120s};
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::not_found);
    }

    // 3. Title-only lookup rejects conflicting embedded [ar:].
    {
        LyricsRequest req;
        req.track = {1, 3, "SharedTitle", "Wanted Artist", "", 120s};
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::not_found);
        assert(res.match.confidence == MatchConfidence::rejected);
    }

    // 4. Explicit user-selected file + oversized file limit + missing file.
    const std::filesystem::path big_file = dir.path / "Big.lrc";
    write_bytes_file(big_file, std::string(512, 'x'));
    {
        LyricsRequest req;
        req.track.explicit_local_file = big_file;
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::provider_unavailable);
        assert(res.error.code == ErrorCode::file_too_large);
    }
    {
        LyricsRequest req;
        req.track.explicit_local_file = dir.path / "Missing.lrc";
        const auto res = provider.fetch(req, {});
        assert(res.status == LyricsStatus::not_found);
        assert(res.error.code == ErrorCode::file_not_found);
    }

    // 5. Path traversal characters in metadata cannot escape directory.
    const auto safe_path = sanitize_filename_component("../../etc/passwd");
    assert(safe_path == "_.._etc_passwd");
    assert(safe_path.find('/') == std::string::npos && safe_path.find('\\') == std::string::npos);
    assert(sanitize_filename_component("CON") == "_CON");
}

void test_cache_expiration_and_eviction() {
    ManualClock clock;
    CacheOptions opts;
    opts.max_entries = 2;
    opts.synced_ttl = 60s;
    opts.negative_ttl = 10s;
    LyricsCache cache(opts, [&]() { return clock.now(); });

    LyricsRequest r1{{1, 1, "One", "A", "", 100s}};
    LyricsRequest r1_live{{1, 2, "One (Live)", "A", "", 100s}};
    LyricsRequest r2{{1, 3, "Two", "A", "", 100s}};
    LyricsRequest r3{{1, 4, "Three", "A", "", 100s}};

    LyricsResult res_synced;
    res_synced.status = LyricsStatus::synced;
    res_synced.provider = ProviderKind::lrclib;
    res_synced.document = std::make_shared<const LyricsDocument>(parse_lrc("[00:01.00]Synced\n").document);

    LyricsResult res_miss;
    res_miss.status = LyricsStatus::not_found;
    res_miss.provider = ProviderKind::lrclib;

    const auto k1 = LyricsCache::make_key(r1, true);
    const auto k1_live = LyricsCache::make_key(r1_live, true);
    const auto k2 = LyricsCache::make_key(r2, true);
    const auto k3 = LyricsCache::make_key(r3, true);
    assert(!(k1 == k1_live)); // Version distinctions preserved in cache keys.

    cache.put(k1, res_synced);
    cache.put(k2, res_miss);
    assert(cache.size() == 2);

    // Negative TTL expires after 10s, synced remains fresh.
    clock.advance(15s);
    assert(!cache.get(k2, r2.track).has_value());
    assert(cache.get(k1, r1.track).has_value());

    // LRU eviction: add k2 and k3 with max_entries=2; k1 stays touched if accessed first.
    cache.put(k2, res_synced);
    assert(cache.get(k1, r1.track).has_value()); // Refreshes k1 as MRU
    cache.put(k3, res_synced);                   // Evicts k2 (LRU)
    assert(cache.size() == 2);
    assert(cache.get(k1, r1.track).has_value());
    assert(!cache.get(k2, r2.track).has_value());
    assert(cache.get(k3, r3.track).has_value());

    // Transient errors must never be cached.
    LyricsResult err_res;
    err_res.status = LyricsStatus::rate_limited;
    cache.put(k2, err_res);
    assert(!cache.get(k2, r2.track).has_value());
}

void test_service_lifecycle_dedup_cancel_rate_limit_and_shutdown() {
    ManualClock clock;

    // 1. Privacy default: online disabled, zero threads created initially.
    {
        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            assert(false && "Online transport must never run when online retrieval is disabled");
            return HttpResponse{};
        });
        LyricsServiceConfig cfg;
        cfg.online_enabled = false;
        LyricsService svc(cfg, {std::make_shared<LrcLibProvider>(LrcLibConfig{}, mock)},
                          [&]() { return clock.now(); });
        assert(svc.worker_count() == 0);

        std::promise<LyricsResult> p;
        svc.request({{1, 1, "Track", "Artist", "", 180s}}, [&](LyricsResult r) { p.set_value(std::move(r)); });
        const auto res = p.get_future().get();
        assert(res.status == LyricsStatus::not_found);
        assert(res.error.code == ErrorCode::disabled);
        assert(svc.worker_count() == 0);
        assert(mock->total_calls() == 0);
    }

    // 2. Request deduplication & bounded concurrency (max 2 workers across 6 requests).
    {
        std::mutex gate_mu;
        std::condition_variable gate_cv;
        bool release = false;

        auto mock = std::make_shared<MockHttpTransport>([&](const HttpRequest& req, std::stop_token) {
            {
                std::unique_lock lk(gate_mu);
                gate_cv.wait(lk, [&]() { return release; });
            }
            HttpResponse resp;
            resp.status_code = 200;
            resp.body = R"({"id": 50, "trackName": "Dedup", "artistName": "Artist", "duration": 180, "syncedLyrics": "[00:01.00]Hello"})";
            if (req.url.find("TrackB") != std::string::npos) {
                resp.body = R"({"id": 51, "trackName": "TrackB", "artistName": "Artist", "duration": 180, "syncedLyrics": "[00:01.00]B"})";
            } else if (req.url.find("TrackC") != std::string::npos) {
                resp.body = R"({"id": 52, "trackName": "TrackC", "artistName": "Artist", "duration": 180, "syncedLyrics": "[00:01.00]C"})";
            } else if (req.url.find("TrackD") != std::string::npos) {
                resp.body = R"({"id": 53, "trackName": "TrackD", "artistName": "Artist", "duration": 180, "syncedLyrics": "[00:01.00]D"})";
            }
            return resp;
        });

        LyricsServiceConfig cfg;
        cfg.online_enabled = true;
        cfg.max_concurrent_requests = 2;
        LyricsService svc(cfg, {std::make_shared<LrcLibProvider>(LrcLibConfig{}, mock)},
                          [&]() { return clock.now(); });

        std::atomic<int> done{0};
        std::mutex res_mu;
        std::condition_variable res_cv;

        auto on_done = [&](LyricsResult r) {
            if (!r.has_lyrics()) fprintf(stderr,"status=%d code=%d %s\n",int(r.status),int(r.error.code),r.error.message.c_str());
            assert(r.status == LyricsStatus::synced);
            if (done.fetch_add(1) + 1 == 6) {
                std::lock_guard lk(res_mu);
                res_cv.notify_one();
            }
        };

        // 3 identical concurrent requests for "Dedup" + 3 distinct tracks.
        svc.request({{1, 1, "Dedup", "Artist", "", 180s}}, on_done);
        svc.request({{1, 2, "Dedup", "Artist", "", 180s}}, on_done);
        svc.request({{1, 3, "Dedup", "Artist", "", 180s}}, on_done);
        svc.request({{1, 4, "TrackB", "Artist", "", 180s}}, on_done);
        svc.request({{1, 5, "TrackC", "Artist", "", 180s}}, on_done);
        svc.request({{1, 6, "TrackD", "Artist", "", 180s}}, on_done);

        {
            std::lock_guard lk(gate_mu);
            release = true;
        }
        gate_cv.notify_all();

        {
            std::unique_lock lk(res_mu);
            assert(res_cv.wait_for(lk, 5s, [&]() { return done.load() == 6; }));
        }
        // Only 4 HTTP calls (3 Dedup coalesced into 1), max 2 concurrent.
        assert(mock->total_calls() == 4);
        assert(mock->max_concurrent_calls() <= 2);
        assert(svc.worker_count() <= 2);
    }

    // 3. Rapid track changes & stale response rejection + stop_token cancellation.
    {
        std::mutex mu;
        std::condition_variable cv;
        bool track1_entered = false;
        std::atomic<bool> track1_saw_stop{false};

        auto mock = std::make_shared<MockHttpTransport>([&](const HttpRequest& req, std::stop_token stop) {
            if (req.url.find("Track1") != std::string::npos) {
                {
                    std::lock_guard lk(mu);
                    track1_entered = true;
                }
                cv.notify_one();
                for (int i = 0; i < 100 && !stop.stop_requested(); ++i) {
                    std::this_thread::sleep_for(5ms);
                }
                track1_saw_stop.store(stop.stop_requested());
                HttpResponse r;
                r.status_code = 200;
                r.body = R"({"id": 71, "trackName": "Track1", "artistName": "Artist", "duration": 180, "syncedLyrics": "[00:01.00]Stale Track1"})";
                return r;
            }
            HttpResponse r;
            r.status_code = 200;
            r.body = R"({"id": 73, "trackName": "Track3", "artistName": "Artist", "duration": 180, "syncedLyrics": "[00:01.00]Fresh Track3"})";
            return r;
        });

        LyricsServiceConfig cfg;
        cfg.online_enabled = true;
        cfg.max_concurrent_requests = 2;
        LyricsService svc(cfg, {std::make_shared<LrcLibProvider>(LrcLibConfig{}, mock)},
                          [&]() { return clock.now(); });

        std::atomic<int> stale_callbacks{0};
        std::promise<LyricsResult> p3;

        svc.request_active({{10, 1, "Track1", "Artist", "", 180s}}, [&](LyricsResult) {
            stale_callbacks.fetch_add(1);
        });
        {
            std::unique_lock lk(mu);
            assert(cv.wait_for(lk, 2s, [&]() { return track1_entered; }));
        }
        svc.request_active({{10, 2, "Track2", "Artist", "", 180s}}, [&](LyricsResult) {
            stale_callbacks.fetch_add(1);
        });
        svc.request_active({{10, 3, "Track3", "Artist", "", 180s}}, [&](LyricsResult r) {
            p3.set_value(std::move(r));
        });

        const auto res3 = p3.get_future().get();
        assert(res3.status == LyricsStatus::synced);
        assert(res3.requested_track.track_nonce == 3);
        assert(res3.document->lines[0].text == "Fresh Track3");
        svc.shutdown();
        assert(stale_callbacks.load() == 0);
        assert(track1_saw_stop.load());
    }

    // 4. Respect server delays beyond the local backoff cap.
    for (int status : {429,503}) {
        std::atomic<bool> fail_429{true};
        auto mock = std::make_shared<MockHttpTransport>([&](const HttpRequest&, std::stop_token) {
            HttpResponse r;
            if (fail_429.load()) {
                r.status_code = status;
                r.retry_after = 7200s;
                return r;
            }
            r.status_code = 200;
            r.body = R"({"id": 88, "trackName": "Recovered", "artistName": "Artist", "duration": 180, "syncedLyrics": "[00:01.00]Back online"})";
            return r;
        });

        LyricsServiceConfig cfg;
        cfg.online_enabled = true;
        LyricsService svc(cfg, {std::make_shared<LrcLibProvider>(LrcLibConfig{}, mock)},
                          [&]() { return clock.now(); });

        std::promise<LyricsResult> p1;
        svc.request({{1, 1, "Recovered", "Artist", "", 180s}}, [&](LyricsResult r) { p1.set_value(std::move(r)); });
        const auto r1 = p1.get_future().get();
        assert(r1.status == LyricsStatus::rate_limited);
        assert(mock->total_calls() == 1);
        assert(svc.rate_limit_remaining().value() >= 7200s);
        clock.advance(7199s);

        // Subsequent request during backoff does not touch transport.
        std::promise<LyricsResult> p2;
        svc.request({{1, 2, "Recovered", "Artist", "", 180s}}, [&](LyricsResult r) { p2.set_value(std::move(r)); });
        const auto r2 = p2.get_future().get();
        assert(r2.status == LyricsStatus::rate_limited);
        assert(mock->total_calls() == 1);

        // Past the full delay and up to one second of jitter.
        clock.advance(2s);
        fail_429.store(false);
        std::promise<LyricsResult> p3;
        svc.request({{1, 3, "Recovered", "Artist", "", 180s}}, [&](LyricsResult r) { p3.set_value(std::move(r)); });
        const auto r3 = p3.get_future().get();
        assert(r3.status == LyricsStatus::synced);
        assert(mock->total_calls() == 2);
        assert(!svc.rate_limit_remaining().has_value());
    }

    // 5. Disabling online retrieval mid-flight & clean shutdown.
    {
        std::mutex mu;
        std::condition_variable cv;
        bool entered = false;
        auto mock = std::make_shared<MockHttpTransport>([&](const HttpRequest&, std::stop_token stop) {
            {
                std::lock_guard lk(mu);
                entered = true;
            }
            cv.notify_one();
            for (int i = 0; i < 200 && !stop.stop_requested(); ++i) {
                std::this_thread::sleep_for(5ms);
            }
            HttpResponse r;
            r.status_code = 200;
            r.body = R"({"id": 99, "trackName": "Late", "artistName": "Artist", "duration": 180, "syncedLyrics": "[00:01.00]Should not publish"})";
            return r;
        });

        LyricsServiceConfig cfg;
        cfg.online_enabled = true;
        LyricsService svc(cfg, {std::make_shared<LrcLibProvider>(LrcLibConfig{}, mock)},
                          [&]() { return clock.now(); });

        std::promise<LyricsResult> p;
        svc.request({{1, 1, "Late", "Artist", "", 180s}}, [&](LyricsResult r) { p.set_value(std::move(r)); });
        {
            std::unique_lock lk(mu);
            assert(cv.wait_for(lk, 2s, [&]() { return entered; }));
        }
        svc.set_online_enabled(false);
        const auto res = p.get_future().get();
        assert(res.status == LyricsStatus::cancelled);
        assert(res.error.code == ErrorCode::disabled);
        assert(!res.has_lyrics());
    }

    // 6. Explicit cancel() and safe shutdown while blocked.
    {
        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token stop) {
            while (!stop.stop_requested()) {
                std::this_thread::sleep_for(5ms);
            }
            HttpResponse r;
            r.transport_error = ErrorCode::cancelled;
            return r;
        });
        LyricsServiceConfig cfg;
        cfg.online_enabled = true;
        LyricsService svc(cfg, {std::make_shared<LrcLibProvider>(LrcLibConfig{}, mock)},
                          [&]() { return clock.now(); });

        std::promise<LyricsResult> p;
        const auto id = svc.request({{1, 1, "CancelMe", "Artist", "", 180s}}, [&](LyricsResult r) {
            p.set_value(std::move(r));
        });
        svc.cancel(id);
        const auto res = p.get_future().get();
        assert(res.status == LyricsStatus::cancelled);

        // Enqueue another blocked task and destroy service immediately -> must join cleanly.
        svc.request({{1, 2, "ShutdownBlock", "Artist", "", 180s}}, [](LyricsResult) {});
    }

    // 7. Local-first priority, offline local support, invalidate_session, and WinHTTP transport validation.
    {
        TempDirGuard dir("waveledge_svc_local");
        write_bytes_file(dir.path / "Synth - LocalHit.lrc", "[00:01.00]Local lyric line\n");
        auto local = std::make_shared<LocalLyricsProvider>(LocalProviderConfig{dir.path});

        auto mock = std::make_shared<MockHttpTransport>([](const HttpRequest&, std::stop_token) {
            HttpResponse r;
            r.status_code = 200;
            r.body = R"({"id": 200, "trackName": "OnlineOnly", "artistName": "Synth", "duration": 180, "syncedLyrics": "[00:01.00]<00:01.00>Enhanced <00:01.50>online"})";
            return r;
        });
        auto online = std::make_shared<LrcLibProvider>(LrcLibConfig{}, mock);

        LyricsServiceConfig cfg;
        cfg.online_enabled = false;
        LyricsService svc(cfg, {local, online}, [&]() { return clock.now(); });

        // Local hit works even while online retrieval is disabled.
        std::promise<LyricsResult> p_local;
        svc.request({{5, 1, "LocalHit", "Synth", "", 180s}}, [&](LyricsResult r) {
            p_local.set_value(std::move(r));
        });
        const auto r_local = p_local.get_future().get();
        assert(r_local.status == LyricsStatus::synced);
        assert(r_local.provider == ProviderKind::local_directory);
        assert(mock->total_calls() == 0);

        // Enable online: LocalHit STILL resolves locally with 0 HTTP calls; OnlineOnly fetches Enhanced LRC.
        svc.set_online_enabled(true);
        std::promise<LyricsResult> p_local2;
        svc.request({{5, 2, "LocalHit", "Synth", "", 180s}}, [&](LyricsResult r) {
            p_local2.set_value(std::move(r));
        });
        assert(p_local2.get_future().get().from_cache);
        assert(mock->total_calls() == 0);

        std::promise<LyricsResult> p_online;
        svc.request({{5, 3, "OnlineOnly", "Synth", "", 180s}}, [&](LyricsResult r) {
            p_online.set_value(std::move(r));
        });
        const auto r_online = p_online.get_future().get();
        assert(r_online.status == LyricsStatus::synced);
        assert(r_online.document->kind == SyncKind::word_synced);
        assert(mock->total_calls() == 1);

        // Synchronous cache lookup returns immediately.
        const auto cached = svc.lookup_cached({{5, 4, "OnlineOnly", "Synth", "", 180s}});
        assert(cached.has_value() && cached->from_cache);

        // Disabling online invalidates online cached entries while preserving local entries.
        svc.set_online_enabled(false);
        assert(!svc.lookup_cached({{5, 5, "OnlineOnly", "Synth", "", 180s}}).has_value());
        assert(svc.lookup_cached({{5, 6, "LocalHit", "Synth", "", 180s}}).has_value());

        // WinHTTP local sanity checks (no external network requests): HTTPS enforcement & pre-cancelled token.
        WinHttpTransport transport;
        std::stop_source ss;
        ss.request_stop();
        const auto c_resp = transport.get({"https://lrclib.net/api/get"}, ss.get_token());
        assert(c_resp.transport_error == ErrorCode::cancelled);

        const auto insecure_resp = transport.get({"http://example.com/api/get"}, {});
        assert(insecure_resp.transport_error == ErrorCode::tls_error);
        transport.close();
    }
}

} // namespace

int main() {
    LyricsRequest key{{1,1,"title","artist","",Timestamp::max()}};
    auto k=LyricsCache::make_key(key,true);
    key.allow_search_fallback=false;
    assert(k!=LyricsCache::make_key(key,true));
    key.allow_search_fallback=true;
    key.directory=L"C:\\test";
    assert(k!=LyricsCache::make_key(key,true));
    const std::string yaml="lines:\n  - text: AB\n    start_ms: 9\n    end_ms: 20\n    words:\n"
        "      - text: A\n        start_ms: 9\n      - text: B\n        start_ms: 12\n";
    auto shortWords=try_parse_lyricsfile_yaml(yaml,{});
    assert(shortWords && LyricsTimeline(*shortWords).query(12ms).active_word_index==1);
    auto relative=yaml;
    relative.replace(relative.rfind("start_ms: 12"),12,"start_ms: 3");
    auto lineOnly=try_parse_lyricsfile_yaml(relative,{});
    assert(lineOnly && lineOnly->lines.front().words.empty() && lineOnly->lines.front().text=="AB");
    auto partial=try_parse_lyricsfile_yaml("lines:\n  - text: First then many more\n    start_ms: 1000\n"
        "    words:\n      - text: First\n        start_ms: 1000\n      - text: more\n        start_ms: 9000\n",{});
    assert(partial && LyricsTimeline(*partial).query(1s).word_timing==WordTiming::sparse);
    auto sustained=try_parse_lyricsfile_yaml("lines:\n  - text: A B\n    start_ms: 1000\n"
        "    words:\n      - text: A\n        start_ms: 1000\n        end_ms: 7100\n"
        "      - text: B\n        start_ms: 7200\n        end_ms: 7600\n",{});
    assert(sustained);
    LyricsTimeline genuine(*sustained);
    assert(genuine.query(7s).active_word_index==0);
    assert(!genuine.query(7100ms).active_word_index && genuine.query(7100ms).next_boundary==7200ms);
    assert(genuine.query(7200ms).active_word_index==1);
    ParseOptions limits;
    limits.limits.max_timestamp=1ms;
    assert(!try_parse_lyricsfile_yaml("lines:\n  - text: B\n    start_ms: 9\n",limits));
    limits={};
    limits.limits.max_total_words=1;
    assert(!try_parse_lyricsfile_yaml(yaml,limits));
    limits={};
    limits.limits.max_line_bytes=8;
    assert(!try_parse_lyricsfile_yaml(yaml,limits));
    test_conservative_matching();
    test_lrclib_provider_mocked_responses();
    test_local_provider();
    test_cache_expiration_and_eviction();
    test_service_lifecycle_dedup_cancel_rate_limit_and_shutdown();
    std::puts("PASS all native/lyrics Stage 05B provider tests");
    return 0;
}
