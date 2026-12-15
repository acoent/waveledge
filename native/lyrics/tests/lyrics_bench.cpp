#include "wave/lyrics/lyrics.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

namespace {
using namespace wave::lyrics;
using Clock = std::chrono::steady_clock;

std::string make_synthetic_standard_lrc(std::size_t line_count) {
    std::string out =
        "[ti:Synthetic Benchmark Track]\n"
        "[ar:Waveledge Bench]\n"
        "[al:Stage 04B]\n"
        "[offset:+120]\n";
    out.reserve(line_count * 48);
    char buf[64];
    for (std::size_t i = 0; i < line_count; ++i) {
        const std::size_t total_ms = (i + 1) * 2500u;
        const std::size_t mins = total_ms / 60'000u;
        const std::size_t secs = (total_ms / 1000u) % 60u;
        const std::size_t cs = (total_ms % 1000u) / 10u;
        const int n = std::snprintf(
            buf,
            sizeof(buf),
            "[%02zu:%02zu.%02zu]Synthetic lyric line %zu with UTF-8 \xC3\xA9\n",
            mins,
            secs,
            cs,
            i);
        out.append(buf, static_cast<std::size_t>(n));
    }
    return out;
}

std::string make_synthetic_enhanced_lrc(std::size_t line_count, std::size_t words_per_line) {
    std::string out = "[ti:Synthetic Enhanced Track]\n[ar:Waveledge Bench]\n";
    out.reserve(line_count * words_per_line * 20);
    char buf[64];
    for (std::size_t i = 0; i < line_count; ++i) {
        const std::size_t base_ms = (i + 1) * 3000u;
        const std::size_t mins = base_ms / 60'000u;
        const std::size_t secs = (base_ms / 1000u) % 60u;
        const std::size_t ms = base_ms % 1000u;
        int n = std::snprintf(buf, sizeof(buf), "[%02zu:%02zu.%03zu]", mins, secs, ms);
        out.append(buf, static_cast<std::size_t>(n));
        for (std::size_t w = 0; w < words_per_line; ++w) {
            const std::size_t w_ms = base_ms + w * 250u;
            const std::size_t wm = w_ms / 60'000u;
            const std::size_t ws = (w_ms / 1000u) % 60u;
            const std::size_t wms = w_ms % 1000u;
            n = std::snprintf(buf, sizeof(buf), "<%02zu:%02zu.%03zu>word%zu ", wm, ws, wms, w);
            out.append(buf, static_cast<std::size_t>(n));
        }
        out.push_back('\n');
    }
    return out;
}

} // namespace

