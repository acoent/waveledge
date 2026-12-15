#pragma once

#include "wave/lyrics/provider.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace wave::lyrics {

struct CacheKey {
    std::string normalized_title;
    std::string normalized_artist;
    std::string normalized_album;
    std::optional<std::int64_t> duration_seconds;
    bool allow_plain_fallback{true};
    bool online_allowed{true};
    bool search{true};
    std::filesystem::path directory;
    std::string explicit_local_file;

    [[nodiscard]] bool operator==(const CacheKey& other) const noexcept = default;
};

struct CacheKeyHash {
    [[nodiscard]] std::size_t operator()(const CacheKey& k) const noexcept;
};

struct CacheOptions {
    std::size_t max_entries = 128;
    std::size_t max_estimated_bytes = 8u * 1024u * 1024u; // 8 MiB
    std::chrono::seconds synced_ttl = std::chrono::hours{6};
    std::chrono::seconds plain_ttl = std::chrono::hours{6};
    std::chrono::seconds instrumental_ttl = std::chrono::hours{6};
    std::chrono::seconds negative_ttl = std::chrono::minutes{15}; // not_found / ambiguous
};

/// Bounded, thread-safe in-memory LRU+TTL cache. Never persists downloaded lyrics to disk.
class LyricsCache {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using ClockFn = std::function<TimePoint()>;

    explicit LyricsCache(
        CacheOptions options = {},
        ClockFn clock_fn = []() { return Clock::now(); });

    [[nodiscard]] static CacheKey make_key(
        const LyricsRequest& request,
        bool online_allowed);

    /// Looks up a fresh entry, updating LRU position andrequested_track provenance; purges expired entries.
    [[nodiscard]] std::optional<LyricsResult> get(
        const CacheKey& key,
        const TrackIdentity& requested_track);

    /// Caches cacheable statuses (synced, plain, instrumental, not_found, ambiguous).
    void put(const CacheKey& key, const LyricsResult& result);

    void clear();
    void invalidate_online_entries();
    void purge_expired();

    [[nodiscard]] std::size_t size() const;
    [[nodiscard]] std::size_t estimated_bytes() const;

private:
    struct Entry {
        CacheKey key;
        LyricsResult result;
        TimePoint expires_at;
        std::size_t bytes{};
    };

    CacheOptions options_;
    ClockFn clock_;
    mutable std::mutex mutex_;
    std::list<Entry> lru_;
    std::unordered_map<CacheKey, std::list<Entry>::iterator, CacheKeyHash> index_;
    std::size_t total_bytes_{0};

    [[nodiscard]] std::optional<std::chrono::seconds> ttl_for_status(LyricsStatus status) const noexcept;
    [[nodiscard]] static std::size_t estimate_bytes(const LyricsResult& res) noexcept;
    void evict_if_needed();
    void erase_it(std::list<Entry>::iterator it);
};

} // namespace wave::lyrics
