// Exercise the private Win32 message handler in a separate console target.
// No production entry point, live worker, tray, settings file or ShowWindow call.
#include "../src/main.cpp"
#include "../src/events.h"
#include <cassert>
#include <fstream>
using namespace wave;
using namespace std::chrono_literals;

template<class Condition> void pump(Condition done) {
    auto until=Clock::now()+5s;
    while (!done()) {
        assert(Clock::now()<until);
        MSG msg{};
        if (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            assert(msg.message!=WM_QUIT);
            DispatchMessageW(&msg);
        } else MsgWaitForMultipleObjectsEx(0,nullptr,30,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
    }
}

void tucked() {
    namespace fs=std::filesystem;
    auto dir=fs::current_path()/(L"desktop-test-"+std::to_wstring(GetCurrentProcessId()));
    assert(fs::create_directory(dir));
    std::ofstream(dir/"Dawn.lrc")<<"[00:00]By the shore\n[00:02]<00:02>Blue <00:09>windows\n[00:15]Moonrise\n";
    Player player;
    player.hidden=true;
    player.life.phase=Phase::tucked;
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=route;
    wc.lpszClassName=L"WaveledgeHiddenFixture";
    assert(RegisterClassW(&wc));
    auto h=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,wc.lpszClassName,L"",WS_POPUP,
        0,0,width,height,nullptr,nullptr,wc.hInstance,&player);
    assert(h && !IsWindowVisible(h));
    // Exercise the native ownership and band policy without showing or
    // activating any window. The hidden test owner represents the player.
    HWND dialog=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,
                               0,0,12,12,nullptr,nullptr,wc.hInstance,nullptr);
    assert(dialog);
    SetWindowPos(h,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
    for (int i=0;i<3;++i) {
        SettingsWindow::stack(dialog,h,true);
        assert(GetWindow(dialog,GW_OWNER)==h && (GetWindowLongPtrW(dialog,GWL_EXSTYLE)&WS_EX_TOPMOST));
        SettingsWindow::stack(dialog,h,false);
        assert(!GetWindow(dialog,GW_OWNER) && !(GetWindowLongPtrW(dialog,GWL_EXSTYLE)&WS_EX_TOPMOST));
        assert((GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TOPMOST) && !IsWindowVisible(dialog));
    }
    assert(DestroyWindow(dialog));
    auto& prefs=player.config.values;
    // Same entry points as the player, Settings and tray. No visible UI or provider.
    player.hoverMode(immersiveToggleChildId);
    assert(player.tipPending && !player.tipVisible);
    player.message(WM_MOUSELEAVE,0,0);
    assert(!player.tipPending && !player.tipVisible);
    player.hoverMode(closeChildId);
    assert(!player.tipPending);
    player.hoverMode(floatingToggleChildId);
    player.preference(Menu::overlay);
    assert(!player.tipPending && prefs.look.floating);
    player.applySettingsAction(SettingsAction::ToggleImmersive);
    player.preference(Menu::overlay);
    assert(prefs.lyrics.enabled && prefs.look.immersive && !prefs.look.floating);
    player.applySettingsAction(SettingsAction::ToggleLyricsEnabled);
    assert(!prefs.lyrics.enabled && !needsLyrics(prefs,true));
    player.preference(Menu::immersiveToggle);
    assert(!prefs.lyrics.enabled && !prefs.lyrics.online);
    player.applySettingsAction(SettingsAction::SetPlayerOpacity,0);
    assert(prefs.look.playerOpacity==20);
    prefs={};
    puts("PASS Stage15 mode routes, master off, tooltip delay/cancellation and opacity");
    // Persistence through the production handler, into a temporary file. The window stays hidden
    // and floating lyrics stay off; actions that open a dialog or show a window are not run here.
    {
        using A=SettingsAction;
        auto file=dir/L"settings.ini";
        auto priorPath=player.path;
        player.path=file;
        player.config.status=Load::missing;
        player.hidden=false;
        prefs.look.floating=0; prefs.look.immersive=0; prefs.lyrics={};
        int saved=0;
        auto apply=[&](A act,int val=0) {
            auto before=prefs;
            player.applySettingsAction(act,val);
            assert(!(prefs==before));
            auto disk=loadSettings(file);
            assert(disk.status==Load::valid && disk.values==prefs);
            assert(!player.overlay.handle() && !IsWindowVisible(h));
            ++saved;
        };
        apply(A::ToggleCloseToTray);
        apply(A::PresetLight); apply(A::PresetOled); apply(A::PresetAdaptive); apply(A::PresetDark);
        prefs.look.accent=0x3366cc;
        apply(A::ClearAccent);
        apply(A::SetPlayerOpacity,64);
        apply(A::BgSolid); apply(A::BgAmbientFlow); apply(A::BgStaticGradient);
        apply(A::SetBgIntensity,71); apply(A::SetBgMotion,33);
        apply(A::ToggleLyricGlow); apply(A::SetGlowIntensity,19);
        apply(A::ToggleOverlayTop); apply(A::ToggleOverlayPass);
        apply(A::SetOverlayBackdrop,42);
        apply(A::OverlayNarrower); apply(A::OverlayWider); apply(A::OverlayShorter); apply(A::OverlayTaller);
        apply(A::FontGeorgia); apply(A::FontCalibri); apply(A::FontSegoe);
        apply(A::SetFontSize,24);
        apply(A::ToggleFitToWindow); apply(A::ToggleFitToWindow);
        apply(A::SpacingTighter); apply(A::SpacingLooser);
        apply(A::AlignLeft); apply(A::AlignRight); apply(A::AlignCenter);
        apply(A::ToggleContextLines);
        apply(A::MotionOff); apply(A::MotionSubtle); apply(A::MotionExpressive); apply(A::MotionStandard);
        apply(A::ToggleReduceMotion);
        prefs.lyrics.directory=dir;
        apply(A::ClearLyricsFolder);
        printf("PASS settings persistence: %d changes through the production handler, each reloaded from disk\n",saved);
        player.hidden=true;
        player.path=priorPath;
        prefs={};
        assert(fs::remove(file));
        for (auto const& entry:fs::directory_iterator(dir))
            if (entry.path().filename()!=L"Dawn.lrc") fs::remove(entry.path());
    }
    prefs.lyrics={true,false,dir};
    prefs.look.floating=1;
    player.overlay.configure(h,prefs,true);
    auto overlay=player.overlay.handle();
    auto& state=player.state;
    state.session=state.track=1;
    state.title=L"Dawn"; state.artist=L"Estuary";
    auto sample=[&](double position,Status status,int stamp) {
        auto now=Clock::now();
        state.status=status;
        state.clock.update(Sample{position,120,stamp,now},status,1,now);
        player.refresh();
    };
    auto& p=player.visuals.lines.current;
    sample(1.8,Status::paused,1);
    pump([&]{return p.current==L"By the shore";});
    assert(!player.ticking && player.nextCue==Time::max());
    sample(1.8,Status::playing,2);
    assert(player.nextCue!=Time::max());
    pump([&]{return p.current==L"Blue windows";});
    assert(p.length && player.ticking);
    pump([&]{return !player.ticking;});
    assert(player.nextCue!=Time::max() && !player.frames);
    assert(!IsWindowVisible(h) && !IsWindowVisible(overlay));
    prefs.look.reduced=1;
    sample(16,Status::paused,3);
    assert(p.current==L"Moonrise" && !player.ticking && player.nextCue==Time::max());
    prefs.look.floating=0;
    player.overlay.configure(h,prefs,true);
    player.syncLyrics();
    assert(!IsWindow(overlay) && p.current.empty() && !player.ticking);
    player.life.phase=Phase::visible;
    player.refresh();
    assert(player.frames==1 && player.ink && p.current==L"Moonrise");
    prefs.lyrics.enabled=false;
    player.refresh();
    assert(!player.ticking && p.current.empty() && player.nextCue==Time::max());

    // Compact/expanded toggle preserves lyrics offset and active floating overlay.
    prefs.lyrics.enabled=true;
    prefs.look.floating=1;
    prefs.look.inlineLyrics=1;
    player.overlay.configure(h,prefs,true);
    sample(2.2,Status::paused,4);
    pump([&]{return p.current==L"Blue windows";});
    player.preference(Menu::earlier);
    assert(player.lyricsUI && player.lyricsUI->panel.offset==100);
    // Synced timestamps obey manual offset: [00:02] - 100 ms == 1900 ms; [00:15] - 100 ms == 14900 ms.
    assert(p.currentMs && *p.currentMs==1900 && p.nextMs && *p.nextMs==14900);
    assert(p.session==state.session && p.track==state.track);
    player.toggleInlineLyrics();
    assert(!prefs.look.inlineLyrics && prefs.lyrics.enabled && prefs.look.floating);
    assert(player.overlay.handle() && player.lyricsUI->panel.offset==100);
    player.toggleInlineLyrics();
    assert(prefs.look.inlineLyrics && player.lyricsUI->panel.offset==100);

    // Click-to-seek pipeline validation: enabled seek vs disabled seek vs stale track rejection.
    state.caps={true,true,true,true,true,true,true};
    state.start=0; state.end=1200000000;
    state.clock.update(Sample{2.2,120,5,Clock::now()},Status::paused,1,Clock::now());
    player.life.phase=Phase::visible;
    player.refresh();
    auto hit=player.renderer.lyricHits();
    assert(!hit.empty());
    auto popCmd=[&]() {
        std::lock_guard guard(player.inbox->lock);
        return player.inbox->commands.pop();
    };
    bool foundNext=false;
    for (auto const& lh : hit) {
        if (lh.kind==2) {
            foundNext=true;
            assert(lh.playbackMs==14900 && lh.session==state.session && lh.track==state.track);
            auto built=Player::buildLyricSeekCommand(state,lh,1);
            assert(built && built->action==seek && std::abs(built->fraction - (14.9/120.0)) < 1e-6);
            assert(player.inbox->submit(*built));
            player.ui.submitted(*built);
            auto cmd=popCmd();
            assert(cmd && cmd->ticket==1 && player.ui.active(state,seek));
            Request sentReq{};
            int polls{};
            assert(dispatch(state,*cmd,[&](Request req){ sentReq=req; return true; },[&] {
                if (++polls==1) {
                    auto t=Clock::now();
                    state.clock.update(Sample{14.9,120,99,t},Status::paused,1,t);
                }
                return polls<=2;
            }));
            assert(sentReq.ticks==149000000);
            complete(state,*cmd,true);
            assert(!player.ui.active(state,seek));

            // Disabled seek rejects cleanly.
            state.caps.seek=false;
            assert(!Player::buildLyricSeekCommand(state,lh,2));
            // Stale track hit rejected cleanly even if seek is re-enabled.
            state.caps.seek=true;
            state.changeTrack();
            assert(!Player::buildLyricSeekCommand(state,lh,3));
        }
    }
    assert(foundNext);
    player.life.phase=Phase::tucked;

    // Stage 11 #1: Floating lyrics seek succeeds while main player is tucked (hidden)
    // WITHOUT activating or redrawing the tucked main player window.
    {
        auto framesBefore=player.frames;
        prefs.lyrics={true,false,dir};
        prefs.look.floating=1;
        prefs.look.reduced=0;
        prefs.look.pass=0;
        prefs.look.backdrop=88;
        state.session=1; state.track=1;
        state.title=L"Dawn"; state.artist=L"Estuary";
        state.caps={true,true,true,true,true,true,true};
        state.clock.update(Sample{2.2,120,7,Clock::now()},Status::paused,1,Clock::now());
        player.overlay.configure(h,prefs,true);
        player.syncLyrics();
        pump([&]{return p.current==L"Blue windows";});
        assert(p.nextMs && *p.nextMs==14900);
        auto seekIntent=Player::buildLyricSeekCommand(state,LyricHit{{},*p.nextMs,state.session,state.track,2},1);
        assert(seekIntent.has_value());
        assert(!Player::canSubmitCommand(false,Phase::tucked,false,state,*seekIntent));
        assert(Player::canSubmitCommand(false,Phase::tucked,true,state,*seekIntent));
        assert(!Player::canSubmitCommand(false,Phase::exiting,true,state,*seekIntent));

        player.hidden=false;
        player.submitLyricSeek(LyricHit{{},*p.nextMs,state.session,state.track,2},true);
        auto cmd=popCmd();
        assert(cmd && cmd->action==seek && std::abs(cmd->fraction - (14.9/120.0)) < 1e-6);
        assert(player.frames==framesBefore && !IsWindowVisible(h));
        complete(state,*cmd,true);
        player.hidden=true;
    }

    // Stage 11 #2: Ambient animation timer runs ONLY when enabled+visible/translucent overlay, stops on hidden/solid/reduced.
    {
        prefs.look.bgStyle=2; prefs.look.bgIntensity=55; prefs.look.bgMotion=50;
        prefs.look.motion=2; prefs.look.reduced=0; prefs.look.backdrop=88; prefs.look.floating=1;
        player.life.phase=Phase::tucked;
        player.refresh(true);
        assert(player.ticking); // Overlay with backdrop=88 is active and ambient-eligible!
        prefs.look.backdrop=0; // Fully transparent passive overlay skips ambient rendering -> timer stops!
        player.refresh(true);
        assert(!player.ticking);
        prefs.look.backdrop=88;
        player.life.phase=Phase::visible;
        player.refresh(true);
        assert(player.ticking);
        prefs.look.reduced=1;
        player.refresh(true);
        assert(!player.ticking);
        prefs.look.reduced=0; prefs.look.bgStyle=1;
        player.refresh(true);
        assert(!player.ticking);
        prefs.look.floating=0;
        player.overlay.configure(h,prefs,true);
        player.life.phase=Phase::tucked;
        prefs.look.floating=1;
        player.overlay.configure(h,prefs,true);
    }

    // Stage 11 #3: Reset to Defaults preserves privacy-safe defaults & recoverable placement.
    {
        Settings def=Player::defaultRecoverableSettings();
        assert(!def.lyrics.online && def.lyrics.directory.empty());
        assert(def.look.playerOpacity==100 && def.look.bgStyle==1 && def.look.lyricGlow==1);
        assert(def.look.w==680 && def.look.h==186 && def.look.immersive==0);
        assert(def.look.immersiveW==540 && def.look.immersiveH==390);
    }

    // Stage 12 #1: Classic <-> Immersive mode geometry preservation, multi-DPI resizing & restoration.
    {
        Settings gs;
        gs.look.inlineLyrics=1;
        RECT classicRect{120, 90, 120 + 372, 90 + 260};
        RECT primWork{0, 0, 1920, 1080};
        POINT pImm = Player::transitionWindowGeometry(gs, classicRect, primWork, 96, true);
        assert(gs.x==120 && gs.y==90);
        assert(pImm.x==gs.look.immersiveX && pImm.y==gs.look.immersiveY);
        assert(pImm.x>=0 && pImm.y>=0);

        // Move & resize Immersive onto a 144 DPI secondary monitor left of primary.
        RECT secWork{-1920, 0, 0, 1080};
        RECT resizedImm{-1280, 140, -1280 + MulDiv(820, 144, 96), 140 + MulDiv(610, 144, 96)};
        POINT pCls = Player::transitionWindowGeometry(gs, resizedImm, primWork, 144, false);
        assert(gs.look.immersiveX==-1280 && gs.look.immersiveY==140);
        assert(gs.look.immersiveW==820 && gs.look.immersiveH==610);
        assert(pCls.x==120 && pCls.y==90);

        // Re-entering Immersive preserves saved secondary placement & 820x610 size!
        POINT pImm2 = Player::transitionWindowGeometry(gs, classicRect, secWork, 144, true);
        assert(pImm2.x==-1280 && pImm2.y==140);
    }

    // Stage 12 #2: Immersive always keeps live lyrics active even when inlineLyrics == 0 and floating == 0,
    // without mutating user's inlineLyrics preference, and preserves independent floating overlay!
    {
        prefs.lyrics={true,false,dir};
        prefs.look.floating=0;
        prefs.look.inlineLyrics=0;
        prefs.look.immersive=1;
        player.overlay.configure(h,prefs,true);
        player.life.phase=Phase::visible;
        state.session=1; state.track=1;
        state.title=L"Dawn"; state.artist=L"Estuary";
        state.clock.update(Sample{2.2,120,8,Clock::now()},Status::paused,1,Clock::now());
        player.refresh(true);
        pump([&]{return p.current==L"Blue windows";});
        assert(prefs.look.inlineLyrics==0);
        assert(!player.visuals.lines.current.current.empty());
        assert(player.playerWidth()==prefs.look.immersiveW && player.playerHeight()==prefs.look.immersiveH);

        assert(p.verses && p.verses->size()==3 && p.activeRow==1);
        auto doc=p.verses;
        player.switchView();
        assert(player.fullView() && player.visuals.lines.current.verses==doc);
        assert(!player.renderer.lyricHits().empty());
        auto ticket=player.ticket;
        auto rail=player.renderer.scrollbar();
        assert(!player.beginRail(rail.x-20,rail.thumb));
        assert(player.beginRail(rail.x,rail.thumb+rail.length*.3f));
        player.moveRail(rail.bottom+300);
        player.paint();
        assert(player.renderer.browsing() && player.renderer.scrollbar().fraction>.999f);
        assert(!player.ui.drag && player.ticket==ticket && player.railGrip);
        player.message(WM_CANCELMODE,0,0);
        assert(!player.railGrip && player.ticket==ticket && player.renderer.browsing());
        player.key(VK_PRIOR);
        player.paint();
        assert(player.renderer.scrollbar().fraction<.001f);
        player.key(VK_NEXT);
        player.paint();
        assert(player.renderer.scrollbar().fraction>.999f);
        player.key(VK_END);
        player.paint();
        assert(!player.renderer.browsing() && player.ticket==ticket);
        player.browse(120);
        player.paint();
        assert(player.renderer.browsing() && player.ticket==ticket);
        player.followLine();
        player.paint();
        assert(!player.renderer.browsing() && player.ticket==ticket);
        for (auto const& rowHit:player.renderer.lyricHits()) {
            auto cmd=Player::buildLyricSeekCommand(state,rowHit,1);
            assert(cmd && std::abs(cmd->fraction-double(rowHit.playbackMs)/120000.)<.000001);
        }
        player.switchView();
        assert(!player.fullView() && p.verses==doc);
        auto old=prefs;
        int dpi=int(GetDpiForWindow(h));
        SetWindowPos(h,nullptr,20,25,MulDiv(player.playerWidth(),dpi,96),MulDiv(player.playerHeight(),dpi,96),
                     SWP_NOZORDER|SWP_NOACTIVATE);
        RECT before{},big{},after{};
        GetWindowRect(h,&before);
        player.setFullscreen(true);
        MONITORINFO monitor{sizeof(monitor)};
        assert(GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&monitor));
        assert(GetWindowRect(h,&big) && EqualRect(&big,&monitor.rcMonitor) && player.fullscreen);
        player.setFullscreen(false);
        assert(GetWindowRect(h,&after) && EqualRect(&after,&before) && !player.fullscreen);
        assert(old==prefs && !IsWindowVisible(h));
        puts("PASS hidden Settings ownership, fullscreen restoration and full-lyrics interaction");

        // Toggle floating on independently inside Immersive & return to Classic cleanly.
        prefs.look.floating=1;
        player.overlay.configure(h,prefs,true);
        assert(player.overlay.handle()!=nullptr);
        prefs.look.immersive=0;
        assert(player.playerWidth()==width && player.playerHeight()==height);
        player.life.phase=Phase::tucked;
    }

    // Plain lyrics must never expose seek targets.
    std::ofstream(dir/"PlainSong.txt")<<"Line one\nLine two\nLine three\n";
    state.session=2; state.track=9; state.title=L"PlainSong"; state.artist=L"Estuary";
    state.clock.update(Sample{1.0,120,6,Clock::now()},Status::paused,1,Clock::now());
    player.refresh();
    pump([&]{return p.current==L"Line two";});
    assert(!p.previousMs && !p.currentMs && !p.nextMs);

    // Multi-artist metadata preservation end-to-end through Properties/acceptProperties.
    Properties prior{};
    Properties mp{1,L"Ensemble Work",L"Artist One, Artist Two & Artist Three",L"Studio Album",1,L"Various Artists",L"Live Take"};
    State s2;
    acceptProperties(s2,prior,mp);
    assert(s2.artist==L"Artist One, Artist Two & Artist Three");
    assert(s2.albumArtist==L"Various Artists" && s2.subtitle==L"Live Take");
    // Secondary update preserves previous metadata fields cleanly.
    acceptProperties(s2,prior,Properties{2,L"Ensemble Work",L"",L"",0});
    assert(s2.artist==L"Artist One, Artist Two & Artist Three");
    assert(s2.albumArtist==L"Various Artists" && s2.subtitle==L"Live Take");

    assert(DestroyWindow(h) && player.stopping && !player.worker.joinable());
    assert(fs::remove(dir/"PlainSong.txt") && fs::remove(dir/"Dawn.lrc") && fs::remove(dir));
}
int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    tucked();
    winrt::uninit_apartment();
    puts("PASS hidden player, independent timed overlay, reduced motion, restore and shutdown");
}
