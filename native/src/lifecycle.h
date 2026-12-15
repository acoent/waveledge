#pragma once
#include <windows.h>
#include <shellapi.h>
#include <winrt/base.h>
#include <algorithm>

namespace wave {
enum class Phase { visible, tucked, exiting };
enum class Intent { show, hide, toggle, close, lostTray, quit };
struct Lifecycle {
    Phase phase=Phase::visible;
    Phase apply(Intent action,bool tray,bool closeToTray) {
        if (phase==Phase::exiting) return phase;
        switch (action) {
        case Intent::show: case Intent::lostTray: phase=Phase::visible; break;
        case Intent::close: phase=tray && closeToTray ? Phase::tucked : Phase::exiting; break;
        case Intent::toggle:
            if (phase==Phase::tucked) { phase=Phase::visible; break; }
            [[fallthrough]];
        case Intent::hide: phase=tray ? Phase::tucked : Phase::visible; break;
        case Intent::quit: phase=Phase::exiting; break;
        }
        return phase;
    }
};

inline POINT fit(POINT p, RECT work, LONG w, LONG h) {
    return {std::clamp(p.x,work.left,std::max(work.left,work.right-w)),
            std::clamp(p.y,work.top,std::max(work.top,work.bottom-h))};
}
void recover(HWND window,int width,int height);

// The same kernel event elects the primary and queues an early restore
// request even if the primary hasn't created its window yet.
class Instance {
    winrt::handle event;
public:
    bool acquire(wchar_t const* name) {
        HANDLE raw=CreateEventW(nullptr,FALSE,FALSE,name);
        DWORD error=GetLastError();
        if (!raw) winrt::throw_last_error();
        event.attach(raw);
        if (error!=ERROR_ALREADY_EXISTS) return true;
        winrt::check_bool(SetEvent(raw));
        event.close();
        return false;
    }
    HANDLE handle() const { return event.get(); }
};

struct Settings;
enum class Menu : UINT { toggle=1, preference, quit, lyricsToggle, online, folder, forget, earlier, later, resetOffset,
    overlay, embedded, top, pass, restore, moveLeft, moveRight, moveUp, moveDown, narrower, wider, shorter, taller, context,
    transparent, low, medium, solid, dark, light, oled, adaptive, accent, clearAccent,
    opaque, soft, faint, segoe, georgia, calibri, smaller, larger, tighter, looser, left, center, right,
    noMotion, subtle, standard, expressive, reduced, settings, editOverlay, toggleLock, fitToWindow,
    recoverPlayer, bgSolid, bgGradient, bgAmbient, lyricGlowToggle, immersiveToggle };
bool changeAppearance(HWND owner,Settings&,Menu);
struct Tray {
    static constexpr UINT callback=WM_APP+8;
    NOTIFYICONDATAW data{};
    bool installed{};
    using Notify=decltype(&Shell_NotifyIconW);
    Notify notify;
    explicit Tray(Notify api=Shell_NotifyIconW) : notify(api) {}
    Tray(Tray const&)=delete;
    ~Tray(){ remove(); }
    bool ensure(HWND hwnd,HICON icon);
    void remove();
    Menu popup(bool visible,Settings const&) const;
};
}
