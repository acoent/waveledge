#pragma once
// Interface motion for the player, in one place.
//
// A profile is a set of durations and distances. Everything here is cosmetic:
// input is handled against final layout and commands are sent immediately, so
// an animation in flight never delays a click, a seek or a lyric cue.
//
// Animation must not delay feedback either. The first frame after a change
// already shows the new state: the play/pause icon is never blended with the
// previous one, hover appears at once, and incoming artwork, text and views
// start mostly opaque. Only decoration and the way out are allowed to take time.
#include "visuals.h"
#include <string>
#include <string_view>

namespace wave {
struct MotionStyle {
    unsigned track{};   // artwork and track text, ms
    unsigned stagger{}; // extra delay before the artist line follows the title, ms
    unsigned toggle{};  // ripple from the play button after a state change, ms
    unsigned hover{};   // control highlight fading out, ms
    unsigned view{};    // lyrics view appearing or changing, ms
    float rise{};       // how far incoming content travels, DIPs
    float artFrom{1};   // scale incoming artwork starts at
    float overshoot{};  // spring overshoot for artwork
    bool ripple{};      // ring from the play button
};

inline MotionStyle motionStyle(Appearance const& a) noexcept {
    if (a.reduced || a.motion <= 0) return {};
    switch (a.motion) {
    case 1:  return {140,   0,   0,  80, 130,  0.f, 1.00f, 0.f, false};
    case 2:  return {340,  50,   0, 150, 280,  6.f, 0.93f, 0.f, false};
    default: return {620, 110, 420, 240, 520, 14.f, 0.78f, 1.6f, true};
    }
}

// Decelerating, with an optional spring past the end value.
inline float settle(float t, float overshoot = 0.f) noexcept {
    t = std::clamp(t, 0.f, 1.f);
    float u = t - 1.f;
    return 1.f + (overshoot + 1.f) * u * u * u + overshoot * u * u;
}

// What the player last drew, and the transitions running from it.
class PlayerMotion {
    bool primed{}, playing_{}, expanded_{}, immersive_{}, fullLyrics_{};
    int hover_{}, leaving_{};
    std::wstring title_, artist_;
    Tween<float> art_{1, 1}, text_{1, 1}, play_{1, 1}, hoverOut_{1, 1}, view_{1, 1};

    static void run(Tween<float>& t, Time now, unsigned ms) { t = {0, 1, now, ms, Ease::linear}; }
    static float phase(Tween<float> const& t, Time now) { return t.active(now) ? t.fraction(now) : 1.f; }
public:
    MotionStyle style;

    void observe(MotionStyle const& s, Time now, std::wstring_view title, std::wstring_view artist,
                 bool playing, int hover, bool expanded, bool immersive, bool fullLyrics) {
        style = s;
        if (!primed || !s.track) {
            finish();
        } else {
            if (title != title_ || artist != artist_) run(text_, now, s.track + s.stagger);
            if (playing != playing_) run(play_, now, s.toggle);
            if (hover != hover_) {
                leaving_ = hover_;
                if (leaving_) run(hoverOut_, now, s.hover);
            }
            if ((expanded && !expanded_) || immersive != immersive_ || (immersive && fullLyrics != fullLyrics_))
                run(view_, now, s.view);
        }
        primed = true;
        title_ = title; artist_ = artist;
        playing_ = playing; hover_ = hover;
        expanded_ = expanded; immersive_ = immersive; fullLyrics_ = fullLyrics;
    }
    void artworkChanged(Time now) { if (primed && style.track) run(art_, now, style.track); }
    // Plays the track transition once, so a newly chosen profile can be seen.
    void replay(MotionStyle const& s, Time now) {
        style = s;
        if (!s.track) { finish(); return; }
        run(art_, now, s.track);
        run(text_, now, s.track + s.stagger);
    }
    void finish() {
        for (auto* t : {&art_, &text_, &play_, &hoverOut_, &view_}) t->finish();
    }
    bool active(Time now) const {
        return art_.active(now) || text_.active(now) || play_.active(now) ||
               hoverOut_.active(now) || view_.active(now);
    }

    bool artMoving(Time now) const { return art_.active(now); }
    float artOpacity(Time now) const { return mix(.7f, 1.f, settle(phase(art_, now))); }
    float artScale(Time now) const { return mix(style.artFrom, 1.f, settle(phase(art_, now), style.overshoot)); }
    float textIn(Time now, bool second) const {
        if (!text_.active(now)) return 1.f;
        float elapsed = phase(text_, now) * float(text_.ms) - (second ? float(style.stagger) : 0.f);
        return settle(elapsed / float(std::max(1u, style.track)));
    }
    float textOpacity(Time now, bool second) const { return mix(.72f, 1.f, textIn(now, second)); }
    bool playMoving(Time now) const { return play_.active(now); }
    float playPhase(Time now) const { return phase(play_, now); }
    float hover(Time now, int child) const {
        if (!child) return 0.f;
        if (child == hover_) return 1.f;
        if (child == leaving_ && hoverOut_.active(now)) return 1.f - settle(phase(hoverOut_, now));
        return 0.f;
    }
    float viewIn(Time now) const { return settle(phase(view_, now)); }
    float viewOpacity(Time now) const { return mix(.6f, 1.f, viewIn(now)); }
};
} // namespace wave
