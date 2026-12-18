// Interface motion profiles and the Ambient background. Everything renders offscreen.
#undef NDEBUG
#include "render.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
using namespace wave;
using namespace std::chrono_literals;

namespace {
Time at(int ms) { return Time{} + std::chrono::milliseconds(ms); }

Appearance profile(int motion, bool reduced = false) {
    Appearance a;
    a.motion = motion;
    a.reduced = reduced;
    a.bgStyle = 0;
    return a;
}

void profiles() {
    for (auto a : {profile(0), profile(2, true), profile(3, true)}) {
        auto s = motionStyle(a);
        assert(!s.track && !s.toggle && !s.hover && !s.view && !s.stagger && !s.ripple && s.rise == 0.f);
    }
    auto subtle = motionStyle(profile(1)), standard = motionStyle(profile(2)), rich = motionStyle(profile(3));
    assert(subtle.track < standard.track && standard.track < rich.track);
    assert(!subtle.toggle && !standard.toggle && rich.toggle); // only Expressive decorates play/pause
    assert(subtle.hover < standard.hover && standard.hover < rich.hover);
    assert(subtle.view < standard.view && standard.view < rich.view);
    assert(subtle.rise < standard.rise && standard.rise < rich.rise);
    assert(subtle.artFrom > standard.artFrom && standard.artFrom > rich.artFrom);
    assert(!standard.ripple && rich.ripple && rich.overshoot > 0.f);
    // Expressive has to read as a different experience, not a slower Standard.
    assert(rich.track * 2 >= standard.track * 3 && rich.rise >= standard.rise * 2);
    puts("PASS motion profiles: Off and Reduce motion are zero, the rest are ordered and distinct");
}

void transitions() {
    for (int m = 1; m <= 3; ++m) {
        auto s = motionStyle(profile(m));
        PlayerMotion p;
        p.observe(s, at(0), L"One", L"A", true, 0, false, false, false);
        assert(!p.active(at(0))); // nothing animates on the first frame
        p.observe(s, at(1000), L"Two", L"B", true, 0, false, false, false);
        assert(p.active(at(1000 + int(s.track) / 2)));
        assert(!p.active(at(1000 + int(s.track + s.stagger) + 1)));
        p.observe(s, at(3000), L"Two", L"B", false, 0, false, false, false);
        // The ripple is decoration after the fact; only the profile that draws it keeps frames running.
        assert(p.playMoving(at(3000 + int(s.toggle) / 2)) == s.ripple);
        assert(!p.playMoving(at(3000 + int(s.toggle) + 1)));
        p.observe(s, at(5000), L"Two", L"B", false, 2, false, false, false);
        // Hover is complete on the frame the pointer arrives; only leaving fades.
        assert(p.hover(at(5000), 2) == 1.f);
        p.observe(s, at(6000), L"Two", L"B", false, 0, false, false, false);
        float mid = p.hover(at(6000 + int(s.hover) / 3), 2);
        assert(mid > 0.f && mid < 1.f && p.hover(at(6000 + int(s.hover) + 1), 2) == 0.f);
        assert(p.hover(at(6000), 2) == 1.f && p.hover(at(6000), 0) == 0.f);
        p.observe(s, at(7000), L"Two", L"B", false, 2, true, false, false);
        assert(p.viewIn(at(7000 + int(s.view) / 4)) < 1.f && p.viewIn(at(7000 + int(s.view) + 1)) == 1.f);
    }
    for (auto a : {profile(0), profile(3, true)}) {
        PlayerMotion p;
        auto s = motionStyle(a);
        p.observe(s, at(0), L"One", L"A", true, 0, false, false, false);
        p.observe(s, at(1000), L"Two", L"B", false, 3, true, false, false);
        p.artworkChanged(at(1000));
        assert(!p.active(at(1001)) && p.textIn(at(1001), true) == 1.f && p.hover(at(1001), 3) == 1.f);
    }
    // Turning motion off cancels whatever is already running.
    PlayerMotion p;
    p.observe(motionStyle(profile(3)), at(0), L"One", L"A", true, 0, false, false, false);
    p.observe(motionStyle(profile(3)), at(1000), L"Two", L"B", true, 0, false, false, false);
    assert(p.active(at(1100)));
    p.observe(motionStyle(profile(3, true)), at(1100), L"Two", L"B", true, 0, false, false, false);
    assert(!p.active(at(1100)));
    p.replay(motionStyle(profile(2)), at(2000));
    assert(p.active(at(2100)));
    p.replay(motionStyle(profile(0)), at(2100));
    assert(!p.active(at(2100)));
    puts("PASS motion transitions: track, play/pause, hover and lyrics view per profile, instant when off");
}

std::vector<uint32_t> pixels(Renderer& r) {
    UINT w{}, h{};
    r.pixels()->GetSize(&w, &h);
    std::vector<uint32_t> out(size_t(w) * h);
    winrt::check_hresult(r.pixels()->CopyPixels(nullptr, w * 4, UINT(out.size() * 4), reinterpret_cast<BYTE*>(out.data())));
    return out;
}

State track(wchar_t const* title, wchar_t const* artist) {
    State s;
    s.session = 1;
    s.status = Status::paused;
    s.title = title;
    s.artist = artist;
    return s;
}

// Animation may decorate a change but must never hide it: the frame drawn the moment
// a new state arrives already shows that state.
void firstFrame() {
    for (int m = 1; m <= 3; ++m) {
        auto s = motionStyle(profile(m));
        PlayerMotion p;
        p.observe(s, at(0), L"One", L"A", false, 0, false, false, false);
        p.observe(s, at(1000), L"Two", L"B", false, 0, false, false, false);
        assert(p.artOpacity(at(1000)) >= .7f);
        assert(p.textOpacity(at(1000), false) >= .72f && p.textOpacity(at(1000), true) >= .72f);
        assert(p.artOpacity(at(1000 + int(s.track) + 1)) == 1.f);
        p.observe(s, at(3000), L"Two", L"B", false, 0, true, false, false);
        assert(p.viewOpacity(at(3000)) >= .6f);
        p.observe(s, at(5000), L"Two", L"B", true, 0, true, false, false);
        assert(p.hover(at(5000), 0) == 0.f);
    }
    puts("PASS motion first frame: new artwork, text and views start mostly opaque in every profile");
}

std::vector<uint32_t> pixels(Renderer& r);
State playing(State s, Status st) { s.status = st; return s; }

void playGlyph() {
    auto L = computePlayerLayout(372, 114, false, false);
    DipRect box{};
    for (auto const& a : L.playback)
        if (a.action == play) box = {int(a.x + a.w / 2) - 7, int(a.y + a.h / 2) - 7, int(a.x + a.w / 2) + 7, int(a.y + a.h / 2) + 7};
    assert(box.right > box.left);
    auto crop = [&](std::vector<uint32_t> const& px) {
        std::vector<uint32_t> out;
        for (int y = box.top; y < box.bottom; ++y)
            for (int x = box.left; x < box.right; ++x) out.push_back(px[size_t(y) * 372 + x]);
        return out;
    };
    for (int m = 0; m <= 3; ++m) {
        Visuals v;
        v.update(profile(m), nullptr, at(0));
        Renderer r;
        Pending ui;
        auto paused = track(L"Song", L"Artist");
        paused.caps = {true, true, true, true, true, true, true}; // controls enabled, so a press can show
        auto live = playing(paused, Status::playing);
        r.draw(nullptr, paused, ui, at(1000), nullptr, &v);
        auto pauseIcon = crop(pixels(r));
        r.draw(nullptr, live, ui, at(9000), nullptr, &v);
        auto playIcon = crop(pixels(r));
        assert(pauseIcon != playIcon);
        // Pause to play, then back, one millisecond apart: the icon is never the previous one,
        // never a blend, and never waits for the animation.
        r.draw(nullptr, paused, ui, at(20000), nullptr, &v);
        r.draw(nullptr, live, ui, at(20001), nullptr, &v);
        assert(crop(pixels(r)) == playIcon);
        r.draw(nullptr, paused, ui, at(20002), nullptr, &v);
        assert(crop(pixels(r)) == pauseIcon);
        r.draw(nullptr, live, ui, at(20003), nullptr, &v);
        assert(crop(pixels(r)) == playIcon);
        // A press changes the button, not the icon.
        PlayerChrome chrome;
        for (int i = 0; i < playbackChildren; ++i)
            if (L.playback[i].action == play) chrome.pressedChild = i + 1;
        r.draw(nullptr, paused, ui, at(30000), nullptr, &v, chrome);
        auto pressed = crop(pixels(r));
        assert(pressed != pauseIcon); // the button visibly depresses
        auto shape = [](std::vector<uint32_t> const& px) {
            std::vector<bool> ink;
            for (auto p : px) ink.push_back(p != px[0]);
            return ink;
        };
        assert(shape(pressed) == shape(pauseIcon) && shape(pressed) != shape(playIcon));
    }
    puts("PASS motion play/pause: the first frame after a state change shows the new icon in every profile");
}

void rendered() {
    for (auto a : {profile(0), profile(2), profile(3), profile(3, true)}) {
        Visuals v;
        v.update(a, nullptr, at(0));
        Renderer r;
        Pending ui;
        auto one = track(L"First track", L"First artist"), two = track(L"Second track", L"Second artist");
        r.draw(nullptr, one, ui, at(1000), nullptr, &v);
        r.draw(nullptr, two, ui, at(2000), nullptr, &v);
        auto first = pixels(r);
        r.draw(nullptr, two, ui, at(9000), nullptr, &v);
        auto settled = pixels(r);
        bool animated = motionStyle(a).track != 0;
        assert((first != settled) == animated);
        assert(!r.animating(at(9000)));
    }
    puts("PASS motion rendering: a new track animates in, or appears complete when motion is off");
}

void lyricCues() {
    for (int m = 0; m <= 3; ++m) {
        LyricMotion lines;
        State s;
        LyricsPanel a, b;
        a.label = b.label = L"LYRICS";
        a.current = L"first line";
        b.current = L"second line";
        lines.change(a, s, at(0), 500, Ease::glide);
        lines.change(b, s, at(1000), unsigned(m) * 180, m == 3 ? Ease::glide : Ease::out);
        // The new line is current on the frame its cue arrives, whatever the profile.
        assert(lines.current.current == L"second line");
    }
    puts("PASS motion lyrics: cue changes take effect immediately in every profile");
}

void ambient() {
    Appearance a;
    a.bgStyle = 2;
    a.bgMotion = 50;
    a.bgIntensity = 70;
    for (int m = 0; m <= 3; ++m) {
        a.motion = m;
        Visuals v;
        v.update(a, nullptr, at(0));
        assert(v.ambientMoving(at(0)));
        assert(std::abs(v.ambientAngle(at(10000)) - 0.96875f) < .001f); // same speed in every profile
    }
    auto still = a;
    still.reduced = 1;
    Visuals reduced;
    reduced.update(still, nullptr, at(0));
    assert(!reduced.ambientMoving(at(0)) && reduced.ambientAngle(at(60000)) == 0.f);
    still = a;
    still.bgMotion = 0;
    assert(!hasAmbientAnimation(still));

    Visuals v;
    v.update(a, nullptr, at(0));
    float before = v.ambientAngle(at(10000));
    v.setPlaying(false, at(10000));
    assert(std::abs(v.ambientAngle(at(10001)) - before) < .001f); // no jump on pause
    assert(v.ambientMoving(at(10900)) && !v.ambientMoving(at(12000)));
    float rest = v.ambientAngle(at(12000));
    assert(rest > before && std::abs(v.ambientAngle(at(90000)) - rest) < .0001f);
    v.setPlaying(true, at(90000));
    assert(std::abs(v.ambientAngle(at(90001)) - rest) < .001f); // no jump on resume
    assert(v.ambientAngle(at(95000)) > rest + .2f);
    puts("PASS ambient motion: independent of profile, stopped by Reduce motion, rests while paused");
}

// White text must stay readable over the field at full intensity, at any phase.
void ambientReadability() {
    Appearance a;
    a.bgStyle = 2;
    a.bgMotion = 100;
    a.bgIntensity = 100;
    auto cover = std::make_shared<Cover>();
    cover->bgra.resize(size_t(Cover::size) * Cover::size * 4);
    for (size_t i = 0; i < cover->bgra.size(); i += 4) {
        size_t band = (i / 4) % Cover::size * 3 / Cover::size;
        cover->bgra[i] = band == 0 ? 40 : band == 1 ? 60 : 230;
        cover->bgra[i + 1] = band == 0 ? 90 : band == 1 ? 200 : 50;
        cover->bgra[i + 2] = band == 0 ? 240 : band == 1 ? 40 : 170;
        cover->bgra[i + 3] = 255;
    }
    Visuals v;
    v.update(a, cover, at(0));
    Renderer r;
    Pending ui;
    State s = track(L"", L"");
    PlayerChrome chrome;
    chrome.immersive = true;
    chrome.windowW = 540;
    chrome.windowH = 390;
    LyricsPanel panel;
    auto linear = [](unsigned c) {
        double x = c / 255.0;
        return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4);
    };
    double worst = 0;
    for (int t = 5000; t < 400000; t += 7300) {
        r.draw(nullptr, s, ui, at(t), &panel, &v, chrome);
        auto px = pixels(r);
        // Open background beside the middle of the lyric column.
        for (int y = 120; y < 250; y += 13)
            for (int x : {70, 110, 430, 470}) {
                auto p = px[size_t(y) * 540 + x];
                double l = .2126 * linear((p >> 16) & 255) + .7152 * linear((p >> 8) & 255) + .0722 * linear(p & 255);
                worst = std::max(worst, l);
            }
    }
    double contrast = 1.05 / (worst + .05);
    printf("      worst white-text contrast over Ambient: %.2f:1\n", contrast);
    assert(contrast >= 4.5);
    puts("PASS ambient readability: at least 4.5:1 for white text at 100% intensity over 55 phases");
}
} // namespace

int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    profiles();
    transitions();
    firstFrame();
    playGlyph();
    rendered();
    lyricCues();
    ambient();
    ambientReadability();
    winrt::uninit_apartment();
}
