#pragma once
#include "render.h"
#include "lifecycle.h"
#include <algorithm>
#include <cmath>

namespace wave {
inline RECT overlayBounds(Appearance const& a,RECT work,UINT dpi) {
    LONG w=std::min<LONG>(MulDiv(a.w,dpi,96),work.right-work.left);
    LONG h=std::min<LONG>(MulDiv(a.h,dpi,96),work.bottom-work.top);
    auto p=fit({a.left,a.topY},work,w,h);
    return {p.x,p.y,p.x+w,p.y+h};
}

inline RECT computeCrossDpiDragRect(
    POINT cursorScreen,double grabFracX,double grabFracY,int widthDip,int heightDip,UINT newDpi) noexcept {
    if (!newDpi) newDpi=96;
    LONG newW=std::max<LONG>(1,MulDiv(widthDip,int(newDpi),96));
    LONG newH=std::max<LONG>(1,MulDiv(heightDip,int(newDpi),96));
    LONG left=cursorScreen.x-LONG(std::llround(std::clamp(grabFracX,0.0,1.0)*double(newW)));
    LONG top=cursorScreen.y-LONG(std::llround(std::clamp(grabFracY,0.0,1.0)*double(newH)));
    return {left,top,left+newW,top+newH};
}

// The overlay has no media worker, timer, foreground command or settings file.
class Overlay {
    HWND hwnd{},owner{};
    Appearance* look{};
    std::unique_ptr<Renderer> renderer;
    HDC memory{};
    HBITMAP dib{};
    HGDIOBJ previousBitmap{};
    void* bits{};
    SIZE size{};
    bool dragging{},resize{},test{},editing_{},hovered_{},seekAllowed_{};
    int hoverButton_{},hoverLyric_{-1};
    std::optional<LyricHit> pendingSeek_{};
    POINT origin{};
    RECT initial{};
    double grabFracX_{0.5},grabFracY_{0.5};
    UINT dragDpi_{96};
    void releaseBitmap();
    void allocate(int w,int h);
    void place(UINT dpi);
    void savePosition();
    static LRESULT CALLBACK route(HWND,UINT,WPARAM,LPARAM) noexcept;
public:
    static constexpr UINT changed=WM_APP+24, redraw=WM_APP+25, editDone=WM_APP+26,
        restoreRequested=WM_APP+27, editStarted=WM_APP+28, seekRequested=WM_APP+29,
        settingsRequested=WM_APP+30;
    Overlay()=default;
    Overlay(Overlay const&)=delete;
    ~Overlay(){close();}
    HWND handle() const {return hwnd;}
    void setEditing(bool on);
    bool isEditing() const noexcept {return editing_;}
    void setSeekAllowed(bool allowed);
    std::optional<LyricHit> takePendingSeek() noexcept { return std::exchange(pendingSeek_, std::nullopt); }
    void close();
    void configure(HWND parent,Settings& settings,bool hiddenTest=false);
    void render(Visuals const&,Time now);
};
}
