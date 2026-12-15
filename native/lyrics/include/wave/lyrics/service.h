#pragma once

#include "wave/lyrics/cache.h"
#include "wave/lyrics/provider.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace wave::lyrics {

using RequestId = std::uint64_t;
using LyricsCallback = std::function<void(LyricsResult)>;

struct LyricsServiceConfig {
    /// Online retrieval is explicitly opt-in and disabled by default.
    bool online_enabled{false};
    std::size_t max_concurrent_requests{2};
    std::size_t max_pending_requests{32};
    std::chrono::seconds default_rate_limit_backoff{30};
    std::chrono::seconds max_rate_limit_backoff{600};
    CacheOptions cache_options{};
};

/// Coordinates local/online lyrics providers, in-memory caching, request deduplication,
/// generation-based stale rejection, bounded concurrency, backoff, and safe shutdown.
/// Owns no continuous polling loop or timer; creates worker threads lazily on demand.
class LyricsService {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using ClockFn = std::function<TimePoint()>;

    explicit LyricsService(
        LyricsServiceConfig config = {},
        std::vector<std::shared_ptr<ILyricsProvider>> providers = {},
        ClockFn clock_fn = []() { return Clock::now(); });

    ~LyricsService();

    LyricsService(const LyricsService&) = delete;
    LyricsService& operator=(const LyricsService&) = delete;

    /// Enables or disables online providers. Disabling cancels active online lookups,
    /// clears online cached entries, and blocks new online requests immediately.
    void set_online_enabled(bool enabled);
    [[nodiscard]] bool is_online_enabled() const noexcept;

    /// Synchronous, non-blocking cache peek (returns std::nullopt on miss or expired entry).
    [[nodiscard]] std::optional<LyricsResult> lookup_cached(const LyricsRequest& request);

    /// Submits a deduplicated asynchronous lyrics lookup. Cache hits may invoke `callback`
    /// synchronously before returning (with no internal locks held).
    RequestId request(const LyricsRequest& request, LyricsCallback callback);

    /// Submits a lookup for the currently active playback track, superseding and cancelling
    /// any previous active-track lookup so obsolete results never publish to the UI.
    RequestId request_active(const LyricsRequest& request, LyricsCallback callback);

    /// Cancels a specific pending request by ID.
    void cancel(RequestId id);

    /// Cancels the current active-track lookup (e.g. when playback clears/stops).
    void cancel_active();

    /// Cancels all pending requests belonging to an obsolete media session ID.
    void invalidate_session(std::uint64_t session_id);

    /// Returns the current active-track generation counter.
    [[nodiscard]] std::uint64_t active_generation() const noexcept;

    /// Returns number of lazily created worker threads (0 before first uncached async request).
    [[nodiscard]] std::size_t worker_count() const;

    /// Returns remaining rate-limit backoff duration if currently throttled.
    [[nodiscard]] std::optional<std::chrono::seconds> rate_limit_remaining() const;

    /// Cancels all pending work, wakes workers, and joins threads cleanly.
    void shutdown();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace wave::lyrics
