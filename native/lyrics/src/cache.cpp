#include "wave/lyrics/cache.h"
#include "wave/lyrics/matching.h"

#include <utility>

namespace wave::lyrics {
namespace {

void hash_combine(std::size_t& seed, std::size_t v) noexcept {
    seed ^= v + 0x9e3779b97f4a7c15ULL + (seed << 6u) + (seed >> 2u);
}

} // namespace

std::size_t CacheKeyHash::operator()(const CacheKey& k) const noexcept {
    std::size_t seed = 0;
    const std::hash<std::string> sh;
    hash_combine(seed, sh(k.normalized_title));
    hash_combine(seed, sh(k.normalized_artist));
    hash_combine(seed, sh(k.normalized_album));
    hash_combine(seed, k.duration_seconds.has_value()
                           ? std::hash<std::int64_t>{}(*k.duration_seconds)
                           : 0x12345678ULL);
    hash_combine(seed, static_cast<std::size_t>(k.allow_plain_fallback));
    hash_combine(seed, static_cast<std::size_t>(k.online_allowed));
    hash_combine(seed, k.search);
    hash_combine(seed, std::filesystem::hash_value(k.directory));
    hash_combine(seed, sh(k.explicit_local_file));
    return seed;
}

LyricsCache::LyricsCache(CacheOptions options, ClockFn clock_fn)
    : options_(options),
      clock_(clock_fn ? std::move(clock_fn) : []() { return Clock::now(); }) {}

CacheKey LyricsCache::make_key(const LyricsRequest& request, bool online_allowed) {
    CacheKey key;
    key.normalized_title = normalize_cache_text(request.track.title);
    key.normalized_artist = normalize_cache_text(request.track.artist);
    key.normalized_album = normalize_cache_text(request.track.album);
    if (request.track.duration && *request.track.duration > Timestamp{0}) {
        key.duration_seconds = request.track.duration->count() / 1000 + (request.track.duration->count() % 1000 >= 500);
    }
    key.allow_plain_fallback = request.allow_plain_fallback;
    key.online_allowed = online_allowed;
    key.search = request.allow_search_fallback;
    key.directory = request.directory;
    if (request.track.explicit_local_file) {
        const auto u8 = request.track.explicit_local_file->u8string();
        key.explicit_local_file.assign(
            reinterpret_cast<const char*>(u8.data()),
            u8.size());
    }
    return key;
}

std::optional<std::chrono::seconds> LyricsCache::ttl_for_status(LyricsStatus status) const noexcept {
    switch (status) {
    case LyricsStatus::synced:
        return options_.synced_ttl;
    case LyricsStatus::plain:
        return options_.plain_ttl;
    case LyricsStatus::instrumental:
        return options_.instrumental_ttl;
    case LyricsStatus::not_found:
    case LyricsStatus::ambiguous:
        return options_.negative_ttl;
    case LyricsStatus::provider_unavailable:
    case LyricsStatus::rate_limited:
    case LyricsStatus::cancelled:
        return std::nullopt;
    }
    return std::nullopt;
}

std::size_t LyricsCache::estimate_bytes(const LyricsResult& res) noexcept {
    std::size_t bytes = res.source_id.size() + res.provider_name.size() + 256u;
    if (res.document) {
        for (const auto& line : res.document->lines) {
            bytes += line.text.size() + line.words.size() * sizeof(LyricWord) + 32u;
        }
        for (const auto& plain : res.document->plain_lines) {
            bytes += plain.size() + 16u;
        }
        bytes += res.document->metadata.title.size() +
                 res.document->metadata.artist.size() +
                 res.document->metadata.album.size();
    }
    return bytes;
}

void LyricsCache::erase_it(std::list<Entry>::iterator it) {
    total_bytes_ = total_bytes_ >= it->bytes ? (total_bytes_ - it->bytes) : 0;
    index_.erase(it->key);
    lru_.erase(it);
}

void LyricsCache::evict_if_needed() {
    while (!lru_.empty() &&
           (lru_.size() > options_.max_entries ||
            total_bytes_ > options_.max_estimated_bytes)) {
        auto tail = std::prev(lru_.end());
        erase_it(tail);
    }
}

std::optional<LyricsResult> LyricsCache::get(
    const CacheKey& key,
    const TrackIdentity& requested_track) {
    std::lock_guard lock(mutex_);
    auto it = index_.find(key);
    if (it == index_.end()) {
        return std::nullopt;
    }
    const auto now = clock_();
    if (now >= it->second->expires_at) {
        erase_it(it->second);
        return std::nullopt;
    }
    lru_.splice(lru_.begin(), lru_, it->second);
    LyricsResult out = it->second->result;
    out.requested_track = requested_track;
    out.from_cache = true;
    return out;
}

void LyricsCache::put(const CacheKey& key, const LyricsResult& result) {
    const auto ttl = ttl_for_status(result.status);
    if (!ttl.has_value() || *ttl <= std::chrono::seconds{0} || options_.max_entries == 0) {
        return;
    }
    const std::size_t entry_bytes = estimate_bytes(result);
    if (entry_bytes > options_.max_estimated_bytes) {
        return;
    }

    std::lock_guard lock(mutex_);
    if (auto existing = index_.find(key); existing != index_.end()) {
        erase_it(existing->second);
    }

    LyricsResult stored = result;
    stored.from_cache = false;
    // Strip transient playback session/nonce from cached payload so future hits bind caller track cleanly.
    stored.requested_track.session_id = 0;
    stored.requested_track.track_nonce = 0;
    stored.requested_track.explicit_local_file.reset();

    const TimePoint exp = clock_() + *ttl;
    lru_.push_front(Entry{key, std::move(stored), exp, entry_bytes});
    index_[key] = lru_.begin();
    total_bytes_ += entry_bytes;
    evict_if_needed();
}

void LyricsCache::clear() {
    std::lock_guard lock(mutex_);
    lru_.clear();
    index_.clear();
    total_bytes_ = 0;
}

void LyricsCache::invalidate_online_entries() {
    std::lock_guard lock(mutex_);
    for (auto it = lru_.begin(); it != lru_.end();) {
        const bool is_local =
            it->result.provider == ProviderKind::local_file ||
            it->result.provider == ProviderKind::local_directory;
        if (it->result.provider == ProviderKind::lrclib || (!is_local && it->key.online_allowed)) {
            const auto to_erase = it++;
            erase_it(to_erase);
        } else {
            ++it;
        }
    }
}

void LyricsCache::purge_expired() {
    std::lock_guard lock(mutex_);
    const auto now = clock_();
    for (auto it = lru_.begin(); it != lru_.end();) {
        if (now >= it->expires_at) {
            const auto to_erase = it++;
            erase_it(to_erase);
        } else {
            ++it;
        }
    }
}

std::size_t LyricsCache::size() const {
    std::lock_guard lock(mutex_);
    return lru_.size();
}

std::size_t LyricsCache::estimated_bytes() const {
    std::lock_guard lock(mutex_);
    return total_bytes_;
}

} // namespace wave::lyrics