int main() {
    volatile std::size_t sink = 0;

    // 1. Standard 80-line LRC parse throughput.
    {
        const std::string doc = make_synthetic_standard_lrc(80);
        constexpr int kIterations = 2000;
        const auto t0 = Clock::now();
        for (int i = 0; i < kIterations; ++i) {
            auto r = parse_lrc(doc);
            sink += r.document.lines.size();
        }
        const auto dt = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        const double us_per_parse = (dt * 1000.0) / kIterations;
        const double mb_per_sec =
            (static_cast<double>(doc.size()) * kIterations / (1024.0 * 1024.0)) / (dt / 1000.0);
        std::printf(
            "parse_lrc standard (80 lines, %zu bytes): %.2f us/parse (%.1f MiB/s)\n",
            doc.size(),
            us_per_parse,
            mb_per_sec);
    }

    // 2. Enhanced 120-line x 8-word LRC parse throughput.
    {
        const std::string doc = make_synthetic_enhanced_lrc(120, 8);
        constexpr int kIterations = 500;
        const auto t0 = Clock::now();
        for (int i = 0; i < kIterations; ++i) {
            auto r = parse_lrc(doc);
            sink += r.document.lines.size();
        }
        const auto dt = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        const double us_per_parse = (dt * 1000.0) / kIterations;
        const double mb_per_sec =
            (static_cast<double>(doc.size()) * kIterations / (1024.0 * 1024.0)) / (dt / 1000.0);
        std::printf(
            "parse_lrc enhanced (120 lines x 8 words, %zu bytes): %.2f us/parse (%.1f MiB/s)\n",
            doc.size(),
            us_per_parse,
            mb_per_sec);
    }

    // 2b. Plain 120-line parse throughput.
    {
        std::string plain;
        plain.reserve(120 * 40);
        for (int i = 0; i < 120; ++i) {
            plain.append("Synthetic plain lyric stanza line\n");
        }
        constexpr int kIterations = 2000;
        const auto t0 = Clock::now();
        for (int i = 0; i < kIterations; ++i) {
            auto r = parse_plain(plain);
            sink += r.document.plain_lines.size();
        }
        const auto dt = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        const double us_per_parse = (dt * 1000.0) / kIterations;
        const double mb_per_sec =
            (static_cast<double>(plain.size()) * kIterations / (1024.0 * 1024.0)) / (dt / 1000.0);
        std::printf(
            "parse_plain (120 lines, %zu bytes): %.2f us/parse (%.1f MiB/s)\n",
            plain.size(),
            us_per_parse,
            mb_per_sec);
    }

    // 3. Timeline query latency (large 2000-line word-synced document).
    {
        const std::string doc = make_synthetic_enhanced_lrc(2000, 8);
        auto parsed = parse_lrc(doc);
        auto tl = std::make_shared<const LyricsTimeline>(std::move(parsed.document));
        LyricsSynchronizer sync(tl);

        const Timestamp max_pos{2000 * 3000 + 3000};
        std::mt19937 rng(12345);
        std::uniform_int_distribution<long long> dist(0, max_pos.count());

        constexpr int kQueries = 200'000;
        std::vector<Timestamp> random_positions(kQueries);
        for (int i = 0; i < kQueries; ++i) {
            random_positions[i] = Timestamp{dist(rng)};
        }

        // Stateless binary search random seek.
        const auto t0 = Clock::now();
        for (int i = 0; i < kQueries; ++i) {
            const auto snap = tl->query(random_positions[i]);
            sink += snap.current_line_index.value_or(0) + snap.active_word_index.value_or(0);
        }
        const auto dt_random = std::chrono::duration<double, std::nano>(Clock::now() - t0).count();
        std::printf(
            "LyricsTimeline::query random seek (2000 lines, 8 words/line): %.1f ns/query\n",
            dt_random / kQueries);

        // Sequential playback via LyricsSynchronizer (100 ms steps).
        const auto t1 = Clock::now();
        for (int i = 0; i < kQueries; ++i) {
            const Timestamp pos{(static_cast<long long>(i) * 100) % max_pos.count()};
            const auto snap = sync.update(pos);
            sink += snap.current_line_index.value_or(0) + snap.active_word_index.value_or(0);
        }
        const auto dt_seq = std::chrono::duration<double, std::nano>(Clock::now() - t1).count();
        std::printf(
            "LyricsSynchronizer::update sequential (2000 lines, 8 words/line): %.1f ns/query\n",
            dt_seq / kQueries);
    }

    // 4. Conservative track matching (20 candidates per /api/search).
    {
        TrackIdentity query{1, 1, "Aurora Horizon", "Synth Ensemble", "Night Sky", std::chrono::seconds{205}};
        std::vector<TrackCandidate> candidates;
        candidates.reserve(20);
        for (int i = 0; i < 18; ++i) {
            candidates.push_back(TrackCandidate{
                std::to_string(i),
                (i % 2 == 0) ? "Aurora Horizon (Live)" : "Aurora Horizon (Remix)",
                "Synth Ensemble",
                "Live",
                std::chrono::seconds{205 + i},
                false,
                false,
                true,
                true,
                "fp" + std::to_string(i)});
        }
        candidates.push_back(TrackCandidate{"18", "Aurora Horizon", "Synth Ensemble", "Greatest Hits", std::chrono::seconds{206}, false, false, true, true, "main"});
        candidates.push_back(TrackCandidate{"19", "Aurora Horizon", "Synth Ensemble", "Night Sky", std::chrono::seconds{205}, false, true, true, true, "main"});

        constexpr int kIter = 2000;
        const auto t0 = Clock::now();
        for (int i = 0; i < kIter; ++i) {
            const auto sel = select_best_candidate(query, candidates);
            sink += sel.selected_index.value_or(0);
        }
        const auto dt = std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
        std::printf("select_best_candidate (20 candidates): %.2f us/selection\n", dt / kIter);
    }

    // 5. In-memory cache hit latency.
    {
        LyricsCache cache;
        LyricsRequest req{{1, 1, "Aurora Horizon", "Synth Ensemble", "Night Sky", std::chrono::seconds{205}}};
        LyricsResult res;
        res.status = LyricsStatus::synced;
        res.provider = ProviderKind::lrclib;
        res.document = std::make_shared<const LyricsDocument>(parse_lrc("[00:01.00]Line\n").document);
        const auto key = LyricsCache::make_key(req, true);
        cache.put(key, res);

        constexpr int kHits = 20'000;
        const auto t0 = Clock::now();
        for (int i = 0; i < kHits; ++i) {
            auto hit = cache.get(key, req.track);
            if (hit) sink += hit->document->lines.size();
        }
        const auto dt = std::chrono::duration<double, std::nano>(Clock::now() - t0).count();
        std::printf("LyricsCache::get hit: %.1f ns/lookup\n", dt / kHits);
    }

    std::printf("sink=%zu\n", static_cast<std::size_t>(sink));
    return 0;
}
