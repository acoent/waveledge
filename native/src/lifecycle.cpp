#include "lifecycle.h"
#include "settings.h"
#include <commdlg.h>

namespace wave {
void recover(HWND window,int width,int height) {
    RECT r{};
    MONITORINFO monitor{};
    monitor.cbSize=sizeof(monitor);
    if (!GetWindowRect(window,&r) ||
        !GetMonitorInfoW(MonitorFromRect(&r,MONITOR_DEFAULTTONEAREST),&monitor)) return;
    int dpi=GetDpiForWindow(window);
    int w=MulDiv(width,dpi,96), h=MulDiv(height,dpi,96);
    POINT p=fit({r.left,r.top},monitor.rcWork,w,h);
    if (p.x!=r.left || p.y!=r.top || w!=r.right-r.left || h!=r.bottom-r.top)
        SetWindowPos(window,nullptr,p.x,p.y,w,h,SWP_NOACTIVATE|SWP_NOZORDER);
}

bool Tray::ensure(HWND hwnd,HICON icon) {
    if (!icon) return false;
    data.cbSize=sizeof(data);
    data.hWnd=hwnd;
    data.uID=1;
    data.uFlags=NIF_MESSAGE|NIF_ICON|NIF_TIP|NIF_SHOWTIP;
    data.uCallbackMessage=callback;
    data.hIcon=icon;
    wcscpy_s(data.szTip,L"Waveledge — Music within reach.");
    if (installed && notify(NIM_MODIFY,&data)) return true;
    // An add can fail if Explorer still has the icon after a transient
    // modify failure. Reclaim that entry instead of retrying add forever.
    installed=notify(NIM_ADD,&data)!=FALSE || notify(NIM_MODIFY,&data)!=FALSE;
    if (installed) {
        data.uVersion=NOTIFYICON_VERSION_4;
        // Do not hide behind an icon whose callback format we cannot use.
        if (!notify(NIM_SETVERSION,&data)) remove();
    }
    return installed;
}

void Tray::remove() {
    if (data.hWnd) notify(NIM_DELETE,&data);
    data.hWnd=nullptr;
    installed=false;
}

bool changeAppearance(HWND owner,Settings& s,Menu action) {
    auto& a=s.look;
    switch (action) {
    case Menu::overlay:
        if (!s.lyrics.enabled) a.inlineLyrics=0;
        a.floating=!(s.lyrics.enabled && a.floating);
        break;
    case Menu::embedded:
        if (!s.lyrics.enabled) a.floating=0;
        a.inlineLyrics=!(s.lyrics.enabled && a.inlineLyrics);
        break;
    case Menu::immersiveToggle:
        a.immersive=!a.immersive;
        if (a.immersive && !s.lyrics.enabled) {
            // Opening this view must not reopen a previously disabled overlay.
            a.floating=a.inlineLyrics=0;
            s.lyrics.enabled=true;
        } else if (!a.immersive && !a.floating && !a.inlineLyrics) {
            s.lyrics.enabled=false;
        }
        break;
    case Menu::moveLeft: case Menu::moveRight:
        a.left=std::clamp(a.left+(action==Menu::moveLeft?-40:40),-1000000,1000000);
        break;
    case Menu::moveUp: case Menu::moveDown:
        a.topY=std::clamp(a.topY+(action==Menu::moveUp?-40:40),-1000000,1000000);
        break;
    case Menu::top: a.top=!a.top; break;
    case Menu::pass: a.pass=!a.pass; break;
    case Menu::toggleLock: a.locked=!a.locked; break;
    case Menu::restore: {
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
        int dpi=GetDpiForSystem();
        a.w=680; a.h=186;
        a.left=std::max(work.left,(work.left+work.right-MulDiv(a.w,dpi,96))/2);
        a.topY=std::max(work.top,work.bottom-MulDiv(a.h+48,dpi,96));
        if (!s.lyrics.enabled) a.inlineLyrics=0;
        a.top=1; a.pass=0; a.locked=0; a.floating=1; a.backdrop=std::max(a.backdrop,88);
        break;
    }
    case Menu::narrower: case Menu::wider: a.w=std::clamp(a.w+(action==Menu::wider?80:-80),280,1600); break;
    case Menu::shorter: case Menu::taller: a.h=std::clamp(a.h+(action==Menu::taller?32:-32),96,640); break;
    case Menu::transparent: a.backdrop=0; break;
    case Menu::low: a.backdrop=55; break;
    case Menu::medium: a.backdrop=88; break;
    case Menu::solid: a.backdrop=100; break;
    case Menu::opaque: a.playerOpacity=100; break;
    case Menu::soft: a.playerOpacity=85; break;
    case Menu::faint: a.playerOpacity=70; break;
    case Menu::context: a.context=!a.context; break;
    case Menu::fitToWindow: a.fitToWindow=!a.fitToWindow; break;
    case Menu::smaller: case Menu::larger: a.lyricSize=std::clamp(a.lyricSize+(action==Menu::larger?2:-2),12,320); break;
    case Menu::tighter: case Menu::looser: a.spacing=std::clamp(a.spacing+(action==Menu::looser?2:-2),2,30); break;
    case Menu::dark: case Menu::light: case Menu::oled: case Menu::adaptive:
        a.preset=int(action)-int(Menu::dark); break;
    case Menu::left: case Menu::center: case Menu::right: a.alignment=int(action)-int(Menu::left); break;
    case Menu::segoe: case Menu::georgia: case Menu::calibri: a.family=int(action)-int(Menu::segoe); break;
    case Menu::noMotion: case Menu::subtle: case Menu::standard: case Menu::expressive:
        a.motion=int(action)-int(Menu::noMotion); break;
    case Menu::reduced: a.reduced=!a.reduced; break;
    case Menu::bgSolid: case Menu::bgGradient: case Menu::bgAmbient:
        a.bgStyle=int(action)-int(Menu::bgSolid); break;
    case Menu::lyricGlowToggle: a.lyricGlow=!a.lyricGlow; break;
    case Menu::clearAccent: a.accent=-1; break;
    case Menu::accent: {
        static COLORREF palette[16]{};
        CHOOSECOLORW dialog{};
        dialog.lStructSize=sizeof(dialog);
        dialog.hwndOwner=owner;
        dialog.lpCustColors=palette;
        dialog.Flags=CC_FULLOPEN|CC_RGBINIT;
        dialog.rgbResult=a.accent<0?RGB(89,220,190):RGB(a.accent>>16,a.accent>>8,a.accent);
        if (!ChooseColorW(&dialog)) return false;
        a.accent=RGB(GetBValue(dialog.rgbResult),GetGValue(dialog.rgbResult),GetRValue(dialog.rgbResult));
        break;
    }
    default: return false;
    }
    if (action==Menu::embedded || action==Menu::overlay || action==Menu::restore)
        s.lyrics.enabled=a.floating || a.inlineLyrics || a.immersive;
    return true;
}

Menu Tray::popup(bool visible,Settings const& s) const {
    struct Popup { HMENU menu=CreatePopupMenu(); ~Popup(){if(menu) DestroyMenu(menu);} } popup;
    POINT p{};
    auto root=popup.menu;
    if (!root || !GetCursorPos(&p)) return {};
    auto sub=[&](wchar_t const* title) {
        HMENU m=CreatePopupMenu();
        if (m && !AppendMenuW(root,MF_POPUP,UINT_PTR(m),title)) {DestroyMenu(m); return HMENU{};}
        return m;
    };
    auto item=[](HMENU m,Menu id,wchar_t const* text,bool checked=false) {
        AppendMenuW(m,MF_STRING|(checked?MF_CHECKED:0),UINT(id),text);
    };
    auto gap=[](HMENU m){AppendMenuW(m,MF_SEPARATOR,0,nullptr);};
    auto& l=s.lyrics;
    auto& a=s.look;
    item(root,Menu::toggle,visible?L"Hide Waveledge":L"Show Waveledge");
    item(root,Menu::recoverPlayer,L"Restore player position and 100% opacity");
    item(root,Menu::settings,L"Settings…");
    item(root,Menu::preference,L"Close to tray",s.closeToTray);
    gap(root);
    item(root,Menu::lyricsToggle,L"Enable lyrics",l.enabled);
    item(root,Menu::embedded,L"Lyrics in player",l.enabled && a.inlineLyrics);
    item(root,Menu::immersiveToggle,L"Immersive lyrics mode",a.immersive);
    item(root,Menu::overlay,L"Floating lyrics",l.enabled && a.floating);
    auto overlay=sub(L"Floating window");
    item(overlay,Menu::editOverlay,L"Edit position & size…");
    item(overlay,Menu::toggleLock,L"Lock position",a.locked);
    item(overlay,Menu::restore,L"Restore on primary screen and unlock");
    item(overlay,Menu::top,L"Always on top",a.top);
    item(overlay,Menu::pass,L"Click through",a.pass);
    gap(overlay);
    item(overlay,Menu::moveLeft,L"Move left");
    item(overlay,Menu::moveRight,L"Move right");
    item(overlay,Menu::moveUp,L"Move up");
    item(overlay,Menu::moveDown,L"Move down");
    gap(overlay);
    item(overlay,Menu::narrower,L"Narrower");
    item(overlay,Menu::wider,L"Wider");
    item(overlay,Menu::shorter,L"Shorter");
    item(overlay,Menu::taller,L"Taller");
    gap(overlay);
    item(overlay,Menu::transparent,L"Transparent background",!a.backdrop);
    item(overlay,Menu::low,L"55% background",a.backdrop==55);
    item(overlay,Menu::medium,L"88% background",a.backdrop==88);
    item(overlay,Menu::solid,L"Solid background",a.backdrop==100);
    auto type=sub(L"Typography");
    item(type,Menu::segoe,L"Segoe UI",!a.family);
    item(type,Menu::georgia,L"Georgia",a.family==1);
    item(type,Menu::calibri,L"Calibri",a.family==2);
    gap(type);
    item(type,Menu::fitToWindow,L"Fit line to window",a.fitToWindow);
    item(type,Menu::context,L"Surrounding lines",a.context);
    item(type,Menu::smaller,L"Smaller lyrics"); item(type,Menu::larger,L"Larger lyrics");
    item(type,Menu::tighter,L"Less spacing"); item(type,Menu::looser,L"More spacing");
    gap(type);
    item(type,Menu::left,L"Left",!a.alignment);
    item(type,Menu::center,L"Center",a.alignment==1);
    item(type,Menu::right,L"Right",a.alignment==2);
    auto lyrics=sub(L"Sources and timing");
    item(lyrics,Menu::online,L"Allow online lyrics (LRCLIB)",l.online);
    item(lyrics,Menu::folder,L"Choose local lyrics folder…");
    AppendMenuW(lyrics,MF_STRING|(l.directory.empty()?MF_GRAYED:0),UINT(Menu::forget),L"Clear lyrics folder");
    gap(lyrics);
    item(lyrics,Menu::earlier,L"Lyrics 100 ms earlier   (+)");
    item(lyrics,Menu::later,L"Lyrics 100 ms later   (−)");
    item(lyrics,Menu::resetOffset,L"Reset lyrics offset");
    gap(root);
    auto style=sub(L"Appearance");
    item(style,Menu::dark,L"Dark",!a.preset);
    item(style,Menu::light,L"Light",a.preset==1);
    item(style,Menu::oled,L"OLED",a.preset==2);
    item(style,Menu::adaptive,L"Adaptive artwork",a.preset==3);
    gap(style);
    item(style,Menu::accent,L"Choose accent…",a.accent>=0);
    item(style,Menu::clearAccent,L"Automatic accent",a.accent<0);
    gap(style);
    item(style,Menu::bgSolid,L"Solid background",!a.bgStyle);
    item(style,Menu::bgGradient,L"Static adaptive gradient",a.bgStyle==1);
    item(style,Menu::bgAmbient,L"Ambient flow background",a.bgStyle==2);
    gap(style);
    item(style,Menu::lyricGlowToggle,L"Active lyric glow",a.lyricGlow);
    gap(style);
    item(style,Menu::opaque,L"100% player opacity",a.playerOpacity==100);
    item(style,Menu::soft,L"85% player opacity",a.playerOpacity==85);
    item(style,Menu::faint,L"70% player opacity",a.playerOpacity==70);
    auto motion=sub(L"Motion");
    item(motion,Menu::noMotion,L"Off",!a.motion);
    item(motion,Menu::subtle,L"Subtle",a.motion==1);
    item(motion,Menu::standard,L"Standard",a.motion==2);
    item(motion,Menu::expressive,L"Expressive",a.motion==3);
    gap(motion);
    item(motion,Menu::reduced,L"Reduce motion",a.reduced);
    gap(root);
    item(root,Menu::quit,L"Exit");
    SetForegroundWindow(data.hWnd);
    auto choice=TrackPopupMenu(popup.menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,data.hWnd,nullptr);
    PostMessageW(data.hWnd,WM_NULL,0,0);
    return Menu(choice);
}
}
