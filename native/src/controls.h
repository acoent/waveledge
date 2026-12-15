#pragma once
#include "model.h"
#include <array>
#include <deque>
#include <limits>

namespace wave {
enum class Action { previous, play, next, shuffle, seek, mute, volume, count };
using enum Action;
inline bool navigation(Action a) { return a==previous || a==next; }
inline bool mixer(Action a) { return a==volume || a==mute; }

inline bool enabled(State const& s, Action a) {
    if (!s.session) return false;
    switch (a) {
    case previous: return s.caps.previous;
    case next: return s.caps.next;
    case play:
        return s.caps.toggle || (s.status==Status::playing ? s.caps.pause : s.caps.play);
    case shuffle: return s.caps.shuffle && s.shuffle.has_value();
    case seek: return s.caps.seek && s.end>s.start && !s.navigating && !s.metadataPending && s.clock.available();
    case mute: case volume: return bool(s.audio);
    default: return false;
    }
}
struct Command {
    Action action{};
    uint64_t ticket{}, session{}, track{};
    double fraction{};
    std::wstring audio;
    uint64_t seekFence{};
    bool targets(State const& s) const {
        return session && session==s.session && (action!=seek || (track==s.track && seekFence==s.seekFence)) &&
            (!mixer(action) || (!audio.empty() && audio==s.audio.instance));
    }
};
inline Command intent(State const& s, Action a, uint64_t ticket, double fraction=0) {
    return {a,ticket,s.session,s.track,std::clamp(fraction,0.,1.),mixer(a)?s.audio.instance:L"",s.seekFence};
}

// Single consumer. Caller owns synchronization. Never coalesce across a button.
class Queue {
    std::deque<Command> commands;
    bool closed{};
public:
    static constexpr size_t capacity = 32;
    bool push(Command cmd) {
        if (closed || !std::isfinite(cmd.fraction)) return false;
        if (!commands.empty() && cmd.action==seek && commands.back().action==seek &&
            commands.back().session==cmd.session && commands.back().track==cmd.track &&
            commands.back().seekFence==cmd.seekFence) {
            commands.back() = std::move(cmd);
            return true;
        }
        if (commands.size()>=capacity) return false;
        commands.push_back(std::move(cmd));
        return true;
    }
    bool empty() const { return commands.empty(); }
    std::optional<Command> pop() {
        if (empty()) return {};
        auto item = std::move(commands.front());
        commands.pop_front();
        return item;
    }
    void close() { closed=true; commands.clear(); }
};

struct Pending {
    std::array<Command,size_t(count)> latest{};
    void submitted(Command const& c) { latest[size_t(c.action)]=c; }
    void reconcile(State const& s) {
        // A disappearing audio instance can return under its original ID.
        // Retire its old preview permanently rather than showing it again.
        for (auto& cmd:latest)
            if (cmd.ticket && (!cmd.targets(s) || cmd.ticket<=s.completed)) cmd = {};
    }
    bool active(State const& s, Action a) const {
        auto& cmd = latest[size_t(a)];
        return cmd.ticket>s.completed && cmd.targets(s);
    }
    int focus{}; // one-based accessible child, zero for the window
    bool full{};
    std::optional<Command> drag;
    std::optional<double> preview(State const& s, Action a) const {
        if (drag && drag->action==a && drag->targets(s)) return drag->fraction;
        if (active(s,a)) return latest[size_t(a)].fraction;
        return {};
    }
};

// Use elapsed fraction for UI and absolute 100 ns ticks for GSMTC.
inline int64_t seekTarget(State const& s, double fraction) {
    auto lo = s.start, hi = s.end;
    if (s.maximum>s.minimum && s.maximum>=lo && s.minimum<=hi) {
        lo=std::max(lo,s.minimum);
        hi=std::min(hi,s.maximum);
    }
    auto ticks = std::lerp(double(s.start),double(s.end),fraction);
    if (ticks<=double(lo)) return lo;
    if (ticks>=double(hi)) return hi;
    return std::llround(ticks);
}

struct Request {
    Action action{};
    bool desired{}, relative{};
    int64_t ticks{};
    double level{};
    int64_t priorStamp{};
    double priorPosition{};
    bool confirmed(State const& s) const {
        switch (action) {
        case play: return !s.transitional && (desired ? s.status==Status::playing :
                    s.status==Status::paused || s.status==Status::stopped);
        case shuffle: return s.shuffle==desired;
        case mute: return s.audio && s.audio.muted==desired;
        case volume: return s.audio && std::abs(s.audio.level-level)<0.01;
        case seek:
            // A pre-seek sample can already be at the target even when the
            // projected position has moved far away from that sample.
            return s.clock.available() && (s.clock.stamp()!=priorStamp ||
                s.clock.reported()!=priorPosition) && std::abs(s.clock.reported() -
                (double(ticks)-double(s.start))/1e7)<1.;
        default: return navigation(action); // provider acknowledgement only
        }
    }
};
inline Request plan(State const& s, Command const& c) {
    Request r{c.action};
    if (c.action==play) {
        r.desired = s.status!=Status::playing;
        r.relative = !(r.desired?s.caps.play:s.caps.pause);
    }
    if (c.action==shuffle) r.desired = !s.shuffle.value_or(false);
    if (c.action==seek) {
        r.ticks = seekTarget(s,c.fraction);
        r.priorStamp = s.clock.stamp();
        r.priorPosition = s.clock.reported();
    }
    if (c.action==mute) r.desired = !s.audio.muted;
    r.level = c.fraction;
    return r;
}

// Both the real adapter and synthetic tests use this dispatch path. Each
// command is sent at most once. Only observations may be repeated.
template<class Send, class Observe>
bool dispatch(State& s, Command const& c, Send send, Observe observe) {
    if (!c.targets(s) || !enabled(s,c.action)) return false;
    auto request = plan(s,c);
    if (!send(request) || !c.targets(s)) return false;
    if (navigation(c.action)) {
        s.navigating = true;
        s.previousRequested = c.action==previous;
        ++s.seekFence; // invalidate any slider gesture already in progress
        return true;
    }
    while (observe()) {
        if (!c.targets(s)) return false;
        if (request.confirmed(s)) return true;
    }
    return false;
}
inline void complete(State& s, Command const& c, bool success) {
    if (!c.targets(s) || c.ticket<=s.completed) return;
    s.completed = c.ticket;
    if (!success) s.failed = c.ticket;
}
}
