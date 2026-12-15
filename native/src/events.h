#pragma once
#include "media.h"

namespace wave {
struct Properties {
    uint64_t revision{};
    std::wstring title, artist, album;
    int track{};
    std::wstring albumArtist, subtitle;
    bool operator==(Properties const&) const = default;
};
// A media-properties notification is only a fence. Compare the confirmed
// recording before invalidating its clock and its track-scoped preferences.
inline void acceptProperties(State& s,Properties& prior,Properties incoming) {
    bool notified=s.metadataPending;
    s.metadataPending=false;
    if (incoming.title.empty()) {
        s.title.clear();
        s.artist.clear();
        s.album.clear();
        s.albumArtist.clear();
        s.subtitle.clear();
        s.cover.reset();
        return; // retain the last known identity for a delayed refresh
    }
    bool different=prior.title!=incoming.title ||
        (!prior.artist.empty() && !incoming.artist.empty() && prior.artist!=incoming.artist) ||
        (!prior.album.empty() && !incoming.album.empty() && prior.album!=incoming.album) ||
        (prior.track && incoming.track && prior.track!=incoming.track);
    if (different) s.changeTrack();
    else {
        if (notified) s.navigating=false;
        if (incoming.artist.empty()) incoming.artist=prior.artist;
        if (incoming.album.empty()) incoming.album=prior.album;
        if (incoming.albumArtist.empty()) incoming.albumArtist=prior.albumArtist;
        if (incoming.subtitle.empty()) incoming.subtitle=prior.subtitle;
        if (!incoming.track) incoming.track=prior.track;
    }
    prior=std::move(incoming);
    s.title=prior.title;
    s.artist=prior.artist;
    s.album=prior.album;
    s.albumArtist=prior.albumArtist;
    s.subtitle=prior.subtitle;
}
struct Artwork {
    uint64_t revision{};
    std::shared_ptr<const Cover> pixels;
};

// Callbacks own only this wakeup object, never the window or session.
struct Signals {
    std::shared_ptr<Inbox> inbox;
    std::mutex& lock;
    std::condition_variable_any& cv;
    bool& pending;
    uint64_t binding{}, trackEvents{}, pulse{};
    explicit Signals(std::shared_ptr<Inbox> owner) : inbox(std::move(owner)),lock(inbox->lock),
        cv(inbox->cv), pending(inbox->pending) {
        std::lock_guard guard(lock);
        pending = true;
    }
    uint64_t revision = 1;
    std::optional<Properties> properties;
    std::optional<Artwork> artwork;
    std::chrono::steady_clock::time_point watchdog = std::chrono::steady_clock::now()+std::chrono::seconds(15);
    template<class T> void deliver(std::optional<T>& slot, T value) {
        std::lock_guard guard(lock);
        if (revision != value.revision) return;
        slot = std::move(value);
        pending = true;
        cv.notify_one();
    }
    void signal(bool metadata, uint64_t from=0) {
        std::lock_guard guard(lock);
        if (from && from!=binding) return;
        ++pulse;
        if (metadata && from) ++trackEvents;
        pending = true;
        if (metadata) ++revision;
        cv.notify_one();
    }
    bool current(uint64_t id) {
        std::lock_guard guard(lock);
        return revision == id;
    }
    uint64_t next(std::stop_token stop, Time audioDue) {
        std::unique_lock guard(lock);
        // Recover missed events, absent providers and failed property reads.
        cv.wait_until(guard, stop, std::min(watchdog,audioDue), [&]{ return pending || !inbox->commands.empty(); });
        if (std::chrono::steady_clock::now() >= watchdog) {
            ++revision;
            watchdog = std::chrono::steady_clock::now()+std::chrono::seconds(15);
        }
        pending = false;
        return revision;
    }
};


}
