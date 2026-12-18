#include "brand.h"
#include "media.h"
#include "access.h"
#include "lifecycle.h"
#include "settings.h"
#include "overlay.h"
#include "lyrics_controller.h"
#include "settings_window.h"
#include <dwmapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <thread>
#include <mutex>
#include <cstdio>
#pragma comment(lib, "advapi32.lib")

namespace wave {
using Clock = std::chrono::steady_clock;
constexpr UINT update = WM_APP + 1;
constexpr UINT_PTR progress = 1, finish = 2, checkTray = 3;
constexpr UINT reposition=WM_APP+9, lyricsReady=WM_APP+10;
constexpr UINT_PTR cueTimer=4,animationTimer=5,tipTimer=6,pressTimer=7;
struct Player {
    HWND window{};
    bool hidden{}, fixture{}, playing{};
    Renderer renderer;
    Lifecycle life;
    Tray tray;
    HICON icon{},trayIcon{};
    // Use the shell theme, independent of the player palette. All these
    // handles are shared module resources, owned by Windows.
    void selectTrayIcon() {
        HIGHCONTRASTW contrast{sizeof(contrast)};
        DWORD light{},bytes=sizeof(light);
        int resource=brand::appIcon;
        if (SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(contrast),&contrast,0) &&
            !(contrast.dwFlags&HCF_HIGHCONTRASTON) &&
            RegGetValueW(HKEY_CURRENT_USER,
                LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
                L"SystemUsesLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&bytes)==ERROR_SUCCESS)
            resource=light?brand::trayDarkIcon:brand::trayLightIcon;
        trayIcon=static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(resource),
            IMAGE_ICON,GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED));
        if (!trayIcon) trayIcon=icon;
    }
    UINT taskbar{};
    Config config;
    Visuals visuals;
    Overlay overlay;
    SettingsWindow settingsWin;
    bool inlineExpanded{}, floatingActiveState{}, immersiveActiveState{};
    int hoverChild_{};
    // Immediate acknowledgement of a transport click, until the state answers or 130 ms pass.
    int pressedChild_{};
    Status pressedStatus_{};
    void press(Action a) {
        if (a!=play && !navigation(a)) return;
        auto L=currentLayout();
        for (int i=0;i<playbackChildren;++i)
            if (L.hasChild(i+1) && L.playback[i].action==a) {
                pressedStatus_=state.status;
                pressedChild_=SetTimer(window,pressTimer,130,nullptr)?i+1:0;
                return;
            }
    }
    void release() {
        if (!pressedChild_) return;
        KillTimer(window,pressTimer);
        pressedChild_=0;
        InvalidateRect(window,nullptr,FALSE);
    }
    bool tipVisible{},tipPending{};
    Time tipDue{};
    void dismissTip() {
        if (tipPending) KillTimer(window,tipTimer);
        if (tipVisible) InvalidateRect(window,nullptr,FALSE);
        tipPending=tipVisible=false;
    }
    void hoverMode(int child) {
        dismissTip();
        if (modeTip(child,immersiveMode(config.values),inlinePanel(config.values),
                    floating(config.values),fullscreen).empty()) return;
        tipDue=Clock::now()+std::chrono::milliseconds(450);
        tipPending=SetTimer(window,tipTimer,450,nullptr)!=0;
    }
    int hoverLyric_{-1};
    bool hoverRail{};
    std::optional<float> railGrip; // Relative position within the thumb. Never a playback intent.
    bool ticking{},paletteTick{},overlayTick{},lyricsActive{},motionTick{};
    UINT timerIntervalMs_{16};
    bool fullscreen{}, positioning{};
    RECT windowed{};
    bool fullView() const {return immersiveMode(config.values) && config.values.look.fullLyrics;}
    void fitFullscreen() {
        if (positioning || IsIconic(window)) return;
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&mi)) return;
        auto r=mi.rcMonitor;
        positioning=true;
        SetWindowPos(window,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,
                     SWP_NOACTIVATE|SWP_NOZORDER);
        positioning=false;
    }
    void setFullscreen(bool on) {
        dismissTip();
        if (on==fullscreen || (on && !immersiveMode(config.values))) return;
        if (on && !GetWindowRect(window,&windowed)) return;
        if (on) persist();
        fullscreen=on;
        DWM_WINDOW_CORNER_PREFERENCE pref=on?DWMWCP_DONOTROUND:DWMWCP_ROUND;
        DwmSetWindowAttribute(window,DWMWA_WINDOW_CORNER_PREFERENCE,&pref,sizeof(pref));
        if (on) fitFullscreen();
        else {
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(MonitorFromRect(&windowed,MONITOR_DEFAULTTONEAREST),&mi)) {
                auto w=windowed.right-windowed.left,h=windowed.bottom-windowed.top;
                auto p=fit({windowed.left,windowed.top},mi.rcWork,w,h);
                SetWindowPos(window,nullptr,p.x,p.y,w,h,SWP_NOACTIVATE|SWP_NOZORDER);
                recover(window,config.values.look.immersiveW,config.values.look.immersiveH);
            }
        }
        renderer.discard();
        InvalidateRect(window,nullptr,FALSE);
    }
    void resetLyricsPage() {
        if (railGrip) cancelDrag();
        hoverRail=false;
        renderer.resetPage();
    }
    void moveRail(float y) {
        auto const& rail=renderer.scrollbar();
        if (!railGrip || !rail.length) return;
        renderer.browseTo(rail.position(y,*railGrip));
        hoverLyric_=-1;
        InvalidateRect(window,nullptr,FALSE);
    }
    bool beginRail(float x,float y) {
        auto const& rail=renderer.scrollbar();
        if (ui.drag || !fullView() || !rail.contains(x,y)) return false;
        railGrip=rail.grip(y);
        if (!hidden) SetCapture(window);
        if (hidden || GetCapture()==window) moveRail(y);
        else railGrip.reset();
        return true;
    }
    void switchView() {
        auto& a=config.values.look;
        a.fullLyrics=!a.fullLyrics;
        resetLyricsPage();
        hoverLyric_=-1;
        persist();
        refresh(true);
    }
    void browse(float delta) {
        renderer.browse(delta,Clock::now());
        hoverLyric_=-1;
        InvalidateRect(window,nullptr,FALSE);
    }
    void followLine() {
        if (railGrip) cancelDrag();
        renderer.follow();
        hoverLyric_=-1;
        InvalidateRect(window,nullptr,FALSE);
    }
    bool playerVisible() const {return life.phase==Phase::visible && !IsIconic(window);}
    void schedule(Time now) {
        bool visible=playerVisible();
        bool overlayHasGlowSurface = overlay.handle() && (visuals.look.backdrop > 0 || overlay.isEditing());
        bool ambientEnabled = visuals.ambientMoving(now);
        bool ambientPlayer = ambientEnabled && visible;
        bool ambientOverlay = ambientEnabled && overlayHasGlowSurface;
        bool transPlayer = visuals.transitioning(now) && visible;
        bool transOverlay = visuals.transitioning(now) && overlay.handle();
        bool showPlayerLyrics = inlinePanel(config.values) || immersiveMode(config.values);
        bool revealPlayer = visible && showPlayerLyrics &&
            (fullView() && visuals.lines.current.verses ? renderer.pageMoving(now) : visuals.lines.reveal.active(now));
        bool revealOverlay = visuals.lines.reveal.active(now) && overlay.handle();
        paletteTick = transPlayer || ambientPlayer;
        overlayTick = transOverlay || ambientOverlay || revealOverlay;
        // Stay scheduled for one tick after a transition ends, so its last frame is drawn.
        bool animating = visible && renderer.animating(now);
        bool motion = animating || (visible && motionTick);
        motionTick = animating;
        bool active = transPlayer || transOverlay || revealPlayer || revealOverlay || ambientPlayer || ambientOverlay || motion;
        paletteTick = paletteTick || motion;
        UINT wantedInterval = (transPlayer || transOverlay || revealPlayer || revealOverlay || motion) ? 16u : 33u;
        if (active && (!ticking || timerIntervalMs_ != wantedInterval)) {
            if (ticking) KillTimer(window,animationTimer);
            timerIntervalMs_ = wantedInterval;
            ticking = SetTimer(window,animationTimer,wantedInterval,nullptr)!=0;
        } else if (!active && ticking) {
            KillTimer(window,animationTimer);
            ticking=false;
        }
    }
    // A newly chosen profile plays once in the player, so the choice can be seen.
    void replayMotion() {
        if (!playerVisible()) return;
        auto now=Clock::now();
        renderer.replayMotion(config.values.look,now);
        schedule(now);
        InvalidateRect(window,nullptr,FALSE);
    }
    void syncSettingsWin() {
        if (settingsWin.isVisible()) {
            settingsWin.refresh(config.values,visuals,lyricsUI?lyricsUI->panel.offset:0,overlay.isEditing());
        }
    }
    void drawOverlay(Time now) noexcept {
        if (!overlay.handle()) return;
        try {overlay.render(visuals,now);}
        catch (...) {
            overlay.close();
            OutputDebugStringW(L"Waveledge floating window unavailable");
        }
    }
    static POINT transitionWindowGeometry(Settings& s,RECT currentWindowRect,RECT monitorWork,UINT dpi,bool enterImmersive) {
        if (!dpi) dpi=96;
        if (enterImmersive) {
            s.x = currentWindowRect.left;
            s.y = currentWindowRect.top;
            LONG wPx = std::min<LONG>(MulDiv(std::clamp(s.look.immersiveW,400,1600),int(dpi),96),monitorWork.right-monitorWork.left);
            LONG hPx = std::min<LONG>(MulDiv(std::clamp(s.look.immersiveH,300,1200),int(dpi),96),monitorWork.bottom-monitorWork.top);
            if (s.look.immersiveX == -1 && s.look.immersiveY == -1) {
                LONG cx = (currentWindowRect.left + currentWindowRect.right) / 2 - wPx / 2;
                LONG cy = (currentWindowRect.top + currentWindowRect.bottom) / 2 - hPx / 2;
                POINT p = fit({cx, cy}, monitorWork, wPx, hPx);
                s.look.immersiveX = p.x;
                s.look.immersiveY = p.y;
                return p;
            }
            return fit({s.look.immersiveX, s.look.immersiveY}, monitorWork, wPx, hPx);
        }
        s.look.immersiveX = currentWindowRect.left;
        s.look.immersiveY = currentWindowRect.top;
        s.look.immersiveW = std::clamp(MulDiv(currentWindowRect.right - currentWindowRect.left,96,int(dpi)),400,1600);
        s.look.immersiveH = std::clamp(MulDiv(currentWindowRect.bottom - currentWindowRect.top,96,int(dpi)),300,1200);
        LONG cw = MulDiv(width,int(dpi),96);
        LONG ch = MulDiv(height + (inlinePanel(s) ? panelHeight : 0),int(dpi),96);
        return fit({s.x, s.y}, monitorWork, cw, ch);
    }
    void configure() {
        if (hidden || stopping) return;
        auto& settings=config.values;
        bool wantImmersive = immersiveMode(settings);
        if (!wantImmersive && fullscreen) setFullscreen(false);
        if (!fullView()) resetLyricsPage();
        if (wantImmersive != immersiveActiveState && window) {
            RECT curR{};
            if (GetWindowRect(window,&curR)) {
                MONITORINFO mi{sizeof(mi)};
                if (!wantImmersive && settings.x != -1) {
                    POINT cPt{settings.x, settings.y};
                    GetMonitorInfoW(MonitorFromPoint(cPt,MONITOR_DEFAULTTONEAREST),&mi);
                } else if (wantImmersive && settings.look.immersiveX != -1) {
                    POINT iPt{settings.look.immersiveX, settings.look.immersiveY};
                    GetMonitorInfoW(MonitorFromPoint(iPt,MONITOR_DEFAULTTONEAREST),&mi);
                } else {
                    GetMonitorInfoW(MonitorFromRect(&curR,MONITOR_DEFAULTTONEAREST),&mi);
                }
                UINT dpi = GetDpiForWindow(window);
                POINT dest = transitionWindowGeometry(settings, curR, mi.rcWork, dpi, wantImmersive);
                SetWindowPos(window,nullptr,dest.x,dest.y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
                renderer.discard();
            }
        }
        inlineExpanded=inlinePanel(settings);
        floatingActiveState=floating(settings);
        immersiveActiveState=wantImmersive;
        if (!floating(settings) && overlay.isEditing()) overlay.setEditing(false);
        overlay.setSeekAllowed(enabled(state,seek));
        auto opacity=std::clamp(settings.look.playerOpacity,20,100);
        auto flags=GetWindowLongPtrW(window,GWL_EXSTYLE);
        if (opacity<100) {
            if (!(flags&WS_EX_LAYERED)) SetWindowLongPtrW(window,GWL_EXSTYLE,flags|WS_EX_LAYERED);
            BYTE effectiveAlpha=BYTE(opacity*255/100);
            SetLayeredWindowAttributes(window,0,effectiveAlpha,LWA_ALPHA);
        } else if (flags&WS_EX_LAYERED) SetWindowLongPtrW(window,GWL_EXSTYLE,flags&~LONG_PTR(WS_EX_LAYERED));
        try {overlay.configure(window,settings); settingsWin.keepAbovePlayer();}
        catch (...) {overlay.close(); OutputDebugStringW(L"Waveledge overlay creation failed");}
        if (fullscreen) fitFullscreen();
        else if (life.phase==Phase::visible && !IsIconic(window)) recover(window,playerWidth(),playerHeight());
        refresh(true);
        syncSettingsWin();
    }
    static bool canSubmitCommand(bool hiddenFlag,Phase phase,bool fromOverlay,State const& s,Command const& cmd) noexcept {
        if (hiddenFlag || phase==Phase::exiting || !cmd.targets(s) || !enabled(s,cmd.action)) return false;
        return fromOverlay || phase==Phase::visible;
    }
    static std::optional<Command> buildLyricSeekCommand(State const& s,LyricHit const& hit,uint64_t cmdTicket=0) {
        if (!enabled(s,seek) || !s.session || hit.session!=s.session || hit.track!=s.track) return std::nullopt;
        double dur=s.clock.duration();
        if (dur<=0) return std::nullopt;
        double frac=std::clamp((double(hit.playbackMs)/1000.0)/dur,0.0,1.0);
        return intent(s,seek,cmdTicket,frac);
    }
    void submitLyricSeek(LyricHit const& hit,bool fromOverlay=false) {
        if (hidden || stopping) return;
        if (auto cmd=buildLyricSeekCommand(state,hit)) submit(*cmd,fromOverlay);
    }
    static Settings defaultRecoverableSettings() {
        Settings defaults{};
        RECT work{0,0,1280,720};
        SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
        int dpi=GetDpiForSystem();
        if (!dpi) dpi=96;
        defaults.x=std::max(work.left+24,work.left);
        defaults.y=std::max(work.top+24,work.top);
        defaults.look.left=std::max(work.left,(work.left+work.right-MulDiv(defaults.look.w,dpi,96))/2);
        defaults.look.topY=std::max(work.top,work.bottom-MulDiv(defaults.look.h+48,dpi,96));
        return defaults;
    }
    void resetToDefaults() {
        if (hidden || stopping) return;
        overlay.setEditing(false);
        config.values=defaultRecoverableSettings();
        configure();
        persist();
        syncSettingsWin();
    }
    void toggleInlineLyrics() { preference(Menu::embedded); }
    void applySettingsAction(SettingsAction act,int val=0) {
        switch (act) {
        case SettingsAction::ToggleCloseToTray:
            config.values.closeToTray=!config.values.closeToTray;
            configure();
            persist();
            return;
        case SettingsAction::ToggleInlineLyrics:
            toggleInlineLyrics();
            return;
        case SettingsAction::ToggleImmersive: preference(Menu::immersiveToggle); return;
        case SettingsAction::ToggleFloatingLyrics: preference(Menu::overlay); return;
        case SettingsAction::ToggleLyricsEnabled: preference(Menu::lyricsToggle); return;
        case SettingsAction::ToggleOnlineLyrics: preference(Menu::online); return;
        case SettingsAction::ChooseLyricsFolder: preference(Menu::folder); return;
        case SettingsAction::ClearLyricsFolder: preference(Menu::forget); return;
        case SettingsAction::OffsetEarlier: preference(Menu::earlier); return;
        case SettingsAction::OffsetReset: preference(Menu::resetOffset); return;
        case SettingsAction::OffsetLater: preference(Menu::later); return;
        case SettingsAction::PresetDark: preference(Menu::dark); return;
        case SettingsAction::PresetLight: preference(Menu::light); return;
        case SettingsAction::PresetOled: preference(Menu::oled); return;
        case SettingsAction::PresetAdaptive: preference(Menu::adaptive); return;
        case SettingsAction::ChooseAccent: preference(Menu::accent); return;
        case SettingsAction::ClearAccent: preference(Menu::clearAccent); return;
        case SettingsAction::Opacity100: preference(Menu::opaque); return;
        case SettingsAction::Opacity85: preference(Menu::soft); return;
        case SettingsAction::Opacity70: preference(Menu::faint); return;
        case SettingsAction::SetPlayerOpacity:
            config.values.look.playerOpacity=std::clamp(val,20,100);
            configure();
            persist();
            return;
        case SettingsAction::BgSolid: preference(Menu::bgSolid); return;
        case SettingsAction::BgStaticGradient: preference(Menu::bgGradient); return;
        case SettingsAction::BgAmbientFlow: preference(Menu::bgAmbient); return;
        case SettingsAction::SetBgIntensity:
            config.values.look.bgIntensity=std::clamp(val,0,100);
            configure();
            persist();
            return;
        case SettingsAction::SetBgMotion:
            config.values.look.bgMotion=std::clamp(val,0,100);
            configure();
            persist();
            return;
        case SettingsAction::ToggleLyricGlow: preference(Menu::lyricGlowToggle); return;
        case SettingsAction::SetGlowIntensity:
            config.values.look.glowIntensity=std::clamp(val,0,100);
            configure();
            persist();
            return;
        case SettingsAction::ToggleEditOverlay:
            if (floating(config.values)) {
                overlay.setEditing(!overlay.isEditing());
                config.values.look.locked=overlay.isEditing()?0:1;
                drawOverlay(Clock::now());
                persist();
                syncSettingsWin();
            }
            return;
        case SettingsAction::RestoreOverlay:
            preference(Menu::restore);
            overlay.setEditing(true);
            drawOverlay(Clock::now());
            syncSettingsWin();
            return;
        case SettingsAction::ToggleOverlayLock: preference(Menu::toggleLock); return;
        case SettingsAction::ToggleOverlayTop: preference(Menu::top); return;
        case SettingsAction::ToggleOverlayPass: preference(Menu::pass); return;
        case SettingsAction::SetOverlayBackdrop:
            config.values.look.backdrop=std::clamp(val,0,100);
            configure();
            persist();
            return;
        case SettingsAction::OverlayNarrower: preference(Menu::narrower); return;
        case SettingsAction::OverlayWider: preference(Menu::wider); return;
        case SettingsAction::OverlayShorter: preference(Menu::shorter); return;
        case SettingsAction::OverlayTaller: preference(Menu::taller); return;
        case SettingsAction::FontSegoe: preference(Menu::segoe); return;
        case SettingsAction::FontGeorgia: preference(Menu::georgia); return;
        case SettingsAction::FontCalibri: preference(Menu::calibri); return;
        case SettingsAction::SetFontSize:
            config.values.look.lyricSize=std::clamp(val,12,Renderer::adaptiveOverlayMaxDip(config.values.look));
            configure();
            persist();
            return;
        case SettingsAction::ToggleFitToWindow: preference(Menu::fitToWindow); return;
        case SettingsAction::SpacingTighter: preference(Menu::tighter); return;
        case SettingsAction::SpacingLooser: preference(Menu::looser); return;
        case SettingsAction::AlignLeft: preference(Menu::left); return;
        case SettingsAction::AlignCenter: preference(Menu::center); return;
        case SettingsAction::AlignRight: preference(Menu::right); return;
        case SettingsAction::ToggleContextLines: preference(Menu::context); return;
        case SettingsAction::MotionOff: preference(Menu::noMotion); replayMotion(); return;
        case SettingsAction::MotionSubtle: preference(Menu::subtle); replayMotion(); return;
        case SettingsAction::MotionStandard: preference(Menu::standard); replayMotion(); return;
        case SettingsAction::MotionExpressive: preference(Menu::expressive); replayMotion(); return;
        case SettingsAction::ToggleReduceMotion: preference(Menu::reduced); return;
        case SettingsAction::ResetToDefaults: resetToDefaults(); return;
        default: return;
        }
    }
    void openSettings(SettingsCategory cat=SettingsCategory::General) {
        if (hidden || stopping) return;
        settingsWin.open(icon,config.values,visuals,lyricsUI?lyricsUI->panel.offset:0,overlay.isEditing(),cat,
            {[this](SettingsAction act,int val){ applySettingsAction(act,val); }, {}},window);
    }
    void menu() {
        dismissTip();
        if (hidden || stopping) return;
        auto action=tray.popup(life.phase==Phase::visible,config.values);
        if (stopping) return;
        switch (action) {
        case Menu::toggle: transition(Intent::toggle); break;
        case Menu::recoverPlayer:
            config.values.look.playerOpacity=100;
            transition(Intent::show);
            configure();
            persist();
            break;
        case Menu::settings: openSettings(SettingsCategory::General); break;
        case Menu::editOverlay:
            if (!floating(config.values)) preference(Menu::overlay);
            if (floating(config.values)) {
                overlay.setEditing(true);
                drawOverlay(Clock::now());
            }
            openSettings(SettingsCategory::Floating);
            break;
        case Menu::preference:
            config.values.closeToTray=!config.values.closeToTray;
            configure();
            persist();
            break;
        case Menu::quit: transition(Intent::quit); break;
        default: preference(action); break;
        }
    }
    std::filesystem::path path;
    bool stopping{}, moving{};
    std::unique_ptr<LyricsController> lyricsUI;
    int fullscreenDip(bool horizontal) const {
        RECT client{};
        GetClientRect(window,&client);
        return logical(horizontal?client.right:client.bottom);
    }
    int playerWidth() const { return fullscreen ? fullscreenDip(true) : immersiveMode(config.values) ? std::clamp(config.values.look.immersiveW,400,1600) : width; }
    int playerHeight() const { return fullscreen ? fullscreenDip(false) : immersiveMode(config.values) ? std::clamp(config.values.look.immersiveH,300,1200) : (height+(inlinePanel(config.values)?panelHeight:0)); }
    PlayerLayout currentLayout() const {
        return computePlayerLayout(playerWidth(),playerHeight(),immersiveMode(config.values),inlinePanel(config.values));
    }
    Time nextCue=Time::max();
    void stopCue() {
        nextCue=Time::max();
        KillTimer(window,cueTimer);
    }
    void syncLyrics(bool invalidate=true,bool force=false) {
        stopCue();
        if (stopping) return;
        auto const& prefs=config.values.lyrics;
        // Cancel once. Retain the sleeping service so a blocked provider never
        // makes a menu action wait for a worker join or lose the track offset.
        if (!prefs.enabled && !lyricsActive) {schedule(Clock::now()); return;}
        lyricsActive=prefs.enabled;
        bool playerShowingLyrics = playerVisible() && (inlinePanel(config.values) || immersiveMode(config.values));
        bool visible=needsLyrics(config.values,playerVisible()) && (overlay.handle() || playerShowingLyrics);
        if (!lyricsUI && visible)
            lyricsUI=std::make_unique<LyricsController>([hwnd=window]{ PostMessageW(hwnd,lyricsReady,0,0); });
        auto sampled=Clock::now();
        if (lyricsUI) lyricsUI->update(state,prefs,sampled,visible);
        if (!visible) {
            resetLyricsPage();
            visuals.lines={};
            schedule(sampled);
            return;
        }
        if (fullView() && visuals.lines.current.verses!=lyricsUI->panel.verses) resetLyricsPage();
        bool changed=visuals.lines.change(lyricsUI->panel,state,sampled,visuals.controller.current().motion.lyric_scroll_ms,
            visuals.look.motion==3?Ease::glide:Ease::out);
        if (lyricsUI->delay) {
            nextCue=sampled+std::chrono::milliseconds(*lyricsUI->delay);
            // Retain WM_TIMER during nested menu and move loops.
            SetTimer(window,cueTimer,*lyricsUI->delay,nullptr);
        }
        if (changed || force) {
            if (fullView() && !playerShowingLyrics) resetLyricsPage();
            if (invalidate && playerShowingLyrics) InvalidateRect(window,nullptr,FALSE);
            drawOverlay(sampled);
        }
        schedule(sampled);
    }
    void preference(Menu action) {
        dismissTip();
        HWND prompt=settingsWin.isVisible()?settingsWin.handle():window;
        auto& prefs=config.values.lyrics;
        switch(action) {
        case Menu::lyricsToggle:
            prefs.enabled=!prefs.enabled;
            if (prefs.enabled && !config.values.look.floating && !immersiveMode(config.values)) config.values.look.inlineLyrics=1;
            break;
        case Menu::online:
            if (!prefs.online && MessageBoxW(prompt,
                L"Allow LRCLIB to receive title, artist, album and duration for online lookups? "
                L"The service also receives your IP address. Local lyrics are checked first.",
                L"Waveledge online lyrics",MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES) return;
            prefs.online=!prefs.online;
            break;
        case Menu::folder: {
            auto dialog=winrt::create_instance<IFileOpenDialog>(CLSID_FileOpenDialog);
            if (FAILED(dialog->SetOptions(FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_DONTADDTORECENT)) ||
                FAILED(dialog->Show(prompt))) return;
            winrt::com_ptr<IShellItem> folder;
            struct Path { PWSTR value{}; ~Path(){CoTaskMemFree(value);} } pathName;
            if (FAILED(dialog->GetResult(folder.put())) ||
                FAILED(folder->GetDisplayName(SIGDN_FILESYSPATH,&pathName.value))) return;
            prefs.directory=pathName.value;
            break;
        }
        case Menu::forget: prefs.directory.clear(); break;
        case Menu::earlier: case Menu::later: case Menu::resetOffset:
            if (lyricsUI && prefs.enabled) {
                lyricsUI->adjust(state,action==Menu::earlier?100:action==Menu::later?-100:0);
                syncLyrics();
                syncSettingsWin();
            }
            return;
        case Menu::restore:
            if (!changeAppearance(prompt,config.values,action)) return;
            overlay.setEditing(true);
            break;
        case Menu::toggleLock:
            if (!changeAppearance(prompt,config.values,action)) return;
            overlay.setEditing(!config.values.look.locked);
            break;
        default: if (!changeAppearance(prompt,config.values,action)) return;
        }
        configure();
        if (!hidden && !persist() && !stopping)
            MessageBoxW(prompt,L"Could not save preferences. Changes apply only to this session. "
                L"Check online consent before the next launch.",L"Waveledge",MB_OK|MB_ICONWARNING);
    }
    bool persist() {
        if (hidden || config.status==Load::protectedFile) return false;
        RECT r{};
        if (!fullscreen && !IsIconic(window) && IsWindowVisible(window) && GetWindowRect(window,&r)) {
            if (immersiveMode(config.values)) {
                UINT dpi=GetDpiForWindow(window);
                if (!dpi) dpi=96;
                config.values.look.immersiveX=r.left;
                config.values.look.immersiveY=r.top;
                config.values.look.immersiveW=std::clamp(MulDiv(r.right-r.left,96,int(dpi)),400,1600);
                config.values.look.immersiveH=std::clamp(MulDiv(r.bottom-r.top,96,int(dpi)),300,1200);
            } else {
                config.values.x=r.left;
                config.values.y=r.top;
            }
        }
        if (saveSettings(path,config.values)) return true;
        OutputDebugStringW(L"Waveledge settings save failed");
        return false;
    }
    void transition(Intent action) {
        dismissTip();
        if (hidden || stopping) return;
        auto before=life.phase;
        bool canHide=action==Intent::hide || action==Intent::toggle ||
                     (action==Intent::close && config.values.closeToTray);
        bool ready=canHide && tray.ensure(window,trayIcon);
        switch (life.apply(action,ready,config.values.closeToTray)) {
        case Phase::exiting:
            DestroyWindow(window);
            break;
        case Phase::tucked:
            if (fullscreen) setFullscreen(false);
            if (ui.drag || railGrip) cancelDrag();
            KillTimer(window,progress);
            syncLyrics();
            ShowWindow(window,SW_HIDE);
            break;
        case Phase::visible:
            if (before==Phase::tucked || action==Intent::show) {
                recover(window,playerWidth(),playerHeight());
                ShowWindow(window,IsIconic(window)?SW_RESTORE:SW_SHOWNOACTIVATE);
                refresh();
            }
            break;
        }
    }
    void shutdown() {
        dismissTip();
        if (stopping) return;
        stopping=true;
        if (railGrip) cancelDrag();
        KillTimer(window,animationTimer);
        KillTimer(window,pressTimer);
        settingsWin.close();
        overlay.close();
        stopCue();
        if (lyricsUI) lyricsUI->shutdown();
        if (accessible) accessible->disconnect();
        KillTimer(window,progress);
        KillTimer(window,finish);
        KillTimer(window,checkTray);
        if (worker.joinable()) worker.request_stop();
        inbox->close();
        tray.remove();
        persist();
        if (worker.joinable()) worker.join();
    }
    Pending ui;
    winrt::com_ptr<Accessible> accessible;
    void focusChild(int id) {
        ui.focus=id;
        InvalidateRect(window,nullptr,FALSE);
        if (id && !hidden) NotifyWinEvent(EVENT_OBJECT_FOCUS,window,OBJID_CLIENT,id);
    }
    bool activate(int id) {
        bool imm=immersiveMode(config.values);
        if (hidden || stopping || life.phase!=Phase::visible || !usable(state,id,imm)) return false;
        if (id==closeChildId) return PostMessageW(window,WM_CLOSE,0,0)!=FALSE;
        if (id==settingsChildId) {
            openSettings(overlay.isEditing()?SettingsCategory::Floating:SettingsCategory::General);
            return true;
        }
        if (id==fullscreenId) { setFullscreen(!fullscreen); return true; }
        if (id==lyricsToggleChildId) { if (imm) switchView(); else toggleInlineLyrics(); return true; }
        if (id==immersiveToggleChildId) { preference(Menu::immersiveToggle); return true; }
        if (id==floatingToggleChildId) { preference(Menu::overlay); return true; }
        auto a=currentLayout().childArea(id).action;
        if (a==seek || a==volume) return false;
        submit(intent(state,a,0));
        return !ui.full;
    }
    void key(UINT code) {
        bool imm=immersiveMode(config.values);
        if (imm && code==VK_F11) {setFullscreen(!fullscreen);return;}
        if (fullView()) {
            if (code==VK_NEXT || code==VK_PRIOR) {browse((playerHeight()-140)*(code==VK_NEXT?.82f:-.82f));return;}
            if (code==VK_END && !ui.focus) {followLine();return;}
        }
        if (config.values.lyrics.enabled && lyricsUI) {
            if (code==VK_ADD || code==VK_OEM_PLUS) { preference(Menu::earlier); return; }
            if (code==VK_SUBTRACT || code==VK_OEM_MINUS) { preference(Menu::later); return; }
            if (code==VK_NEXT || code==VK_PRIOR) {
                lyricsUI->scroll(code==VK_NEXT?1:-1);
                syncLyrics();
                return;
            }
        }
        if (code==VK_TAB) {
            auto layout=currentLayout();
            bool reverse=GetKeyState(VK_SHIFT)<0;
            int id=tab(state,ui.focus,reverse,imm);
            if (!layout.hasChild(id)) id=tab(state,id,reverse,imm);
            focusChild(id);
            return;
        }
        if (code==VK_SPACE || code==VK_RETURN) {
            if (ui.focus) activate(ui.focus);
            else submit(intent(state,play,0));
            return;
        }
        if (!usable(state,ui.focus,imm)) return;
        auto a=currentLayout().childArea(ui.focus).action;
        if (a!=volume && a!=seek) return;
        int direction;
        switch(code) {
        case VK_LEFT: case VK_DOWN: direction=-1; break;
        case VK_RIGHT: case VK_UP: direction=1; break;
        case VK_HOME: direction=0; break;
        case VK_END: direction=2; break;
        default: return;
        }
        double length=a==seek?state.clock.duration():1.;
        if (length<=0) return;
        auto current=ui.preview(state,a).value_or(a==seek ?
            state.clock.position(Clock::now())/length : state.audio.level);
        submit(intent(state,a,0,adjust(current,a==seek?5./length:.05,direction)));
    }
    uint64_t ticket{};
    std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();
    State state;
    unsigned frames{};
    bool ink{};
    std::mutex lock;
    std::optional<State> pending;
    std::jthread worker; // destroyed first

    void send(State const& value) {
        std::lock_guard guard(lock);
        bool post = !pending;
        pending = value;
        if (post && !PostMessageW(window,update,0,0)) pending.reset();
    }
    void start() {
        if (!hidden) {
            immersiveActiveState=immersiveMode(config.values);
            accessible.attach(new Accessible(window,state,ui,&inlineExpanded,&floatingActiveState,&immersiveActiveState,&fullscreen,&config.values.look.fullLyrics));
            selectTrayIcon();
            taskbar=RegisterWindowMessageW(L"TaskbarCreated");
            configure();
            tray.ensure(window,trayIcon);
            winrt::check_bool(SetTimer(window,checkTray,5000,nullptr)!=0);
        }
        if (hidden) winrt::check_bool(SetTimer(window,finish,10000,nullptr)!=0);
        if (fixture) {
            State mock;
            mock.session = 1;
            mock.caps = {true,true,true,true,true,true,true};
            mock.end = 1800000000;
            mock.shuffle = false;
            mock.audio = {L"synthetic",0.6f,false};
            mock.status = playing ? Status::playing : Status::paused;
            mock.title = L"Café · 夜空 · مرحباً";
            mock.artist = L"Waveledge test";
            auto now = Clock::now();
            mock.clock.update(Sample{30,180,1,now},mock.status,1,now);
            send(mock);
        } else {
            worker = std::jthread([this](std::stop_token token){
                follow(token,[this](State const& value){send(value);},inbox);
            });
        }
    }
    void paint() {
        if (Clock::now()>=nextCue) syncLyrics(false);
        bool imm = immersiveMode(config.values);
        static const LyricsPanel disabled{L"LYRICS",L"",L"Lyrics are off. Enable them in Settings → Lyrics.",L"",0,0,0,true};
        auto panel=imm && !config.values.lyrics.enabled ? &disabled :
            lyricsUI && (inlinePanel(config.values) || imm)?&visuals.lines.current:nullptr;
        PlayerChrome chrome{inlinePanel(config.values),hoverChild_,hoverLyric_,enabled(state,seek),floating(config.values),imm,playerWidth(),playerHeight(),fullscreen};
        chrome.showModeTip=tipVisible;
        chrome.pressedChild=pressedChild_;
        chrome.railHot=hoverRail || railGrip.has_value();
        if (!renderer.draw(hidden ? nullptr : window,state,ui,Clock::now(),panel,&visuals,chrome)) {
            if (!renderer.draw(hidden ? nullptr : window,state,ui,Clock::now(),panel,&visuals,chrome))
                throw winrt::hresult_error(D2DERR_RECREATE_TARGET);
        }
        if (railGrip && !renderer.scrollbar().length) cancelDrag();
        if (fullView() || renderer.animating(Clock::now())) schedule(Clock::now());
        ++frames;
        if (hidden) ink = renderer.hasInk();
    }
    void refresh(bool force=false) {
        if (stopping) return;
        overlay.setSeekAllowed(enabled(state,seek));
        visuals.setPlaying(state.status==Status::playing,Clock::now());
        bool changed=(playerVisible() || overlay.handle()) && visuals.update(config.values.look,state.cover,Clock::now());
        syncLyrics(false,force || changed);
        if (force || changed) syncSettingsWin();
        KillTimer(window,progress);
        auto now = Clock::now();
        if (!playerVisible()) return;
        if (state.clock.moving(now) && !IsIconic(window)) {
            auto L=currentLayout();
            double scrubW=std::max(1.0,double(L.playback[0].w));
            // One pixel of progress per tick, with a one-second upper bound.
            auto interval = std::clamp(state.clock.duration()*1000/scrubW,100.,1000.);
            winrt::check_bool(SetTimer(window,progress,static_cast<UINT>(interval),nullptr)!=0);
        }
        if (hidden) paint();
        else InvalidateRect(window,nullptr,FALSE);
    }
    void submit(Command cmd,bool fromOverlay=false) {
        if (stopping || !canSubmitCommand(hidden,life.phase,fromOverlay,state,cmd)) return;
        cmd.ticket = ++ticket;
        ui.full = !inbox->submit(cmd);
        if (!ui.full) {
            ui.submitted(cmd);
            if (!fromOverlay) press(cmd.action);
        }
        if (playerVisible()) InvalidateRect(window,nullptr,FALSE);
    }
    int logical(int coordinate) const {
        return MulDiv(coordinate,96,GetDpiForWindow(window));
    }
    bool overFullscreen(PlayerLayout const& l,int x,int y) const {
        return l.immersive && (l.fullscreen.contains(x,y) ||
            (fullscreen && l.w>700 && x>=l.fullscreen.x-110 && x<l.fullscreen.x && y>=10 && y<34));
    }
    int hitChild(int x,int y) const {
        auto L=currentLayout();
        if (L.close.contains(x,y)) return closeChildId;
        if (L.settings.contains(x,y)) return settingsChildId;
        if (L.floatingToggle.contains(x,y)) return floatingToggleChildId;
        if (L.immersiveToggle.contains(x,y)) return immersiveToggleChildId;
        if (overFullscreen(L,x,y)) return fullscreenId;
        if (L.lyricsToggle.contains(x,y)) return lyricsToggleChildId;
        for (int i=0;i<playbackChildren;++i) {
            if (L.hasChild(i+1) && L.playback[i].contains(x,y))
                return enabled(state,L.playback[i].action) ? i+1 : 0;
        }
        return 0;
    }
    void cancelDrag() {
        railGrip.reset();
        hoverRail=false;
        ui.drag.reset();
        if (!hidden && GetCapture()==window) ReleaseCapture();
        InvalidateRect(window,nullptr,FALSE);
    }
    LRESULT message(UINT msg, WPARAM w, LPARAM l) {
        if (!hidden && taskbar && msg==taskbar && !stopping) {
            if (!tray.ensure(window,trayIcon)) transition(Intent::lostTray);
            return 0;
        }
        switch (msg) {
        case WM_GETOBJECT:
            if (accessible && !stopping && LONG(l)==OBJID_CLIENT)
                return LresultFromObject(IID_IAccessible,w,accessible.get());
            break;
        case Accessible::invoke:
            return w>0 && w<=fullscreenId && activate(int(w));
        case WM_KILLFOCUS:
            dismissTip();
            if (ui.focus) focusChild(0);
            break;
        case Tray::callback:
            if (hidden || !tray.installed || stopping) return 0;
            switch (LOWORD(l)) {
            case NIN_SELECT: case NIN_KEYSELECT:
                transition(Intent::toggle);
                break;
            case WM_CONTEXTMENU:
                menu();
                break;
            }
            return 0;
        case WM_CONTEXTMENU: menu(); return 0;
        case Overlay::changed: if (!stopping) { persist(); syncSettingsWin(); } [[fallthrough]];
        case Overlay::redraw: drawOverlay(Clock::now()); return 0;
        case Overlay::editDone:
            if (!stopping) {
                overlay.setEditing(false);
                config.values.look.locked=1;
                drawOverlay(Clock::now());
                persist();
                syncSettingsWin();
            }
            return 0;
        case Overlay::restoreRequested:
            if (!stopping) {
                preference(Menu::restore);
                overlay.setEditing(true);
                drawOverlay(Clock::now());
                syncSettingsWin();
            }
            return 0;
        case Overlay::editStarted:
            if (!stopping) {
                config.values.look.locked=0;
                drawOverlay(Clock::now());
                persist();
                syncSettingsWin();
            }
            return 0;
        case Overlay::seekRequested:
            if (!stopping) {
                if (auto hit=overlay.takePendingSeek()) submitLyricSeek(*hit,true);
            }
            return 0;
        case Overlay::settingsRequested:
            if (!stopping) openSettings(SettingsCategory::Floating);
            return 0;
        case WM_CLOSE:
            if (!hidden) transition(Intent::close);
            else DestroyWindow(window);
            return 0;
        case WM_QUERYENDSESSION: return TRUE;
        case WM_ENDSESSION:
            if (w) DestroyWindow(window);
            return 0;
        case WM_THEMECHANGED:
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            if (!hidden && !stopping && taskbar) {
                auto previousIcon=trayIcon;
                selectTrayIcon();
                if (previousIcon!=trayIcon && !tray.ensure(window,trayIcon)) transition(Intent::lostTray);
            }
            if (msg==WM_THEMECHANGED) break;
            if (!hidden) PostMessageW(window,reposition,0,0);
            break;
        case WM_ENTERSIZEMOVE:
            moving=true;
            return 0;
        case WM_EXITSIZEMOVE:
            moving=false;
            [[fallthrough]];
        case reposition:
            if (!hidden && !moving && !stopping) {
                configure();
                persist();
            }
            return 0;
        case update: {
            {
                std::lock_guard guard(lock);
                if (!pending) return 0;
                state = std::move(*pending);
                pending.reset();
            }
            ui.reconcile(state);
            if (pressedChild_ && state.status!=pressedStatus_) release();
            if (ui.focus && !usable(state,ui.focus,immersiveMode(config.values)))
                focusChild(tab(state,ui.focus,false,immersiveMode(config.values)));
            if (!hidden && !stopping) NotifyWinEvent(EVENT_OBJECT_STATECHANGE,window,OBJID_CLIENT,CHILDID_SELF);
            if (ui.drag && (!ui.drag->targets(state) || !enabled(state,ui.drag->action))) cancelDrag();
            refresh();
            return 0;
        }
        case lyricsReady: syncLyrics(); return 0;
        case WM_TIMER:
            if (w==tipTimer) {
                if (!tipPending || Clock::now()<tipDue) return 0;
                dismissTip();
                if (!hidden && !stopping && playerVisible() && !ui.drag && !railGrip) {
                    tipVisible=true;
                    InvalidateRect(window,nullptr,FALSE);
                }
                return 0;
            }
            if (w==pressTimer) { release(); return 0; }
            if (w==animationTimer && ticking && !stopping) {
                auto now=Clock::now();
                if (playerVisible() && (inlinePanel(config.values) || immersiveMode(config.values) || paletteTick))
                    InvalidateRect(window,nullptr,FALSE);
                if (overlayTick) drawOverlay(now);
                schedule(now);
                return 0;
            }
            if (w==cueTimer) { syncLyrics(); return 0; }
            if (w == finish && hidden) DestroyWindow(window);
            else if (w == progress) refresh();
            else if (w==checkTray && !hidden && !stopping &&
                     (!tray.installed || life.phase==Phase::tucked) && !tray.ensure(window,trayIcon))
                transition(Intent::lostTray);
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(window,&ps);
            EndPaint(window,&ps);
            if (!hidden && life.phase==Phase::visible && !IsIconic(window)) paint();
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_GETMINMAXINFO:
            if (!hidden && !fullscreen && immersiveMode(config.values)) {
                auto* mmi = reinterpret_cast<MINMAXINFO*>(l);
                UINT dpi = GetDpiForWindow(window);
                if (!dpi) dpi = 96;
                mmi->ptMinTrackSize = {MulDiv(400,int(dpi),96), MulDiv(300,int(dpi),96)};
                mmi->ptMaxTrackSize = {MulDiv(1600,int(dpi),96), MulDiv(1200,int(dpi),96)};
                return 0;
            }
            break;
        case WM_NCHITTEST:
            if (!hidden && !fullscreen && immersiveMode(config.values) && life.phase==Phase::visible) {
                RECT wr{};
                if (GetWindowRect(window,&wr)) {
                    POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                    UINT dpi = GetDpiForWindow(window);
                    if (!dpi) dpi = 96;
                    int edge = MulDiv(7,int(dpi),96);
                    int corner = MulDiv(14,int(dpi),96);
                    bool left = pt.x < wr.left + edge;
                    bool right = pt.x >= wr.right - edge;
                    bool top = pt.y < wr.top + edge;
                    bool bottom = pt.y >= wr.bottom - edge;
                    if (pt.x < wr.left + corner && pt.y < wr.top + corner) return HTTOPLEFT;
                    if (pt.x >= wr.right - corner && pt.y < wr.top + corner) return HTTOPRIGHT;
                    if (pt.x < wr.left + corner && pt.y >= wr.bottom - corner) return HTBOTTOMLEFT;
                    if (pt.x >= wr.right - corner && pt.y >= wr.bottom - corner) return HTBOTTOMRIGHT;
                    if (left) return HTLEFT;
                    if (right) return HTRIGHT;
                    if (top) return HTTOP;
                    if (bottom) return HTBOTTOM;
                }
            }
            break;
        case WM_SIZE:
            dismissTip();
            if (railGrip) cancelDrag();
            if (!hidden && w!=SIZE_MINIMIZED) {
                if (!fullscreen && immersiveMode(config.values) && moving) {
                    UINT dpi = GetDpiForWindow(window);
                    if (!dpi) dpi = 96;
                    config.values.look.immersiveW = std::clamp(MulDiv(LOWORD(l),96,int(dpi)),400,1600);
                    config.values.look.immersiveH = std::clamp(MulDiv(HIWORD(l),96,int(dpi)),300,1200);
                    InvalidateRect(window,nullptr,FALSE);
                } else {
                    renderer.discard();
                    refresh();
                }
            } else { KillTimer(window,progress); if (!hidden) syncLyrics(); }
            return 0;
        case WM_DPICHANGED: {
            if (railGrip) cancelDrag();
            if (fullscreen) {
                renderer.discard();
                PostMessageW(window,reposition,0,0);
                return 0;
            }
            auto suggested = reinterpret_cast<RECT*>(l);
            renderer.discard();
            SetWindowPos(window,nullptr,suggested->left,suggested->top,MulDiv(playerWidth(),LOWORD(w),96),
                         MulDiv(playerHeight(),LOWORD(w),96),SWP_NOACTIVATE|SWP_NOZORDER);
            if (!hidden) PostMessageW(window,reposition,0,0);
            refresh();
            return 0;
        }
        case WM_MOUSEWHEEL:
            if (!hidden && fullView() && playerVisible() && !ui.drag && !railGrip) {
                browse(-float(GET_WHEEL_DELTA_WPARAM(w))/WHEEL_DELTA*std::clamp(config.values.look.lyricSize*3,50,160));
                return 0;
            }
            break;
        case WM_LBUTTONDOWN: {
            dismissTip();
            if (hidden || life.phase!=Phase::visible) return 0;
            if (ui.focus) focusChild(0);
            int x = logical(GET_X_LPARAM(l)), y = logical(GET_Y_LPARAM(l));
            if (railGrip || beginRail(float(x),float(y))) return 0;
            auto L = currentLayout();
            if (L.hasOffsetBar && x>=L.offsetStrip.left && x<=L.offsetStrip.right && y>=L.offsetStrip.top && y<=L.offsetStrip.bottom) {
                preference(x<=L.offsetMinus.right?Menu::later:x>=L.offsetPlus.left?Menu::earlier:Menu::resetOffset);
                return 0;
            }
            for (int i=0;i<playbackChildren;++i) {
                if (!L.hasChild(i+1)) continue;
                auto area = L.playback[i];
                if (!area.contains(x,y)) continue;
                if (!enabled(state,area.action)) return 0;
                auto cmd = intent(state,area.action,0,area.fraction(x));
                if (area.action==seek || area.action==volume) {
                    ui.drag = cmd;
                    SetCapture(window);
                    InvalidateRect(window,nullptr,FALSE);
                } else submit(cmd);
                return 0;
            }
            if (L.close.contains(x,y)) { PostMessageW(window,WM_CLOSE,0,0); return 0; }
            if (L.settings.contains(x,y)) { openSettings(overlay.isEditing()?SettingsCategory::Floating:SettingsCategory::General); return 0; }
            if (L.floatingToggle.contains(x,y)) { preference(Menu::overlay); return 0; }
            if (L.immersiveToggle.contains(x,y)) { preference(Menu::immersiveToggle); return 0; }
            if (L.lyricsToggle.contains(x,y)) { activate(lyricsToggleChildId); return 0; }
            if (overFullscreen(L,x,y)) {setFullscreen(!fullscreen); return 0;}
            if (fullView() && renderer.browsing() && L.resume.contains(x,y) && visuals.lines.current.verses && !visuals.lines.current.verses->empty() && visuals.lines.current.verses->front().startMs) {
                followLine(); return 0;
            }
            if ((inlinePanel(config.values) || L.immersive) && enabled(state,seek)) {
                if (auto hit=renderer.hitTestLyric(float(x),float(y))) {
                    if (fullView()) followLine();
                    submitLyricSeek(*hit);
                    return 0;
                }
            }
            if (fullscreen) return 0;
            {
                POINT point{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
                ClientToScreen(window,&point);
                SendMessageW(window,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(point.x,point.y));
            }
            return 0;
        }
        case WM_SETCURSOR:
            if (!hidden && LOWORD(l)==HTCLIENT) {
                POINT pt{};
                GetCursorPos(&pt);
                ScreenToClient(window,&pt);
                int x=logical(pt.x), y=logical(pt.y);
                auto L=currentLayout();
                bool overOffset=L.hasOffsetBar && x>=L.offsetStrip.left && x<=L.offsetStrip.right && y>=L.offsetStrip.top && y<=L.offsetStrip.bottom;
                bool overLyric=(inlinePanel(config.values) || L.immersive) && enabled(state,seek) &&
                    renderer.hitTestLyric(float(x),float(y)).has_value();
                SetCursor(LoadCursorW(nullptr,(overOffset || overLyric || (fullView() && renderer.scrollbar().contains(float(x),float(y))) || (fullView() && renderer.browsing() && L.resume.contains(x,y)) || hitChild(x,y)!=0)?IDC_HAND:IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_MOUSEMOVE:
            if (!hidden && railGrip) {
                moveRail(float(logical(GET_Y_LPARAM(l))));
            } else if (!hidden && ui.drag) {
                auto L = currentLayout();
                auto area = ui.drag->action==seek ? L.playback[0] : L.playback[playbackChildren - 1];
                ui.drag->fraction = area.fraction(logical(GET_X_LPARAM(l)));
                InvalidateRect(window,nullptr,FALSE);
            } else if (!hidden) {
                TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,window,0};
                TrackMouseEvent(&tme);
                int x=logical(GET_X_LPARAM(l)), y=logical(GET_Y_LPARAM(l));
                int h=hitChild(x,y);
                int hl=-1;
                if (h==0 && (inlinePanel(config.values) || immersiveMode(config.values)) && enabled(state,seek)) {
                    if (auto hit=renderer.hitTestLyric(float(x),float(y))) hl=hit->kind;
                }
                bool hot=fullView() && renderer.scrollbar().contains(float(x),float(y));
                if (h!=hoverChild_ || hl!=hoverLyric_ || hot!=hoverRail) {
                    hoverRail=hot;
                    if (h!=hoverChild_) hoverMode(h);
                    hoverChild_=h;
                    hoverLyric_=hl;
                    InvalidateRect(window,nullptr,FALSE);
                }
            }
            return 0;
        case WM_MOUSELEAVE:
            dismissTip();
            if (!hidden && (hoverChild_!=0 || hoverLyric_!=-1 || hoverRail)) {
                hoverRail=false;
                hoverChild_=0;
                hoverLyric_=-1;
                InvalidateRect(window,nullptr,FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (!hidden && railGrip) {
                moveRail(float(logical(GET_Y_LPARAM(l))));
                cancelDrag();
            } else if (!hidden && ui.drag) {
                auto L = currentLayout();
                auto area = ui.drag->action==seek ? L.playback[0] : L.playback[playbackChildren - 1];
                ui.drag->fraction = area.fraction(logical(GET_X_LPARAM(l)));
                auto cmd = *ui.drag;
                cancelDrag();
                submit(cmd);
                InvalidateRect(window,nullptr,FALSE);
            }
            return 0;
        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            dismissTip();
            if (ui.drag || railGrip) cancelDrag();
            return 0;
        case WM_KEYDOWN:
            dismissTip();
            if (hidden) return 0;
            if (railGrip) {
                if (w==VK_ESCAPE) cancelDrag();
                return 0;
            }
            if (w==VK_F10 && GetKeyState(VK_SHIFT)<0) {menu(); return 0;}
            if (w==VK_ESCAPE && (l & (1LL<<30))) return 0;
            if (w==VK_ESCAPE && fullscreen) {setFullscreen(false); return 0;}
            if (w==VK_F11 && (l & (1LL<<30))) return 0;
            if (ui.drag && w==VK_ESCAPE) { cancelDrag(); return 0; }
            if (!(l & (1LL<<30)) || (w!=VK_SPACE && w!=VK_RETURN)) key(UINT(w));
            if (w == VK_ESCAPE) PostMessageW(window,WM_CLOSE,0,0);
            return 0;
        case WM_DESTROY:
            shutdown();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window,msg,w,l);
    }
};

LRESULT CALLBACK route(HWND hwnd, UINT msg, WPARAM w, LPARAM l) noexcept {
    auto player = reinterpret_cast<Player*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        player = static_cast<Player*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        player->window = hwnd;
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(player));
    }
    if (!player) return DefWindowProcW(hwnd,msg,w,l);
    try { return player->message(msg,w,l); }
    catch (...) { PostQuitMessage(1); return 0; }
}

int run(HINSTANCE instance, std::wstring_view mode) {
    Instance primary;
    auto const instanceName=L"Local\\Waveledge.Native.Restore.52b41893";
    if (mode.empty() && !primary.acquire(instanceName)) return 0;
    Player player;
    player.hidden = !mode.empty();
    player.fixture = mode == L"--paused" || mode == L"--playing";
    player.playing = mode == L"--playing";
    if (player.hidden && !player.fixture && mode != L"--check") return 2;
    if (!player.hidden) {
        player.path=settingsPath();
        player.config=loadSettings(player.path);
        adoptIndependentAmbientMotion(player.path,player.config);
    }
    player.icon=LoadIconW(instance,MAKEINTRESOURCEW(brand::appIcon));
    winrt::check_pointer(player.icon);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hIcon=player.icon;
    wc.hIconSm=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(brand::appIcon),IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED));
    wc.lpfnWndProc = route;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
    wc.lpszClassName = L"WaveledgeNative";
    winrt::check_bool(RegisterClassExW(&wc));
    int dpi = GetDpiForSystem();
    int initX = (immersiveMode(player.config.values) && player.config.values.look.immersiveX!=-1)
        ? player.config.values.look.immersiveX : player.config.values.x;
    int initY = (immersiveMode(player.config.values) && player.config.values.look.immersiveY!=-1)
        ? player.config.values.look.immersiveY : player.config.values.y;
    auto hwnd = CreateWindowExW(player.hidden ? WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW : WS_EX_TOPMOST,
        wc.lpszClassName,L"Waveledge",WS_POPUP,initX,initY,
        MulDiv(player.playerWidth(),dpi,96),MulDiv(player.playerHeight(),dpi,96),nullptr,nullptr,instance,&player);
    winrt::check_pointer(hwnd);
    if (!player.hidden) {
        DWM_WINDOW_CORNER_PREFERENCE pref=DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd,DWMWA_WINDOW_CORNER_PREFERENCE,&pref,sizeof(pref));
    }
    struct Window { HWND h; ~Window(){ if (IsWindow(h)) DestroyWindow(h); } } guard{hwnd};
    player.start();
    if (!player.hidden) ShowWindow(hwnd,SW_SHOWNOACTIVATE);
    MSG msg{};
    while (true) {
        HANDLE restore=primary.handle();
        DWORD n=restore?1:0;
        // Timer messages have low priority. Recheck the absolute deadline
        // between messages and sample current time once after a late wake.
        if (Clock::now()>=player.nextCue) player.syncLyrics();
        DWORD wait=INFINITE;
        if (player.nextCue!=Time::max()) {
            auto remaining=std::chrono::ceil<std::chrono::milliseconds>(player.nextCue-Clock::now());
            wait=DWORD(std::max<int64_t>(0,remaining.count()));
        }
        auto result=MsgWaitForMultipleObjectsEx(n,&restore,wait,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if (result==WAIT_FAILED) return 1;
        if (n && result==WAIT_OBJECT_0 && IsWindow(hwnd)) player.transition(Intent::show);
        if (!PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) continue;
        if (msg.message==WM_QUIT) break;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (player.hidden) {
        auto& s = player.state;
        char line[256]{};
        int n = sprintf_s(line,"frames=%u ink=%d title=%d artist=%d artwork=%d timeline=%d status=%d audio=%d seek=%d shuffle=%d\n",
            player.frames,player.ink,!s.title.empty(),!s.artist.empty(),bool(s.cover),
            s.clock.available(),int(s.status),bool(s.audio),enabled(s,seek),enabled(s,shuffle));
        DWORD written{};
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE),line,n,&written,nullptr);
        if (!player.ink || s.status == Status::unavailable || !player.frames) return 3;
    }
    return int(msg.wParam);
}
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR args,int) {
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        winrt::init_apartment(winrt::apartment_type::single_threaded);
        struct Apartment { ~Apartment(){ winrt::uninit_apartment(); } } apartment;
        return wave::run(instance,args);
    } catch (...) { return 1; }
}
