#pragma once
#include "layout.h"
#include "visuals.h"
#include "motion.h"
#include <optional>
#include <string_view>
#include <vector>
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <winrt/base.h>

namespace wave {
constexpr int width = 372, height = 114;

struct LyricHit {
    D2D1_RECT_F rect{};
    int64_t playbackMs{};
    uint64_t session{};
    uint64_t track{};
    int kind{}; // 0 = previous, 1 = current, 2 = next
};

// Measured in the same client DIPs as lyric hit regions.
struct LyricRail {
    float x{},top{},bottom{},thumb{},length{},fraction{};
    bool contains(float px,float py) const {
        return length>0 && px>=x-7 && px<=x+7 && py>=top && py<=bottom;
    }
    float grip(float y) const {
        return y>=thumb && y<=thumb+length && length>0 ? (y-thumb)/length : .5f;
    }
    float position(float y,float grab) const {
        float travel=bottom-top-length;
        return travel>0 ? std::clamp((y-top-grab*length)/travel,0.f,1.f) : 0.f;
    }
};

struct PlayerChrome {
    bool lyricsExpanded{};
    int hoverChild{}; // 0 = none, 1..children = hovered child
    int hoverLyric{-1}; // -1 = none, 0 = prev, 1 = current, 2 = next
    bool lyricSeekEnabled{};
    bool floatingActive{};
    bool immersive{};
    int windowW{372};
    int windowH{114};
    bool fullscreen{};
    bool railHot{};
    UINT captureDpi{96}; // Only used for the offscreen WIC target.
    bool showModeTip{};
    // Transport button drawn as pressed, one-based child id.
    int pressedChild{};
};

inline std::wstring_view modeTip(int child,bool immersive,bool expanded,bool floatingOn,bool fullscreen) {
    if (child==floatingToggleChildId) return floatingOn?L"Hide floating lyrics":L"Show floating lyrics";
    if (immersive && child==fullscreenId) return fullscreen?L"Exit fullscreen  ·  F11":L"Enter fullscreen  ·  F11";
    if (!immersive && child==lyricsToggleChildId) return expanded?L"Hide lyrics in player":L"Show lyrics in player";
    if (!immersive && child==immersiveToggleChildId) return L"Open immersive lyrics";
    return {};
}

enum class LyricSurface { Embedded, Floating, Immersive };

struct OverlayRenderState {
    bool editing{};
    bool locked{true};
    bool passThrough{};
    bool hovered{};
    int hoverButton{}; // 0 = none, 1 = Done/Edit, 2 = Reset, 3 = Settings
    int hoverLyric{-1}; // -1 = none, 0 = prev, 1 = current, 2 = next
    bool lyricSeekEnabled{};
};

class Renderer {
    friend struct RenderCapture;
    winrt::com_ptr<ID2D1Factory> factory;
    winrt::com_ptr<IDWriteFactory> fonts;
    winrt::com_ptr<ID2D1RenderTarget> target;
    winrt::com_ptr<IWICBitmap> buffer;
    winrt::com_ptr<ID2D1Bitmap> image, fallbackIcon, outgoing;
    PlayerMotion motion_;
    std::shared_ptr<const Cover> cached;
    std::vector<LyricHit> hits_;
    bool expanded{},floatingTarget{},artistClipped{},titleClipped{},lastNeighbors_{},immersiveTarget_{};
    float lastCurrentSize_{};
    UINT px{},py{},resolution{};
    struct Page {
        std::shared_ptr<const Verses> verses;
        std::vector<float> top;
        float w{}, font{}, gap{}, viewport{}, low{}, high{};
        LyricRail rail;
        int family{};
        bool manual{}, initialized{};
        Tween<float> scroll, interlude;
        size_t gapBefore{};
    } page;
    void drawPage(LyricsPanel const&,theme::ResolvedTheme const&,Appearance const&,Time,
                  D2D1_RECT_F,PlayerChrome const&,Area);
    void bitmap(UINT w,UINT h,UINT dpi);
    void lyrics(LyricsPanel const&,theme::ResolvedTheme const&,Appearance const&,Time,
                LyricMotion const*,D2D1_RECT_F,LyricSurface,int hoverLyric,bool allowSeek,std::vector<LyricHit>* outHits);
    void prepare(HWND hwnd,UINT targetW,UINT targetH,UINT captureDpi);
public:
    Renderer();
    void discard();
    bool browsing() const {return page.manual;}
    bool animating(Time now) const {return motion_.active(now);}
    void replayMotion(Appearance const& a,Time now) {outgoing=nullptr; motion_.replay(motionStyle(a),now);}
    bool pageMoving(Time now) const {return page.scroll.active(now) || page.interlude.active(now);}
    float scrollPosition(Time now) const {return page.scroll.at(now);}
    void resetPage() {page={}; hits_.clear();}
    LyricRail const& scrollbar() const {return page.rail;}
    void browseTo(float fraction);
    void browse(float delta,Time now);
    void follow() {page.manual=false; hits_.clear();}
    bool draw(HWND hwnd, State const& state, Pending const& ui, Time now,LyricsPanel const* panel=nullptr,
              Visuals const* visuals=nullptr,PlayerChrome const& chrome={}); // null HWND selects WIC
    bool drawFloating(UINT w,UINT h,UINT dpi,Visuals const&,Time,OverlayRenderState const& overlayState={});
    IWICBitmap* pixels() const {return buffer.get();}
    bool hasInk() const;
    bool artistWasTrimmed() const noexcept { return artistClipped; }
    bool titleWasTrimmed() const noexcept { return titleClipped; }
    std::vector<LyricHit> const& lyricHits() const noexcept { return hits_; }
    std::optional<LyricHit> hitTestLyric(float dipX, float dipY) const noexcept;
    float lastCurrentFontSize() const noexcept { return lastCurrentSize_; }
    bool lastContextVisible() const noexcept { return lastNeighbors_; }

    static int measureMaxFontDip(IDWriteFactory* dwriteFactory, int family, float availW, float availH);
    static int adaptiveOverlayMaxDip(Appearance const& a, IDWriteFactory* dwriteFactory = nullptr);
};
}
