#pragma once
#include "controls.h"

namespace wave {
struct Area {
    Action action;
    int x,y,w,h;
    bool contains(int px,int py) const {
        return px>=x && px<x+w && py>=y && py<y+h;
    }
    double fraction(int px) const { return std::clamp(double(px-x)/w,0.,1.); }
};

inline constexpr Area scrub{seek,115,48,246,16};
inline constexpr Area gain{volume,282,81,79,24};
inline constexpr Area areas[]{
    scrub,
    {shuffle,115,80,26,26},
    {previous,145,79,28,28},
    {play,177,76,34,34},
    {next,215,79,28,28},
    {mute,253,80,26,26},
    gain
};

// Utility regions outside playback Action array (Classic 372x114).
inline constexpr Area lyricsToggleArea{count,243,8,22,22};
inline constexpr Area immersiveToggleArea{count,267,8,22,22};
inline constexpr Area floatingToggleArea{count,291,8,22,22};
inline constexpr Area settingsArea{count,315,8,22,22};
inline constexpr Area closeArea{count,339,8,22,22};

inline constexpr int playbackChildren = int(std::size(areas));
inline constexpr int lyricsToggleChildId = playbackChildren + 1;
inline constexpr int immersiveToggleChildId = playbackChildren + 2;
inline constexpr int floatingToggleChildId = playbackChildren + 3;
inline constexpr int settingsChildId = playbackChildren + 4;
inline constexpr int closeChildId = playbackChildren + 5;
inline constexpr int children = closeChildId; // Classic
inline constexpr int fullscreenId = children+1;

struct DipRect { int left{}, top{}, right{}, bottom{}; };

struct PlayerLayout {
    bool immersive{};
    int w{372}, h{114};
    bool showVolumeSlider{true};
    bool hasOffsetBar{true};
    DipRect art{};
    DipRect title{};
    DipRect artist{};
    DipRect elapsed{};
    DipRect duration{};
    DipRect label{};
    DipRect offsetMinus{};
    DipRect offsetReset{};
    DipRect offsetPlus{};
    DipRect offsetStrip{};
    DipRect lyricsBox{};
    DipRect dock{};
    Area playback[playbackChildren]{};
    Area lyricsToggle{};
    Area immersiveToggle{};
    Area floatingToggle{};
    Area settings{};
    Area close{}, fullscreen{}, resume{};

