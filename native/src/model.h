#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace wave {
using Time = std::chrono::steady_clock::time_point;
enum class Status { unavailable, empty, unknown, playing, paused, stopped, changing };
struct Sample {
    double position{}, duration{}; // seconds relative to media start, zero duration means unknown
    int64_t timestamp{};           // source ticks, used only for ordering
    Time received{};
};

// Project an initial GSMTC observation from its source time. Reject ages
// inconsistent with the remaining media, missing dates and future clocks.
inline Time initialAnchor(Sample const& s,int64_t utcTicks,Status status,double rate) {
    if (status!=Status::playing || s.timestamp<=0 || utcTicks<=s.timestamp ||
        !std::isfinite(rate) || rate<=0 || s.duration<=s.position) return s.received;
    auto ticks=utcTicks-s.timestamp;
    if (ticks>86400LL*10000000 || double(ticks)*rate/1e7>s.duration-s.position)
        return s.received;
    return s.received-std::chrono::nanoseconds(ticks*100);
}

class PlaybackClock {
    Sample anchor{};
    double rate{};
    bool valid{};
public:
    double speed() const { return rate; }
    bool available() const { return valid; }
    double reported() const { return lastReported; }
    int64_t stamp() const { return anchor.timestamp; }
    double duration() const { return anchor.duration; }
    double position(Time now) const {
        double elapsed = std::max(0., std::chrono::duration<double>(now-anchor.received).count());
        double p = std::max(0., anchor.position + elapsed * rate);
        return duration() > 0 ? std::min(p, duration()) : p;
    }
    bool moving(Time now) const {
        return valid && rate > 0 && duration() > 0 && position(now) < duration();
    }
    void update(std::optional<Sample> sample, Status status, double speed, Time now, bool seeking=false) {
        // Duplicate timestamps can accompany play/pause. Preserve the projected
        // position through a rate change instead of restarting from old data.
        if (sample && (!std::isfinite(sample->position) || !std::isfinite(sample->duration) ||
            (sample->duration>0 && sample->position>sample->duration))) sample.reset();
        // Whole-second providers can restamp a quantized position several
        // times inside its second. Keep the fractional progress in that case.
        // A command, rewind, rate transition or changed value wins immediately.
        if (!seeking && sample && valid && status==Status::playing && rate>0 && rate==speed &&
            sample->timestamp>anchor.timestamp && sample->position==lastReported &&
            sample->duration==duration() && std::floor(position(now))==lastReported &&
            std::floor(lastReported)==lastReported) {
            anchor.timestamp=sample->timestamp;
            sample.reset();
        }
        if (sample && (!valid || sample->timestamp > anchor.timestamp ||
            (sample->timestamp==anchor.timestamp &&
             (sample->position != lastReported || sample->duration != duration())))) {
            anchor = *sample;
            valid = true;
            lastReported = anchor.position;
        } else {
            anchor.position = position(now);
            anchor.received = now;
        }
        if (status != Status::changing)
            rate = status == Status::playing && std::isfinite(speed) ? speed : 0.;
    }
private:
    double lastReported{};
};

struct Cover {
    static constexpr unsigned size = 192;
    std::vector<uint8_t> bgra;
};
struct Capabilities {
    bool play{}, pause{}, toggle{}, previous{}, next{}, shuffle{}, seek{};
};
struct Audio {
    std::wstring instance;
    float level{};
    bool muted{};
    explicit operator bool() const { return !instance.empty(); }
};
struct State {
    uint64_t session{}, track{}, completed{}, failed{};
    Capabilities caps;
    std::optional<bool> shuffle;
    Audio audio;
    int64_t start{}, end{}, minimum{}, maximum{}; // absolute 100 ns ticks
    bool navigating{}, transitional{}, previousRequested{}, metadataPending{};
    uint64_t seekFence{}; // discontinuities can invalidate gestures without changing songs
    void observeTimeline(std::optional<Sample> sample,double rate,Time now,bool seeking=false) {
        // Previous can restart the same item without a metadata event.
        // Only a newer, backwards observation clears this particular fence.
        if (navigating && previousRequested && sample && clock.available() &&
            sample->timestamp>clock.stamp() && sample->position<clock.reported())
            navigating=false;
        clock.update(sample,transitional?Status::changing:status,rate,now,seeking);
    }

    Status status = Status::empty;
    std::wstring title, artist, album, albumArtist, subtitle;
    std::shared_ptr<const Cover> cover;
    PlaybackClock clock;
    uint64_t generation{};
    void observeStatus(Status value) {
        transitional = value==Status::changing;
        if (!transitional) status = value;
    }
    void changeTrack() {
        ++track;
        title.clear();
        artist.clear();
        album.clear();
        albumArtist.clear();
        subtitle.clear();
        cover.reset();
        clock = {};
        navigating = false;
    }
    void reset(Status next) {
        auto id = generation + 1;
        *this = {};
        generation = id;
        status = next;
    }
    bool attach(uint64_t id, std::shared_ptr<const Cover> art) {
        if (id != generation) return false;
        cover = std::move(art);
        return true;
    }
};
}