    Area childArea(int id) const noexcept {
        if (id >= 1 && id <= playbackChildren) return playback[id-1];
        if (id == fullscreenId) return fullscreen;
        if (id == lyricsToggleChildId) return lyricsToggle;
        if (id == immersiveToggleChildId) return immersiveToggle;
        if (id == floatingToggleChildId) return floatingToggle;
        if (id == settingsChildId) return settings;
        return close;
    }
    bool hasChild(int id) const noexcept {
        if (id == fullscreenId) return immersive;
        if (id == playbackChildren) return showVolumeSlider;
        return id >= 1 && id <= children;
    }
};

inline PlayerLayout computePlayerLayout(int wDip, int hDip, bool immersive, bool inlineExpanded) noexcept {
    PlayerLayout L{};
    L.immersive = immersive;
    if (!immersive) {
        L.w = 372;
        L.h = 114 + (inlineExpanded ? 126 : 0);
        L.showVolumeSlider = true;
        L.hasOffsetBar = inlineExpanded;
        L.art = {11, 11, 103, 103};
        L.title = {115, 8, 239, 30};
        L.artist = {115, 29, 361, 47};
        L.elapsed = {115, 63, 175, 76};
        L.duration = {301, 63, 361, 76};
        L.label = {14, 118, 232, 138};
        L.offsetMinus = {242, 119, 262, 137};
        L.offsetReset = {265, 119, 335, 137};
        L.offsetPlus = {338, 119, 358, 137};
        L.offsetStrip = {242, 114, 358, 140};
        L.lyricsBox = {14, 141, 358, 234};
        for (int i=0;i<playbackChildren;++i) L.playback[i] = areas[i];
        L.lyricsToggle = lyricsToggleArea;
        L.immersiveToggle = immersiveToggleArea;
        L.floatingToggle = floatingToggleArea;
        L.settings = settingsArea;
        L.close = closeArea;
        return L;
    }

    int W = std::max(wDip,400);
    int H = std::max(hDip,300);
    L.w = W;
    L.h = H;
    L.hasOffsetBar = true;

    // Top bar: source label + compact offset stepper (left), Classic return + Floating + Settings + Close (right).
    L.label = {18, 10, 84, 34};
    L.offsetMinus = {88, 13, 108, 31};
    L.offsetReset = {111, 13, 171, 31};
    L.offsetPlus = {174, 13, 194, 31};
    L.offsetStrip = {88, 10, 194, 34};

    L.close = {count, W - 38, 10, 24, 24};
    L.settings = {count, W - 66, 10, 24, 24};
    L.floatingToggle = {count, W - 94, 10, 24, 24};
    L.immersiveToggle = {count, W - 172, 10, 72, 24}; // Labeled "Classic" exit button
    L.lyricsToggle = {count, 12, 10, 70, 24};
    L.fullscreen = {count, W-200, 10, 24, 24};
    L.resume = {count, W/2-62, W>=540?9:H-125, 124, 26};

    // Bottom compact playback & track dock.
    int dockH = 72;
    int dockLeft = std::max(14,(W-1040)/2), dockRight = W - dockLeft;
    int dockTop = H - dockH - 10, dockBottom = H - 10;
    L.dock = {dockLeft, dockTop, dockRight, dockBottom};
    int dockW = dockRight - dockLeft;

    int marginX = std::clamp(W / 18, 22, 48);
    L.lyricsBox = {marginX, 42, W - marginX, dockTop - 10};

    L.elapsed = {dockLeft + 10, dockTop + 6, dockLeft + 48, dockTop + 19};
    L.duration = {dockRight - 48, dockTop + 6, dockRight - 10, dockTop + 19};
    L.playback[0] = {seek, dockLeft + 52, dockTop + 4, std::max(40, dockW - 104), 16};

    int artSize = 44;
    L.art = {dockLeft + 10, dockTop + 23, dockLeft + 10 + artSize, dockTop + 23 + artSize};

    int cy = dockTop + 45;
    L.showVolumeSlider = dockW >= 470;
    int muteX;
    if (L.showVolumeSlider) {
        L.playback[6] = {volume, dockRight - 66, cy - 12, 56, 24};
        muteX = dockRight - 96;
    } else {
        L.playback[6] = {volume, 0, 0, 0, 0};
        muteX = dockRight - 36;
    }
    L.playback[5] = {mute, muteX, cy - 13, 26, 26};
    L.playback[4] = {next, muteX - 32, cy - 14, 28, 28};
    L.playback[3] = {play, muteX - 68, cy - 17, 34, 34};
    L.playback[2] = {previous, muteX - 98, cy - 14, 28, 28};
    L.playback[1] = {shuffle, muteX - 126, cy - 13, 26, 26};

    int textLeft = L.art.right + 10;
    int textRight = L.playback[1].x - 10;
    L.title = {textLeft, dockTop + 24, textRight, dockTop + 43};
    L.artist = {textLeft, dockTop + 43, textRight, dockTop + 62};
    return L;
}

inline Area child(int id) {
    if (id >= 1 && id <= playbackChildren) return areas[id-1];
    if (id == lyricsToggleChildId) return lyricsToggleArea;
    if (id == immersiveToggleChildId) return immersiveToggleArea;
    if (id == floatingToggleChildId) return floatingToggleArea;
    if (id == settingsChildId) return settingsArea;
    return closeArea;
}

inline bool usable(State const& state,int id,bool immersive=false) {
    if (id == fullscreenId) return immersive;
    if (id == lyricsToggleChildId || id == immersiveToggleChildId || id == floatingToggleChildId ||
        id == settingsChildId || id == closeChildId) return true;

    return id > 0 && id <= playbackChildren && enabled(state, areas[id-1].action);
}

inline int tab(State const& state,int from,bool reverse,bool immersive=false) {
    if (!from && reverse) from=1;
    int n=immersive?fullscreenId:children;
    for (int i=0;i<n;++i) {
        from=(from+(reverse?n-2:0))%n+1;
        if (usable(state,from,immersive)) return from;
    }
    return 0;
}

inline double adjust(double current,double step,int key) {
    return std::clamp(key==0?0.:key==2?1.:current+(key<0?-step:step),0.,1.);
}
}
