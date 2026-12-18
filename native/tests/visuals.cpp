#include "overlay.h"
#include "settings_window.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <psapi.h>
#include <thread>
using namespace wave;
using namespace std::chrono_literals;
using theme::Color;
using Clock=std::chrono::steady_clock;
namespace fs=std::filesystem;
void capturePanel(Renderer const&,wchar_t const*);

void saveBitmap(IWICBitmap* bmp, wchar_t const* path) {
    assert(bmp);
    auto f=winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    winrt::com_ptr<IWICStream> stream;
    winrt::check_hresult(f->CreateStream(stream.put()));
    winrt::check_hresult(stream->InitializeFromFilename(path,GENERIC_WRITE));
    winrt::com_ptr<IWICBitmapEncoder> enc;
    winrt::check_hresult(f->CreateEncoder(GUID_ContainerFormatPng,nullptr,enc.put()));
    winrt::check_hresult(enc->Initialize(stream.get(),WICBitmapEncoderNoCache));
    winrt::com_ptr<IWICBitmapFrameEncode> frame;
    winrt::check_hresult(enc->CreateNewFrame(frame.put(),nullptr));
    winrt::check_hresult(frame->Initialize(nullptr));
    UINT w{},h{};
    winrt::check_hresult(bmp->GetSize(&w,&h));
    winrt::check_hresult(frame->SetSize(w,h));
    auto fmt=GUID_WICPixelFormat32bppBGRA;
    winrt::check_hresult(frame->SetPixelFormat(&fmt));
    winrt::com_ptr<IWICBitmapSource> src;
    winrt::check_hresult(WICConvertBitmapSource(fmt,bmp,src.put()));
    winrt::check_hresult(frame->WriteSource(src.get(),nullptr));
    winrt::check_hresult(frame->Commit());
    winrt::check_hresult(enc->Commit());
}

std::shared_ptr<Cover> landscape(bool blue=false) {
    auto art=std::make_shared<Cover>();
    auto& v=art->bgra;
    // Original synthetic dusk sky, sun, layered mountain silhouettes and lake.
    for (int j=0;j<192;++j) for (int i=0;i<192;++i) {
        float x=i/192.f,y=j/192.f;
        auto pick=[&](unsigned a,unsigned b){return Color::from_rgb24(blue?b:a);};
        Color c=mix(pick(0x332150,0x14265b),pick(0xf45972,0x0ac6ca),std::min(y*2,1.f));
        float noise=float((i*8137u+j*11387u+i*j*283u)%107)/107;
        if (y>.28f) c=mix(c,pick(0xffba68,0xbcfff1),std::min((y-.28f)*3,1.f));
        if (y<.31f && noise<.012f) c=mix(c,Color::rgb(255,255,255),.5f);
        if (std::hypot(x-.59f,y-.395f)<.178f) c=pick(0xffe9ae,0xd9fef2);
        auto ridge=[&](float k){return .052f*std::sin(11*x+k)+.021f*std::sin(31*x+2*k)+.009f*std::cos(67*x+k)+noise*.01f;};
        if (y>.51f+ridge(1)) c=pick(0xc94c67,0x2691b7);
        if (y>.59f+ridge(6)-.09f*x) c=pick(0x853368,0x175184);
        if (y>.5f+ridge(3)+.29f*x) c=pick(0x462254,0x0a3560);
        if (y>.67f) {
            c=mix(pick(0xe06978,0x33bdce),pick(0x351e51,0x081866),(y-.67f)*2.9f);
            if (std::abs(x-.59f)<.16f*std::pow(std::sin(j*17.f),4.f) && noise<.82f)
                c=mix(c,pick(0xffce82,0xacefff),.7f);
        }
        if (y>.84f+ridge(4)-.19f*x || y>.65f+x*.63f+ridge(3)) c=pick(0x251333,0x0b1931);
        c=mix(c,noise>.5f?Color::rgb(255,220,170):Color::rgb(0,0,0),noise*.018f);
        v.insert(v.end(),{c.b,c.g,c.r,255});
    }
    return art;
}
State song() {
    State s;
    s.session=s.track=1;
    s.status=Status::playing;
    s.title=L"After the Tide"; s.artist=L"Violet Harbour";
    s.caps={true,true,true,true,true,true,true};
    s.audio={L"mock",.72f,false}; s.shuffle=true;
    s.clock.update(Sample{87,218,1,{}},s.status,1,{});
    s.end=2180000000;
    s.cover=landscape();
    return s;
}
LyricsPanel chorus() {
    return {L"LYRICS",L"We traced the shoreline in the dusk",
        L"All the windows catch the sun",L"And every wave remembers us",8,7};
}
void scenes() {
    State s=song();
    Visuals v;
    Renderer r;
    Appearance a;
    int i=0;
    for (auto name:{L"dark.png",L"light.png",L"oled.png",L"adaptive.png"}) {
        a.preset=i++;
        assert(v.update(a,s.cover,Time{}));
        assert(r.draw(nullptr,s,{},Time{}+1s,nullptr,&v));
        capturePanel(r,name);
    }
    auto p=chorus();
    v.lines.change(p,s,Time{},0);
    assert(r.draw(nullptr,s,{},Time{}+1s,&p,&v));
    capturePanel(r,L"inline.png");
    auto shot=[&](wchar_t const* name,Time time) {
        assert(r.drawFloating(680,186,96,v,time));
        capturePanel(r,name);
    };
    shot(L"floating.png",Time{}+1s);
    a.backdrop=0;
    v.update(a,s.cover,Time{}+1s);
    shot(L"transparent.png",Time{}+1s);
    std::vector<BYTE> pixels(680*186*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(pixels.size()),pixels.data())));
    size_t clear{},ink{};
    for (size_t j=3;j<pixels.size();j+=4) {
        clear+=pixels[j]==0;
        ink+=pixels[j]>220;
    }
    assert(clear>680*186/2 && ink>500);
    a.backdrop=100;
    v.update(a,s.cover,Time{}+1s);
    auto duration=v.controller.current().motion.lyric_scroll_ms;
    LyricsPanel after{L"LYRICS",p.current,p.next,L"Underneath a violet sky",4,5};
    v.lines.change(after,s,Time{}+2s,duration);
    for (int j=0;j<=8;++j) {
        auto file=L"frame-"+std::to_wstring(j)+L".png";
        shot(file.c_str(),Time{}+2s+std::chrono::milliseconds(duration*j/8));
    }
    v.lines.change({L"LYRICS",p.current,L"♪",p.next},s,Time{}+3s,0);
    shot(L"interval.png",Time{}+3s);
    v.lines.change({L"LYRICS",L"À l'horizon",L"星の向こうへ  ·  Lumière sur l’océan et les montagnes",L"مساء هادئ",0,2},s,Time{}+4s,0);
    shot(L"unicode.png",Time{}+4s);
}
void animations() {
    Tween<float> x;
    x.aim(10,{},200);
    assert(x.at(Time{}+100ms)==5);
    x.aim(-1,Time{}+100ms,200);
    assert(x.at(Time{}+100ms)==5 && x.at(Time{}+300ms)==-1 && !x.active(Time{}+300ms));
    Tween<Color> colors;
    colors.aim(Color::rgb(220,106,201),{},300);
    auto mid=colors.at(Time{}+150ms);
    colors.aim(Color::rgb(67,88,220),Time{}+150ms,100);
    assert(colors.at(Time{}+150ms)==mid);
    auto s=song();
    Visuals v;
    Appearance a;
    v.update(a,s.cover,{});
    assert(v.controller.extraction_count()==0);
    a.preset=3;
    v.update(a,s.cover,{});
    assert(v.controller.extraction_count()==1);
    for (int i=0;i<50;++i) assert(!v.update(a,landscape(),Time{}+1s));
    auto past=v.sample(Time{}+1s).accents.accent;
    v.update(a,landscape(true),Time{}+1s);
    assert(v.controller.extraction_count()==2 && v.transitioning(Time{}+1s));
    assert(v.sample(Time{}+1s).accents.accent==past);
    assert(v.sample(Time{}+2s).accents.accent!=past);
    auto cyan=landscape(true);
    a.accent=0xace2ff;
    v.update(a,cyan,Time{}+2s);
    assert(v.controller.extraction_count()==2 && themeConfig(a).custom_accent==Color::from_rgb24(0xace2ff));
    a.reduced=1;
    v.update(a,s.cover,Time{}+2s);
    assert(!v.transitioning(Time{}+2s) && !v.controller.current().motion.animations_enabled);
    a.reduced=0; a.motion=0; a.preset=0; a.bgStyle=0;
    v.update(a,s.cover,Time{}+3s);
    assert(!v.controller.current().motion.lyric_scroll_ms && !v.transitioning(Time{}+3s));
    assert(!v.update(a,landscape(true),Time{}+4s));
    auto p=chorus();
    v.lines.change(p,s,{},200);
    assert(!v.lines.reveal.active({}));
    p.current=p.next;
    v.lines.change(p,s,{},200);
    assert(v.lines.reveal.active(Time{}+50ms));
    p.current=L"♪";
    assert(v.lines.change(p,s,Time{}+60ms,200));
    assert(v.lines.current.current==L"♪" && v.lines.old.current==p.next);
    ++s.track;
    v.lines.change(chorus(),s,Time{}+70ms,200);
    assert(!v.lines.reveal.active(Time{}+70ms));
}
void windows() {
    Settings settings;
    auto& a=settings.look;
    a.left=-5000; a.topY=5000;
    auto r=overlayBounds(a,{-1920,0,0,1080},144);
    assert(r.left==-1920 && r.right-r.left==1020 && r.bottom==1080);
    r=overlayBounds(a,{0,0,800,600},192);
    assert(r.left==0 && r.right==800 && r.bottom==600);
    a.floating=1;
    a.left=-1800; a.topY=72;
    r=overlayBounds(a,{-1920,0,0,1080},120);
    assert(r.top==72 && r.left==-1800 && r.right-r.left==850);
    assert(!needsLyrics(settings,false));
    settings.lyrics.enabled=true;
    assert(needsLyrics(settings,false));
    a.inlineLyrics=0;
    assert(parse(serialize(settings)).values==settings);
    assert(!inlinePanel(settings));
    Visuals v;
    auto state=song();
    v.lines.change(chorus(),state,{},0);
    Overlay o;
    DWORD handles{},gdi{},user{};
    auto process=GetCurrentProcess();
    for (int i=0;i<51;++i) {
        a.floating=1; a.pass=1;
        o.configure(nullptr,settings,true);
        auto h=o.handle();
        auto flags=GetWindowLongPtrW(h,GWL_EXSTYLE);
        assert(flags&WS_EX_NOACTIVATE && flags&WS_EX_TRANSPARENT && flags&WS_EX_LAYERED);
        assert(SendMessageW(h,WM_MOUSEACTIVATE,0,0)==MA_NOACTIVATE);
        assert(SendMessageW(h,WM_NCHITTEST,0,0)==HTTRANSPARENT);
        v.update(a,state.cover,{});
        o.render(v,{});
        assert(!IsWindowVisible(h));
        a.pass=0; a.w=i%2?580:720;
        o.configure(nullptr,settings,true);
        assert(!(GetWindowLongPtrW(h,GWL_EXSTYLE)&WS_EX_TRANSPARENT));
        assert(SendMessageW(h,WM_NCHITTEST,0,0)==HTCLIENT);
        o.render(v,{});
        assert(!IsWindowVisible(h));
        a.floating=0;
        o.configure(nullptr,settings,true);
        assert(!IsWindow(h) && !o.handle() && !needsLyrics(settings,true));
        if (!i) {
            assert(GetProcessHandleCount(process,&handles));
            gdi=GetGuiResources(process,GR_GDIOBJECTS);
            user=GetGuiResources(process,GR_USEROBJECTS);
        }
    }
    DWORD end{};
    assert(GetProcessHandleCount(process,&end));
    assert(end<=handles+2 && GetGuiResources(process,GR_GDIOBJECTS)<=gdi && GetGuiResources(process,GR_USEROBJECTS)<=user);
    printf("50 hidden overlay lifetimes handles %lu -> %lu GDI %lu USER %lu\n",handles,end,gdi,user);
}
void measure() {
    Visuals v;
    Settings settings;
    settings.lyrics.enabled=true;
    settings.look.floating=1;
    settings.look.preset=3;
    auto s=song();
    Overlay o;
    o.configure(nullptr,settings,true);
    v.update(settings.look,s.cover,{});
    auto p=chorus();
    v.lines.change(p,s,{},0);
    v.lines.change({L"LYRICS",p.current,p.next,L"Underneath a violet sky",4,5},s,{},240);
    for (int j=0;j<18;++j) o.render(v,Time{}+j*14ms);
    auto start=Clock::now();
    for (int i=0;i<180;++i) o.render(v,Time{}+(i%18)*14ms);
    auto ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    PROCESS_MEMORY_COUNTERS_EX mem{};
    assert(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem)));
    RECT r{};
    GetWindowRect(o.handle(),&r);
    printf("180 hidden frames %ldx%ld dpi=%u avg=%.3f ms private=%zu ws=%zu bytes\n",
        r.right-r.left,r.bottom-r.top,GetDpiForWindow(o.handle()),ms/180,mem.PrivateUsage,mem.WorkingSetSize);
}

void stage09() {
    fs::path dir=L"regression/stage09";
    fs::create_directories(dir);
    auto shotPath=[&](wchar_t const* name) {
        return (dir/name).wstring();
    };

    State s=song();
    Visuals v;
    Renderer r;
    Appearance a;
    a.preset=0;
    v.update(a,s.cover,{});
    auto p=chorus();
    v.lines.change(p,s,{},0);

    // 1. Compact player (no embedded lyrics) & pixel size verification.
    assert(r.draw(nullptr,s,{},Time{}+1s,nullptr,&v,{false,0,-1,false}));
    assert(!r.artistWasTrimmed() && !r.titleWasTrimmed());
    UINT cw{},ch{};
    assert(SUCCEEDED(r.pixels()->GetSize(&cw,&ch)) && cw==UINT(width) && ch==UINT(height));
    capturePanel(r,shotPath(L"player_compact_dark.png").c_str());

    // 2. Expanded player with embedded lyrics.
    assert(r.draw(nullptr,s,{},Time{}+1s,&p,&v,{true,0,-1,false}));
    UINT ew{},eh{};
    assert(SUCCEEDED(r.pixels()->GetSize(&ew,&eh)) && ew==UINT(width) && eh==UINT(height+panelHeight));
    capturePanel(r,shotPath(L"player_expanded_dark.png").c_str());

    // 3. Built-in Light, OLED, and Adaptive artwork themes (compact + expanded).
    a.preset=1; v.update(a,s.cover,Time{}+2s);
    assert(r.draw(nullptr,s,{},Time{}+2s,&p,&v,{true,0,-1,false}));
    capturePanel(r,shotPath(L"player_light.png").c_str());

    a.preset=2; v.update(a,s.cover,Time{}+3s);
    assert(r.draw(nullptr,s,{},Time{}+3s,nullptr,&v,{false,0,-1,false}));
    capturePanel(r,shotPath(L"player_oled.png").c_str());

    a.preset=3; v.update(a,landscape(true),Time{}+4s);
    State adapt=s; adapt.cover=landscape(true);
    assert(r.draw(nullptr,adapt,{},Time{}+4s,&p,&v,{true,0,-1,false}));
    capturePanel(r,shotPath(L"player_adaptive.png").c_str());

    // 4. Long track & multiple artists metadata overflow detection.
    a.preset=0; v.update(a,s.cover,Time{}+5s);
    State multi=s;
    multi.title=L"Midnight Silhouettes Over Quiet Harbours (Extended Session)";
    multi.artist=L"Aria Solis, Henrik Lindqvist, Mei-Ling Chen & The Autumn Consort";
    multi.albumArtist=L"Aria Solis";
    multi.subtitle=L"Acoustic Ensemble Mix";
    assert(r.draw(nullptr,multi,{},Time{}+5s,nullptr,&v,{false,0,-1,false}));
    assert(r.artistWasTrimmed() && r.titleWasTrimmed());
    capturePanel(r,shotPath(L"player_long_metadata.png").c_str());

    // 5. Overlay editing mode vs passive locked presentation + click-through override.
    Settings st;
    st.lyrics={true,false,L"C:\\Users\\Waveledge\\Lyrics"};
    st.look.floating=1;
    st.look.pass=1;
    st.look.locked=1;
    st.look.backdrop=0;
    st.look.left=-9000; st.look.topY=9000;

    Overlay ov;
    ov.configure(nullptr,st,true);
    assert(SendMessageW(ov.handle(),WM_NCHITTEST,0,0)==HTTRANSPARENT);
    ov.setEditing(true);
    assert(ov.isEditing() && !(GetWindowLongPtrW(ov.handle(),GWL_EXSTYLE)&WS_EX_TRANSPARENT));
    assert(SendMessageW(ov.handle(),WM_NCHITTEST,0,0)==HTCLIENT);

    v.update(st.look,s.cover,Time{}+5s);
    assert(r.drawFloating(680,186,96,v,Time{}+5s,OverlayRenderState{true,false,true,false,0,-1,false}));
    std::vector<BYTE> edPx(680*186*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(edPx.size()),edPx.data())));
    size_t edOpaque{};
    for (size_t k=3;k<edPx.size();k+=4) edOpaque+=edPx[k]>120;
    assert(edOpaque>50000);
    capturePanel(r,shotPath(L"overlay_editing.png").c_str());

    ov.setEditing(false);
    assert(SendMessageW(ov.handle(),WM_NCHITTEST,0,0)==HTTRANSPARENT);
    assert(changeAppearance(nullptr,st,Menu::restore));
    assert(!st.look.pass && !st.look.locked && st.look.top && st.look.floating && st.look.backdrop>=88);
    assert(changeAppearance(nullptr,st,Menu::toggleLock) && st.look.locked==1);
    st.look.backdrop=88;
    v.update(st.look,s.cover,Time{}+5s);
    assert(r.drawFloating(680,186,96,v,Time{}+5s,OverlayRenderState{false,true,false,false,0,-1,true}));
    capturePanel(r,shotPath(L"overlay_locked.png").c_str());

    // 6. Dedicated Settings Window sections, disabled controls, & keyboard navigation.
    Settings disabledLyrics=st;
    disabledLyrics.lyrics.enabled=false;
    disabledLyrics.look.floating=0;
    auto lRows=SettingsWindow::layoutCategory(SettingsCategory::Lyrics,disabledLyrics,0,false);
    assert(lRows[0].enabled && !lRows[1].enabled && lRows[2].enabled && !lRows[2].checked && !lRows[4].enabled);
    auto fRows=SettingsWindow::layoutCategory(SettingsCategory::Floating,disabledLyrics,0,false);
    assert(fRows[0].enabled && fRows[1].enabled && !fRows[1].options[0].enabled && fRows[1].options[1].enabled && !fRows[2].enabled);

    SettingsWindow sw;
    std::vector<std::pair<SettingsAction,int>> actions;
    auto pushAct=[&](SettingsAction act,int val){ actions.emplace_back(act,val); };
    sw.setCategory(SettingsCategory::General);
    assert(sw.handleKey(VK_DOWN,false,st,0,false,pushAct) && sw.category()==SettingsCategory::Appearance);
    assert(sw.handleKey(VK_TAB,false,st,0,false,pushAct) && sw.focusZone()==SettingsWindow::FocusZone::Row && sw.focusRow()==0);
    assert(sw.handleKey(VK_RIGHT,false,st,0,false,pushAct) && !actions.empty() && actions.back().first==SettingsAction::PresetLight);
    assert(sw.handleKey(VK_TAB,true,st,0,false,pushAct) && sw.focusZone()==SettingsWindow::FocusZone::Sidebar);
    assert(sw.handleKey(VK_TAB,true,st,0,false,pushAct) && sw.focusZone()==SettingsWindow::FocusZone::Close);
    assert(sw.handleKey(VK_TAB,false,st,0,false,pushAct) && sw.focusZone()==SettingsWindow::FocusZone::Sidebar);

    // Capture all Settings Window sections across themes.
    st.look.preset=0; v.update(st.look,s.cover,Time{}+5s);
    for (auto const& [cat,file] : {
        std::pair{SettingsCategory::General,L"settings_general.png"},
        std::pair{SettingsCategory::Appearance,L"settings_appearance.png"},
        std::pair{SettingsCategory::Lyrics,L"settings_lyrics.png"},
        std::pair{SettingsCategory::Floating,L"settings_floating.png"}
    }) {
        winrt::com_ptr<IWICBitmap> bmp;
        assert(SettingsWindow::drawOffscreen(bmp.put(),96,cat,st,v,-100,cat==SettingsCategory::Floating,
               SettingsWindow::FocusZone::Row,0,0));
        saveBitmap(bmp.get(),shotPath(file).c_str());
    }
    st.look.preset=1; v.update(st.look,s.cover,Time{}+5s);
    {
        winrt::com_ptr<IWICBitmap> bmp;
        assert(SettingsWindow::drawOffscreen(bmp.put(),96,SettingsCategory::Typography,st,v,0,false,
               SettingsWindow::FocusZone::Row,1,0));
        saveBitmap(bmp.get(),shotPath(L"settings_typography_light.png").c_str());
    }
    st.look.preset=2; v.update(st.look,s.cover,Time{}+5s);
    {
        winrt::com_ptr<IWICBitmap> bmp;
        assert(SettingsWindow::drawOffscreen(bmp.put(),96,SettingsCategory::Animations,st,v,0,false,
               SettingsWindow::FocusZone::Row,0,2));
        saveBitmap(bmp.get(),shotPath(L"settings_animations_oled.png").c_str());

        // High-DPI (144 DPI = 150%) render scale verification.
        winrt::com_ptr<IWICBitmap> hidpi;
        assert(SettingsWindow::drawOffscreen(hidpi.put(),144,SettingsCategory::General,st,v,0,false));
        UINT hw{},hh{};
        assert(SUCCEEDED(hidpi->GetSize(&hw,&hh)) && hw==UINT(SettingsWindow::windowWidth*144/96) &&
               hh==UINT(SettingsWindow::windowHeight*144/96));
    }
}

void stage10() {
    fs::path dir=L"regression/stage10";
    fs::create_directories(dir);
    auto shotPath=[&](wchar_t const* name) {
        return (dir/name).wstring();
    };

    State s=song();
    Visuals v;
    Renderer r;
    Appearance a;
    v.update(a,s.cover,{});

    // 1. Removed visual elements: zero yellow pending dots & zero clickable artist popup badge,
    //    while preserving Pending tracking and full multi-artist string rendering.
    State multi=s;
    multi.artist=L"Aria Solis, Henrik Lindqvist, Mei-Ling Chen & The Autumn Consort";
    Pending ui;
    auto playCmd=intent(multi,play,1);
    ui.submitted(playCmd);
    assert(ui.active(multi,play));
    assert(r.draw(nullptr,multi,ui,Time{}+1s,nullptr,&v,{false,0,-1,false}));
    assert(r.artistWasTrimmed());
    // Sample former yellow pending dot site above Play button (194, 76..110 -> (204, 83)) - no yellow ink!
    WICRect dotZone{200,80,10,8};
    std::vector<BYTE> dotPx(10*8*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(&dotZone,10*4,UINT(dotPx.size()),dotPx.data())));
    for (size_t i=0;i<dotPx.size();i+=4) {
        BYTE b=dotPx[i], g=dotPx[i+1], red=dotPx[i+2];
        assert(!(red>180 && g>150 && b<120)); // No yellow pending badge!
    }
    capturePanel(r,shotPath(L"player_clean_pending_free.png").c_str());

    // 2. Click-to-seek hitboxes & subtle hover feedback vs plain/disabled safety.
    LyricsPanel synced=chorus();
    synced.session=s.session; synced.track=s.track;
    synced.previousMs=2000; synced.currentMs=8000; synced.nextMs=14500;
    v.lines.change(synced,s,Time{}+1s,0);
    assert(r.draw(nullptr,s,{},Time{}+1s,&synced,&v,{true,0,2,true}));
    assert(r.lyricHits().size()==3);
    assert(r.lyricHits()[0].kind==1 && r.lyricHits()[0].playbackMs==8000);
    assert(r.lyricHits()[1].kind==0 && r.lyricHits()[1].playbackMs==2000);
    assert(r.lyricHits()[2].kind==2 && r.lyricHits()[2].playbackMs==14500);
    // Hitting the drawn next-line center resolves exact line seek target.
    auto& nextRect=r.lyricHits()[2].rect;
    auto hit=r.hitTestLyric(0.5f*(nextRect.left+nextRect.right),0.5f*(nextRect.top+nextRect.bottom));
    assert(hit && hit->playbackMs==14500 && hit->kind==2);
    capturePanel(r,shotPath(L"player_lyric_hover_seek.png").c_str());

    // Plain lyrics / unavailable seek produce zero hitboxes.
    LyricsPanel plain{L"PLAIN",L"Line 1",L"Line 2",L"Line 3",0,0};
    assert(r.draw(nullptr,s,{},Time{}+1s,&plain,&v,{true,0,1,true}));
    assert(r.lyricHits().empty());
    assert(r.draw(nullptr,s,{},Time{}+1s,&synced,&v,{true,0,-1,false}));
    assert(r.lyricHits().empty());

    // 3. Adaptive font size ceiling, neighbor hiding at large size, Fit to Window, Unicode, Resize, DPI.
    Appearance tinyBox=a; tinyBox.w=280; tinyBox.h=96;
    Appearance stdBox=a;  stdBox.w=680;  stdBox.h=186;
    Appearance hugeBox=a; hugeBox.w=1400; hugeBox.h=520;
    int maxTiny=Renderer::adaptiveOverlayMaxDip(tinyBox);
    int maxStd=Renderer::adaptiveOverlayMaxDip(stdBox);
    int maxHuge=Renderer::adaptiveOverlayMaxDip(hugeBox);
    assert(maxTiny<maxStd && maxStd>52 && maxHuge>maxStd && maxHuge<=320);

    // Large requested font hides neighbors gracefully instead of clipping/shrinking down.
    a.floating=1; a.context=1; a.fitToWindow=0; a.lyricSize=82;
    v.update(a,s.cover,Time{}+2s);
    assert(r.drawFloating(680,186,96,v,Time{}+2s,OverlayRenderState{false,true,false,false,0,-1,false}));
    assert(!r.lastContextVisible() && r.lastCurrentFontSize()>52.f);
    capturePanel(r,shotPath(L"overlay_large_font.png").c_str());

    // Single short line reaches exact requested 82 DIP cleanly without neighbor crowding.
    LyricsPanel conciseCue{L"LYRICS",L"Prev",L"Hold fast",L"Next",0,0,0,false,s.session,s.track,1000,2000,3000};
    v.lines.change(conciseCue,s,Time{}+2s,0);
    assert(r.drawFloating(680,186,96,v,Time{}+2s,OverlayRenderState{false,true,false,false,0,-1,false}));
    assert(!r.lastContextVisible() && r.lastCurrentFontSize()>=81.5f);

    // Temporarily shrinking window fits cleanly while preserving user's requested lyricSize=82!
    v.lines.change(synced,s,Time{}+2s,0);
    assert(r.drawFloating(320,110,96,v,Time{}+2s,OverlayRenderState{false,true,false,false,0,-1,false}));
    assert(r.lastCurrentFontSize()<50.f && a.lyricSize==82);

    // Fit to Window: short phrase maximizes far above 52 DIP; long multilingual wraps without clipping.
    a.fitToWindow=1; a.lyricSize=82;
    v.update(a,s.cover,Time{}+3s);
    LyricsPanel shortCue{L"LYRICS",L"Prev",L"Rise",L"Next",0,0,0,false,s.session,s.track,1000,2000,3000};
    v.lines.change(shortCue,s,Time{}+3s,0);
    assert(r.drawFloating(820,240,96,v,Time{}+3s,OverlayRenderState{false,true,false,false,0,-1,false}));
    assert(!r.lastContextVisible() && r.lastCurrentFontSize()>110.f);
    capturePanel(r,shotPath(L"overlay_fit_short.png").c_str());

    LyricsPanel longUni{L"LYRICS",L"Before",
        L"Lumière sur l'océan · 星の向こうへ · Golden light across the harbour as every wave remembers",
        L"After",0,0,0,false,s.session,s.track,4000,5000,9000};
    v.lines.change(longUni,s,Time{}+4s,0);
    assert(r.drawFloating(680,186,96,v,Time{}+4s,OverlayRenderState{false,true,false,false,0,-1,false}));
    assert(!r.lastContextVisible() && r.lastCurrentFontSize()>=14.f && r.lastCurrentFontSize()<60.f);
    capturePanel(r,shotPath(L"overlay_fit_long_unicode.png").c_str());

    // 144 DPI (150%) Fit to Window rendering preserves physical scaling cleanly.
    assert(r.drawFloating(680*144/96,186*144/96,144,v,Time{}+4s,OverlayRenderState{false,true,false,false,0,-1,false}));
    UINT dpiW{},dpiH{};
    assert(SUCCEEDED(r.pixels()->GetSize(&dpiW,&dpiH)) && dpiW==1020 && dpiH==279);
    capturePanel(r,shotPath(L"overlay_fit_150dpi.png").c_str());

    // 4. Three-state Overlay interaction & click-through/edit/done transitions.
    a.fitToWindow=0; a.lyricSize=30; a.backdrop=88;
    v.update(a,s.cover,Time{}+5s);
    v.lines.change(synced,s,Time{}+5s,0);
    assert(r.drawFloating(680,186,96,v,Time{}+5s,OverlayRenderState{false,true,true,false,0,-1,false}));
    capturePanel(r,shotPath(L"overlay_clickthrough.png").c_str());
    assert(r.drawFloating(680,186,96,v,Time{}+5s,OverlayRenderState{false,true,false,true,1,2,true}));
    capturePanel(r,shotPath(L"overlay_interactive_hover.png").c_str());
    assert(r.drawFloating(680,186,96,v,Time{}+5s,OverlayRenderState{true,false,true,false,0,-1,true}));
    assert(r.lyricHits().empty()); // Click-to-seek strictly disabled while Editing!
    capturePanel(r,shotPath(L"overlay_editing_passthrough.png").c_str());

    Settings stateCfg;
    stateCfg.lyrics={true,false,L"C:\\Users\\Waveledge\\Lyrics"};
    stateCfg.look.floating=1; stateCfg.look.pass=1; stateCfg.look.locked=1;
    Overlay ov;
    HWND hiddenHost=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    ov.configure(hiddenHost,stateCfg,true);
    ov.setSeekAllowed(true);
    // Click-through state
    assert(SendMessageW(ov.handle(),WM_NCHITTEST,0,0)==HTTRANSPARENT);
    // Enter editing -> cancels click-through & locks=0; double-click/seek suppressed.
    ov.setEditing(true);
    assert(ov.isEditing() && !stateCfg.look.locked && SendMessageW(ov.handle(),WM_NCHITTEST,0,0)==HTCLIENT);
    // Done -> restores prior passive Click-through!
    ov.setEditing(false);
    assert(!ov.isEditing() && stateCfg.look.locked && stateCfg.look.pass==1);
    assert(SendMessageW(ov.handle(),WM_NCHITTEST,0,0)==HTTRANSPARENT);
    // Interactive state + double click behavior (scaled to window DPI):
    stateCfg.look.pass=0;
    ov.configure(hiddenHost,stateCfg,true);
    ov.render(v,Time{}+5s);
    assert(SendMessageW(ov.handle(),WM_NCHITTEST,0,0)==HTCLIENT);
    assert(SendMessageW(ov.handle(),WM_MOUSEACTIVATE,0,0)==MA_NOACTIVATE);
    UINT ovDpi=GetDpiForWindow(ov.handle());
    if (!ovDpi) ovDpi=96;
    auto pxPt=[ovDpi](int dipX,int dipY) { return MAKELPARAM(MulDiv(dipX,ovDpi,96),MulDiv(dipY,ovDpi,96)); };
    // Non-lyric top-left single-click does NOT enter Editing or drag when locked.
    SendMessageW(ov.handle(),WM_MOUSEMOVE,0,pxPt(8,8));
    SendMessageW(ov.handle(),WM_LBUTTONDOWN,MK_LBUTTON,pxPt(8,8));
    assert(!ov.isEditing());
    // Center point hits active lyric line -> seekRequested queued; double-click on lyric does NOT enter Editing!
    SendMessageW(ov.handle(),WM_LBUTTONDOWN,MK_LBUTTON,pxPt(340,93));
    auto sought=ov.takePendingSeek();
    assert(sought && sought->playbackMs==8000);
    SendMessageW(ov.handle(),WM_LBUTTONDBLCLK,MK_LBUTTON,pxPt(340,93));
    assert(!ov.isEditing());
    // Double-click non-lyric corner -> enters Editing mode!
    SendMessageW(ov.handle(),WM_LBUTTONDBLCLK,MK_LBUTTON,pxPt(8,8));
    assert(ov.isEditing() && !stateCfg.look.locked);
    // Done button top-right exits Editing cleanly!
    SendMessageW(ov.handle(),WM_LBUTTONDOWN,MK_LBUTTON,pxPt(650,16));
    assert(!ov.isEditing() && stateCfg.look.locked);
    // Hover Edit button enters Editing!
    SendMessageW(ov.handle(),WM_MOUSEMOVE,0,pxPt(650,16));
    SendMessageW(ov.handle(),WM_LBUTTONDOWN,MK_LBUTTON,pxPt(650,16));
    assert(ov.isEditing());
    ov.setEditing(false);
    SendMessageW(ov.handle(),WM_MOUSELEAVE,0,0);
    ov.close();
    DestroyWindow(hiddenHost);

    // 5. Settings Window Sliders, Numeric Validation, Non-Overlap Check across ALL Categories & Screenshots!
    assert(SettingsWindow::parseNumericInput(L"48",12,120)==48);
    assert(SettingsWindow::parseNumericInput(L"-15",0,100)==0);
    assert(SettingsWindow::parseNumericInput(L"999%",0,100)==100);
    assert(SettingsWindow::parseNumericInput(L"64 DIP",12,150)==64);
    assert(!SettingsWindow::parseNumericInput(L"abc",0,100).has_value());
    assert(!SettingsWindow::parseNumericInput(L"",0,100).has_value());

    // Programmatic non-overlap geometry verification across EVERY SettingsCategory.
    for (int ci=0; ci<int(SettingsCategory::Count); ++ci) {
        auto rows=SettingsWindow::layoutCategory(SettingsCategory(ci),stateCfg,-100,true,110);
        for (size_t i=0;i<rows.size();++i) {
            assert(rows[i].rowRect.bottom>rows[i].rowRect.top);
            assert(rows[i].rowRect.bottom-SettingsWindow::maxScroll(rows,SettingsFrame{})<float(SettingsWindow::windowHeight));
            if (i+1<rows.size()) assert(rows[i].rowRect.bottom<=rows[i+1].rowRect.top+0.01f);
            for (size_t j=0;j<rows[i].options.size();++j) {
                auto const& o1=rows[i].options[j].rect;
                assert(o1.left>=rows[i].rowRect.left && o1.right<=rows[i].rowRect.right);
                assert(o1.top>=rows[i].rowRect.top && o1.bottom<=rows[i].rowRect.bottom);
                if (j+1<rows[i].options.size()) {
                    auto const& o2=rows[i].options[j+1].rect;
                    assert(o1.right<=o2.left+0.01f || o1.bottom<=o2.top+0.01f);
                }
            }
        }
    }

    // Keyboard slider & numeric editing test
    SettingsWindow sw;
    std::vector<std::pair<SettingsAction,int>> dispatched;
    auto rec=[&](SettingsAction act,int val){ dispatched.emplace_back(act,val); };
    stateCfg.look.pass=0; stateCfg.look.fitToWindow=0; stateCfg.look.lyricSize=42; stateCfg.look.backdrop=76;
    sw.setCategory(SettingsCategory::Typography);
    assert(sw.handleKey(VK_TAB,false,stateCfg,0,false,rec) && sw.focusRow()==0);
    assert(sw.handleKey(VK_TAB,false,stateCfg,0,false,rec) && sw.focusRow()==1 && sw.focusSub()==0);
    assert(sw.handleKey(VK_RIGHT,false,stateCfg,0,false,rec) && !dispatched.empty() &&
           dispatched.back().first==SettingsAction::SetFontSize && dispatched.back().second==43);
    assert(sw.handleKey(VK_RETURN,false,stateCfg,0,false,rec) && sw.focusSub()==1); // Focus numeric input
    assert(sw.handleKey(VK_RETURN,false,stateCfg,0,false,rec) && sw.isEditingNumeric()); // Open edit
    assert(sw.handleKey(VK_RETURN,false,stateCfg,0,false,rec) && !sw.isEditingNumeric());

    stateCfg.look.preset=0; v.update(stateCfg.look,s.cover,Time{}+5s);
    {
        winrt::com_ptr<IWICBitmap> bmp;
        assert(SettingsWindow::drawOffscreen(bmp.put(),96,SettingsCategory::Floating,stateCfg,v,0,false,
               SettingsWindow::FocusZone::Row,5,0));
        saveBitmap(bmp.get(),shotPath(L"settings_floating.png").c_str());

        winrt::com_ptr<IWICBitmap> bmpEd;
        assert(SettingsWindow::drawOffscreen(bmpEd.put(),96,SettingsCategory::Floating,stateCfg,v,0,true,
               SettingsWindow::FocusZone::Row,1,0));
        saveBitmap(bmpEd.get(),shotPath(L"settings_floating_editing.png").c_str());

        winrt::com_ptr<IWICBitmap> bmpTypo;
        assert(SettingsWindow::drawOffscreen(bmpTypo.put(),96,SettingsCategory::Typography,stateCfg,v,0,false,
               SettingsWindow::FocusZone::Row,1,1,1,L"64"));
        saveBitmap(bmpTypo.get(),shotPath(L"settings_typography_slider.png").c_str());
    }
    stateCfg.look.preset=1; stateCfg.look.fitToWindow=1; v.update(stateCfg.look,s.cover,Time{}+5s);
    {
        winrt::com_ptr<IWICBitmap> bmpFit;
        assert(SettingsWindow::drawOffscreen(bmpFit.put(),96,SettingsCategory::Typography,stateCfg,v,0,false,
               SettingsWindow::FocusZone::Row,2,0));
        saveBitmap(bmpFit.get(),shotPath(L"settings_typography_fit_light.png").c_str());
    }
}

void stage11() {
    fs::path dir=L"regression/stage11";
    fs::create_directories(dir);
    auto shotPath=[&](wchar_t const* name) {
        return (dir/name).wstring();
    };

    State s=song();
    Visuals v;
    Renderer r;
    Appearance a;
    LyricsPanel synced=chorus();
    synced.session=s.session; synced.track=s.track;
    synced.previousMs=2000; synced.currentMs=8000; synced.nextMs=14500;
    synced.start=0; synced.length=15;

    // 1. Direct Floating Lyrics button on main player header (372x114 & 92x92 art preserved, hit tests distinct).
    assert(floatingToggleArea.contains(302,18) && !lyricsToggleArea.contains(302,18) && !settingsArea.contains(302,18));
    a.bgStyle=0; a.lyricGlow=0;
    v.update(a,s.cover,Time{});
    v.lines.change(synced,s,Time{},0);
    assert(r.draw(nullptr,s,{},Time{},nullptr,&v,{false,0,-1,false,false}));
    UINT pw{},ph{};
    assert(SUCCEEDED(r.pixels()->GetSize(&pw,&ph)) && pw==UINT(width) && ph==UINT(height));
    capturePanel(r,shotPath(L"player_floating_off.png").c_str());

    assert(r.draw(nullptr,s,{},Time{},nullptr,&v,{false,floatingToggleChildId,-1,false,true}));
    capturePanel(r,shotPath(L"player_floating_on.png").c_str());

    // 2. Ambient palette extraction gating: ZERO extraction on Solid dark, 1 per cover when Static/Ambient, crossfades across cover change.
    a=Appearance{};
    a.preset=0; a.bgStyle=0; a.lyricGlow=0;
    v.update(a,s.cover,Time{});
    assert(v.controller.extraction_count()==0 && v.ambientExtractionCount()==0);

    a.bgStyle=1;
    v.update(a,s.cover,Time{}+100ms);
    assert(v.controller.extraction_count()==0 && v.ambientExtractionCount()==1);
    for (int i=0;i<10;++i) assert(!v.update(a,landscape(false),Time{}+200ms));
    assert(v.ambientExtractionCount()==1);

    auto pWarm=v.ambientColors(Time{}+500ms);
    v.update(a,landscape(true),Time{}+1s);
    assert(v.ambientExtractionCount()==2);
    auto pCoolMid=v.ambientColors(Time{}+1200ms);
    auto pCoolEnd=v.ambientColors(Time{}+2s);
    assert(!(pCoolMid.primary==pWarm.primary) && !(pCoolEnd.primary==pWarm.primary));
    assert(pCoolMid.hasArtwork && pCoolEnd.hasArtwork);

    // Fallback palette cleanly handled when artwork is absent.
    State noArt=s; noArt.cover.reset();
    v.update(a,noArt.cover,Time{}+3s);
    auto pMissing=v.ambientColors(Time{}+4s);
    assert(!pMissing.hasArtwork);

    // Restore dusk artwork for Stage 11 gallery comparisons.
    a.preset=0; a.bgStyle=0; a.lyricGlow=0;
    v.update(a,s.cover,Time{}+5s);
    assert(r.draw(nullptr,s,{},Time{}+5s,&synced,&v,{true,0,-1,true,false}));
    capturePanel(r,shotPath(L"player_solid.png").c_str());

    // Sample rendered pixels for Solid vs Static vs Glow comparison.
    std::vector<BYTE> pxSolid(width*(height+panelHeight)*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,width*4,UINT(pxSolid.size()),pxSolid.data())));

    a.bgStyle=1; a.bgIntensity=65; a.lyricGlow=1; a.glowIntensity=50;
    v.update(a,s.cover,Time{}+6s);
    assert(r.draw(nullptr,s,{},Time{}+7s,&synced,&v,{true,0,-1,true,true}));
    capturePanel(r,shotPath(L"player_static_gradient.png").c_str());

    a.preset=1; // Light theme with static gradient + glow
    v.update(a,s.cover,Time{}+7s);
    assert(r.draw(nullptr,s,{},Time{}+8s,&synced,&v,{true,0,-1,true,true}));
    capturePanel(r,shotPath(L"player_light_static_glow.png").c_str());

    a.preset=2; a.bgStyle=2; a.bgIntensity=65; a.bgMotion=60; // OLED ambient + glow
    v.update(a,s.cover,Time{}+8s);
    assert(r.draw(nullptr,s,{},Time{}+9s,&synced,&v,{true,0,-1,true,true}));
    capturePanel(r,shotPath(L"player_oled_ambient_glow.png").c_str());

    a.preset=3; // Adaptive ambient + glow
    v.update(a,s.cover,Time{}+9s);
    assert(r.draw(nullptr,s,{},Time{}+10s,&synced,&v,{true,0,-1,true,true}));
    capturePanel(r,shotPath(L"player_adaptive_ambient_glow.png").c_str());

    // Dark ambient + glow expanded player + contrast check on rendered background vs active text color.
    a.preset=0; a.bgStyle=2; a.bgIntensity=70; a.bgMotion=70; a.lyricGlow=1; a.glowIntensity=55;
    v.update(a,s.cover,Time{}+10s);
    assert(r.draw(nullptr,s,{},Time{}+12s,&synced,&v,{true,0,-1,true,true}));
    std::vector<BYTE> pxAmb(width*(height+panelHeight)*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,width*4,UINT(pxAmb.size()),pxAmb.data())));
    size_t bgDiff{};
    for (int py=40;py<90;++py) for (int px=300;px<360;++px) {
        size_t o=(size_t(py)*width+px)*4;
        bgDiff += (std::abs(int(pxAmb[o])-int(pxSolid[o])) + std::abs(int(pxAmb[o+1])-int(pxSolid[o+1])) + std::abs(int(pxAmb[o+2])-int(pxSolid[o+2]))) > 6;
    }
    assert(bgDiff > 400); // Ambient gradient visibly shifts dark card background while staying deep.
    capturePanel(r,shotPath(L"player_ambient_glow.png").c_str());

    // 3. Overlay glow toggle comparison, 6-frame Ambient Flow animation strip, Reduced Motion determinism, & Transparent backdrop preservation.
    a.floating=1; a.backdrop=88; a.bgStyle=0; a.lyricGlow=0;
    v.update(a,s.cover,Time{}+13s);
    assert(r.drawFloating(680,186,96,v,Time{}+13s,OverlayRenderState{false,true,false,false,0,-1,true}));
    std::vector<BYTE> ovOff(680*186*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(ovOff.size()),ovOff.data())));
    capturePanel(r,shotPath(L"overlay_solid_no_glow.png").c_str());

    a.lyricGlow=1; a.glowIntensity=65;
    v.update(a,s.cover,Time{}+14s);
    assert(r.drawFloating(680,186,96,v,Time{}+14s,OverlayRenderState{false,true,false,false,0,-1,true}));
    std::vector<BYTE> ovGlow(680*186*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(ovGlow.size()),ovGlow.data())));
    size_t haloDiff{};
    for (size_t i=0;i<ovOff.size();i+=4) {
        int d = std::abs(int(ovGlow[i])-int(ovOff[i])) + std::abs(int(ovGlow[i+1])-int(ovOff[i+1])) + std::abs(int(ovGlow[i+2])-int(ovOff[i+2]));
        haloDiff += d > 3;
    }
    assert(haloDiff > 1000 && haloDiff < 680*186);

    // Ambient flow 6-frame demonstration (2.0s steps after settling) + per-tick (33ms) smoothness check!
    a.bgStyle=2; a.bgIntensity=75; a.bgMotion=75; a.motion=2; a.reduced=0; a.lyricGlow=1; a.glowIntensity=50;
    v.update(a,s.cover,Time{}+15s);
    std::vector<std::vector<BYTE>> flowFrames(6, std::vector<BYTE>(680*186*4));
    for (int f=0; f<6; ++f) {
        Time ft = Time{} + 16s + std::chrono::milliseconds(f * 2000);
        assert(r.drawFloating(680,186,96,v,ft,OverlayRenderState{false,true,false,false,0,-1,true}));
        assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(flowFrames[f].size()),flowFrames[f].data())));
        auto name=L"ambient_flow_frame_"+std::to_wstring(f)+L".png";
        capturePanel(r,shotPath(name.c_str()).c_str());
    }
    capturePanel(r,shotPath(L"overlay_ambient_glow.png").c_str());
    std::vector<BYTE> tickNext(680*186*4);
    assert(r.drawFloating(680,186,96,v,Time{}+16s+33ms,OverlayRenderState{false,true,false,false,0,-1,true}));
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(tickNext.size()),tickNext.data())));
    size_t flowChanged{};
    int maxTickDelta{};
    for (size_t i=0;i<flowFrames[0].size();i+=4) {
        int d03 = std::abs(int(flowFrames[3][i])-int(flowFrames[0][i])) +
                  std::abs(int(flowFrames[3][i+1])-int(flowFrames[0][i+1])) +
                  std::abs(int(flowFrames[3][i+2])-int(flowFrames[0][i+2]));
        flowChanged += d03 >= 2;
        for (int c=0;c<3;++c) maxTickDelta = std::max(maxTickDelta, std::abs(int(tickNext[i+c])-int(flowFrames[0][i+c])));
    }
    assert(flowChanged > 20000);
    assert(maxTickDelta <= 6); // Gentle 33ms tick evolution without aggressive flashing!

    // Reduced motion freezes ambient movement cleanly -> 0 pixel delta across 5 seconds!
    a.reduced=1;
    v.update(a,s.cover,Time{}+30s);
    std::vector<BYTE> redA(680*186*4), redB(680*186*4);
    assert(r.drawFloating(680,186,96,v,Time{}+31s,OverlayRenderState{false,true,false,false,0,-1,true}));
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(redA.size()),redA.data())));
    assert(r.drawFloating(680,186,96,v,Time{}+36s,OverlayRenderState{false,true,false,false,0,-1,true}));
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(redB.size()),redB.data())));
    assert(redA == redB);
    a.reduced=0;

    // Transparent 0% floating overlay preserves full transparency even when ambient bgStyle=2 & lyricGlow=1!
    a.backdrop=0; a.bgStyle=2; a.lyricGlow=1;
    v.update(a,s.cover,Time{}+37s);
    assert(r.drawFloating(680,186,96,v,Time{}+37s,OverlayRenderState{false,true,true,false,0,-1,false}));
    std::vector<BYTE> pxTrans(680*186*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,680*4,UINT(pxTrans.size()),pxTrans.data())));
    size_t alphaZero{};
    for (size_t i=3;i<pxTrans.size();i+=4) alphaZero += (pxTrans[i] == 0);
    assert(alphaZero > 680*186/2);
    capturePanel(r,shotPath(L"overlay_transparent_zero_bg.png").c_str());

    // 4. Overlay Settings gear shortcut: visible & clickable on Interactive hover & Editing, invisible & HTTRANSPARENT in Click-through!
    a.backdrop=88;
    v.update(a,s.cover,Time{}+38s);
    assert(r.drawFloating(680,186,96,v,Time{}+38s,OverlayRenderState{false,true,false,true,3,-1,true}));
    capturePanel(r,shotPath(L"overlay_interactive_settings_gear.png").c_str());
    assert(r.drawFloating(680,186,96,v,Time{}+38s,OverlayRenderState{true,false,false,false,3,-1,true}));
    capturePanel(r,shotPath(L"overlay_editing_settings_gear.png").c_str());

    Settings ovCfg;
    ovCfg.lyrics={true,false,L"C:\\Users\\Waveledge\\Lyrics"};
    ovCfg.look=a;
    ovCfg.look.floating=1; ovCfg.look.pass=0; ovCfg.look.locked=1;
    Overlay ov;
    HWND msgSink=CreateWindowExW(0,L"STATIC",L"",WS_POPUP,0,0,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    ov.configure(msgSink,ovCfg,true);
    ov.render(v,Time{}+38s);
    UINT ovDpi=GetDpiForWindow(ov.handle());
    if (!ovDpi) ovDpi=96;
    auto pxPt=[ovDpi](int dipX,int dipY) { return MAKELPARAM(MulDiv(dipX,ovDpi,96),MulDiv(dipY,ovDpi,96)); };
    // Hover non-lyric area then double-click Settings gear (605, 16) -> does NOT enter editing mode!
    SendMessageW(ov.handle(),WM_MOUSEMOVE,0,pxPt(605,16));
    SendMessageW(ov.handle(),WM_LBUTTONDOWN,MK_LBUTTON,pxPt(605,16));
    SendMessageW(ov.handle(),WM_LBUTTONDBLCLK,MK_LBUTTON,pxPt(605,16));
    MSG msg{};
    int settingsPosts=0;
    while (PeekMessageW(&msg,msgSink,0,0,PM_REMOVE)) {
        if (msg.message==Overlay::settingsRequested) ++settingsPosts;
    }
    assert(settingsPosts==1 && !ov.isEditing());
    // Editing mode gear (w-154, 16 -> 526, 16) also posts Overlay::settingsRequested cleanly!
    ov.setEditing(true);
    SendMessageW(ov.handle(),WM_LBUTTONDOWN,MK_LBUTTON,pxPt(526,16));
    while (PeekMessageW(&msg,msgSink,0,0,PM_REMOVE)) {
        if (msg.message==Overlay::settingsRequested) ++settingsPosts;
    }
    assert(settingsPosts==2 && ov.isEditing());
    // Done -> Click-through restoration check
    ovCfg.look.pass=1;
    SendMessageW(ov.handle(),WM_LBUTTONDOWN,MK_LBUTTON,pxPt(650,16));
    assert(!ov.isEditing() && SendMessageW(ov.handle(),WM_NCHITTEST,0,0)==HTTRANSPARENT);
    ov.close();
    DestroyWindow(msgSink);

    // 5. Bug #2 Cross-monitor & Cross-DPI drag math verification (negative left monitor, 96 -> 144 -> 96 DPI).
    {
        RECT rSec = computeCrossDpiDragRect({-720, 320}, 0.5, 0.25, 680, 186, 144);
        assert((rSec.right - rSec.left) == MulDiv(680, 144, 96));
        assert((rSec.bottom - rSec.top) == MulDiv(186, 144, 96));
        assert(rSec.left < -720 && rSec.right > -720 && rSec.top < 320 && rSec.bottom > 320);
        // Grab point stays centered proportionally even back at 96 DPI!
        RECT rPrim = computeCrossDpiDragRect({140, 260}, 0.5, 0.25, 680, 186, 96);
        assert((rPrim.right - rPrim.left) == 680 && (rPrim.bottom - rPrim.top) == 186);
        assert(rPrim.left == 140 - 340 && rPrim.top == 260 - 47);
    }

    // 6. Stage 11 Settings UI screenshots + Player Opacity slider & Reset Confirmation flow!
    {
        Settings uiCfg=ovCfg;
        uiCfg.look=a;
        uiCfg.look.preset=0; uiCfg.look.playerOpacity=76; uiCfg.look.bgStyle=2; uiCfg.look.lyricGlow=1;
        v.update(uiCfg.look,s.cover,Time{}+39s);

        // Verify zero overlaps across ALL categories; every row is reachable inside the full-size window.
        for (int ci=0; ci<int(SettingsCategory::Count); ++ci) {
            auto rows=SettingsWindow::layoutCategory(SettingsCategory(ci),uiCfg,0,false,110);
            for (size_t i=0;i<rows.size();++i) {
                assert(rows[i].rowRect.bottom>rows[i].rowRect.top);
                assert(rows[i].rowRect.bottom-SettingsWindow::maxScroll(rows,SettingsFrame{})<float(SettingsWindow::windowHeight));
                if (i+1<rows.size()) assert(rows[i].rowRect.bottom<=rows[i+1].rowRect.top+0.01f);
            }
        }

        // Player Opacity slider + Reset Confirmation keyboard test.
        SettingsWindow sw;
        std::vector<std::pair<SettingsAction,int>> acts;
        auto push=[&](SettingsAction act,int val){ acts.emplace_back(act,val); };
        sw.setCategory(SettingsCategory::Appearance);
        // Move focus to row 2 (Player opacity slider)
        assert(sw.handleKey(VK_TAB,false,uiCfg,0,false,push)); // Row 0 (Theme)
        assert(sw.handleKey(VK_DOWN,false,uiCfg,0,false,push)); // Row 1 (Accent)
        assert(sw.handleKey(VK_DOWN,false,uiCfg,0,false,push) && sw.focusRow()==2 && sw.focusSub()==0);
        assert(sw.handleKey(VK_RIGHT,false,uiCfg,0,false,push) && !acts.empty() &&
               acts.back().first==SettingsAction::SetPlayerOpacity && acts.back().second==77);
        // Move via Tab to Reset defaults button and verify Cancel vs Confirm!
        for (int sIdx=0;sIdx<8 && sw.focusZone()==SettingsWindow::FocusZone::Row;++sIdx)
            assert(sw.handleKey(VK_TAB,false,uiCfg,0,false,push));
        assert(sw.focusZone()==SettingsWindow::FocusZone::ResetButton);
        assert(sw.handleKey(VK_RETURN,false,uiCfg,0,false,push) && sw.isConfirmingReset() && sw.confirmFocus()==0);
        // Enter on Cancel (0) dismisses without firing ResetToDefaults
        size_t beforeCancel=acts.size();
        assert(sw.handleKey(VK_RETURN,false,uiCfg,0,false,push) && !sw.isConfirmingReset() && acts.size()==beforeCancel);
        // Re-open, select Reset defaults (1), Enter -> fires ResetToDefaults!
        assert(sw.handleKey(VK_RETURN,false,uiCfg,0,false,push) && sw.isConfirmingReset());
        assert(sw.handleKey(VK_RIGHT,false,uiCfg,0,false,push) && sw.confirmFocus()==1);
        assert(sw.handleKey(VK_RETURN,false,uiCfg,0,false,push) && !sw.isConfirmingReset() &&
               acts.back().first==SettingsAction::ResetToDefaults);

        winrt::com_ptr<IWICBitmap> bmpApp, bmpAnim, bmpConfirm;
        assert(SettingsWindow::drawOffscreen(bmpApp.put(),96,SettingsCategory::Appearance,uiCfg,v,0,false,
               SettingsWindow::FocusZone::Row,2,0));
        saveBitmap(bmpApp.get(),shotPath(L"settings_appearance_effects.png").c_str());

        assert(SettingsWindow::drawOffscreen(bmpAnim.put(),96,SettingsCategory::Animations,uiCfg,v,0,false,
               SettingsWindow::FocusZone::Row,1,0));
        saveBitmap(bmpAnim.get(),shotPath(L"settings_animations_ambient.png").c_str());

        assert(SettingsWindow::drawOffscreen(bmpConfirm.put(),96,SettingsCategory::Appearance,uiCfg,v,0,false,
               SettingsWindow::FocusZone::Confirm,0,0,-1,L"",true,0));
        saveBitmap(bmpConfirm.get(),shotPath(L"settings_reset_confirm.png").c_str());
    }

    // 7. Performance benchmark comparing Solid (effects OFF), Static Gradient + Glow, and Ambient Flow + Glow.
    {
        auto bench=[&](wchar_t const* label, Appearance const& cfg, bool ambientAdvance) {
            Visuals bv;
            Renderer br;
            Appearance lc=cfg;
            bv.update(lc,s.cover,Time{});
            bv.lines.change(synced,s,Time{},0);
            for (int w=0;w<12;++w) {
                assert(br.drawFloating(680,186,96,bv,Time{}+std::chrono::milliseconds(ambientAdvance ? w*33 : 0),
                       OverlayRenderState{false,true,false,false,0,-1,true}));
            }
            PROCESS_MEMORY_COUNTERS_EX memBefore{}, memAfter{};
            GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memBefore),sizeof(memBefore));
            auto t0=Clock::now();
            for (int f=0;f<180;++f) {
                Time ft = Time{} + std::chrono::milliseconds(ambientAdvance ? f*33 : 0);
                assert(br.drawFloating(680,186,96,bv,ft,OverlayRenderState{false,true,false,false,0,-1,true}));
            }
            double ovMs=std::chrono::duration<double,std::milli>(Clock::now()-t0).count()/180.0;
            auto t1=Clock::now();
            for (int f=0;f<180;++f) {
                Time ft = Time{} + std::chrono::milliseconds(ambientAdvance ? f*33 : 0);
                assert(br.draw(nullptr,s,{},ft,&synced,&bv,{true,0,-1,true,true}));
            }
            double plMs=std::chrono::duration<double,std::milli>(Clock::now()-t1).count()/180.0;
            GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memAfter),sizeof(memAfter));
            printf("Stage11 bench [%ls]: overlay=%.3f ms/frame player=%.3f ms/frame ws=%zu bytes priv=%zu bytes\n",
                   label, ovMs, plMs, size_t(memAfter.WorkingSetSize), size_t(memAfter.PrivateUsage));
        };
        Appearance offCfg; offCfg.floating=1; offCfg.bgStyle=0; offCfg.lyricGlow=0;
        Appearance staticCfg; staticCfg.floating=1; staticCfg.bgStyle=1; staticCfg.bgIntensity=65; staticCfg.lyricGlow=1; staticCfg.glowIntensity=50;
        Appearance ambCfg; ambCfg.floating=1; ambCfg.bgStyle=2; ambCfg.bgIntensity=65; ambCfg.bgMotion=60; ambCfg.lyricGlow=1; ambCfg.glowIntensity=50;
        bench(L"Effects OFF (Solid)", offCfg, false);
        bench(L"Static + Glow", staticCfg, false);
        bench(L"Ambient Flow + Glow", ambCfg, true);
    }
}
void stage12() {
    fs::path dir=L"regression/stage12";
    fs::create_directories(dir);
    auto shotPath=[&](wchar_t const* name) {
        return (dir/name).wstring();
    };

    // 1. Dynamic Immersive layout non-overlap & 1:1 artwork checks across compact & expanded sizes.
    for (auto [w, h] : {std::pair{400, 300}, std::pair{540, 390}, std::pair{820, 560}, std::pair{1400, 900}}) {
        auto L = computePlayerLayout(w, h, true, false);
        assert(L.art.right - L.art.left == 44 && L.art.bottom - L.art.top == 44);
        assert((L.lyricsBox.bottom - L.lyricsBox.top) * 100 >= h * 54);
        assert(L.lyricsBox.bottom <= L.dock.top);
        assert(L.title.right <= L.playback[1].x);
        assert(L.offsetStrip.right <= L.immersiveToggle.x);
        assert(L.immersiveToggle.x + L.immersiveToggle.w <= L.floatingToggle.x);
    }
    assert(immersiveToggleArea.contains(278, 18) && !lyricsToggleArea.contains(278, 18) && !floatingToggleArea.contains(278, 18));

    State s=song();
    Visuals v;
    Renderer r;
    Appearance a;
    LyricsPanel synced=chorus();
    synced.session=s.session; synced.track=s.track;
    synced.previousMs=2000; synced.currentMs=8000; synced.nextMs=14500;
    synced.start=0; synced.length=15;

    // Classic 372x114 direct 5-button header check (inline, immersive, floating, settings, close).
    a.bgStyle=1; a.lyricGlow=1;
    v.update(a,s.cover,Time{});
    v.lines.change(synced,s,Time{},0);
    assert(r.draw(nullptr,s,{},Time{},nullptr,&v,{false,immersiveToggleChildId,-1,false,true,false,width,height}));
    UINT pw{},ph{};
    assert(SUCCEEDED(r.pixels()->GetSize(&pw,&ph)) && pw==UINT(width) && ph==UINT(height));
    capturePanel(r,shotPath(L"classic_compact_buttons.png").c_str());

    // Compact 400x300 Immersive presentation + click-to-seek hitbox verification.
    a.preset=0; a.bgStyle=1; a.bgIntensity=65; a.lyricGlow=1; a.glowIntensity=50; a.immersive=1;
    v.update(a,s.cover,Time{}+1s);
    assert(r.draw(nullptr,s,{},Time{}+2s,&synced,&v,{false,0,-1,true,false,true,400,300}));
    assert(SUCCEEDED(r.pixels()->GetSize(&pw,&ph)) && pw==400 && ph==300);
    assert(!r.lyricHits().empty());
    capturePanel(r,shotPath(L"immersive_compact_400x300.png").c_str());

    // Default 540x390 Immersive + click-to-seek hover feedback on next line.
    assert(r.draw(nullptr,s,{},Time{}+2s,&synced,&v,{false,0,2,true,true,true,540,390}));
    bool hitNext=false;
    for (auto const& lh : r.lyricHits()) {
        if (lh.kind==2) {
            auto res=r.hitTestLyric(0.5f*(lh.rect.left+lh.rect.right), 0.5f*(lh.rect.top+lh.rect.bottom));
            if (res && res->playbackMs==14500) hitNext=true;
        }
    }
    assert(hitNext);
    capturePanel(r,shotPath(L"immersive_seek_hover.png").c_str());

    // Smooth gradient check on 540x390 Ambient background (no sharp circular boundaries / Mach steps).
    a.bgStyle=2; a.bgIntensity=75; a.bgMotion=65; a.motion=2; a.reduced=0;
    v.update(a,s.cover,Time{}+3s);
    assert(r.draw(nullptr,s,{},Time{}+4s,&synced,&v,{false,0,-1,true,false,true,540,390}));
    std::vector<BYTE> pxAmb(540*390*4);
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,540*4,UINT(pxAmb.size()),pxAmb.data())));
    int maxAdj=0;
    for (int py : {55, 70, 290}) {
        for (int px=30; px<509; ++px) {
            size_t o0=(size_t(py)*540+px)*4, o1=(size_t(py)*540+px+1)*4;
            for (int c=0;c<3;++c) maxAdj=std::max(maxAdj, std::abs(int(pxAmb[o1+c])-int(pxAmb[o0+c])));
        }
    }
    assert(maxAdj <= 4); // Silky continuous gradient ramp with zero edge discontinuities!
    capturePanel(r,shotPath(L"immersive_default_540x390.png").c_str());

    // Expanded 820x560 Immersive + theme variants (Light, OLED, Adaptive, Solid/Disabled).
    assert(r.draw(nullptr,s,{},Time{}+4s,&synced,&v,{false,0,-1,true,true,true,820,560}));
    capturePanel(r,shotPath(L"immersive_expanded_820x560.png").c_str());

    a.preset=1; a.bgStyle=1; v.update(a,s.cover,Time{}+5s);
    assert(r.draw(nullptr,s,{},Time{}+6s,&synced,&v,{false,0,-1,true,false,true,540,390}));
    capturePanel(r,shotPath(L"immersive_light_static.png").c_str());

    a.preset=2; a.bgStyle=2; v.update(a,s.cover,Time{}+7s);
    assert(r.draw(nullptr,s,{},Time{}+8s,&synced,&v,{false,0,-1,true,false,true,540,390}));
    capturePanel(r,shotPath(L"immersive_oled_ambient.png").c_str());

    a.preset=3; v.update(a,s.cover,Time{}+9s);
    assert(r.draw(nullptr,s,{},Time{}+10s,&synced,&v,{false,0,-1,true,false,true,540,390}));
    capturePanel(r,shotPath(L"immersive_adaptive_amber.png").c_str());

    a.preset=0; a.bgStyle=0; a.lyricGlow=0; v.update(a,s.cover,Time{}+11s);
    assert(r.draw(nullptr,s,{},Time{}+12s,&synced,&v,{false,0,-1,true,false,true,540,390}));
    capturePanel(r,shotPath(L"immersive_solid_no_glow.png").c_str());

    // Long multilingual lyrics, Fit-to-Window, Instrumental, and Plain fallback in Immersive.
    a.bgStyle=1; a.lyricGlow=1; a.fitToWindow=0; a.lyricSize=30;
    v.update(a,s.cover,Time{}+13s);
    LyricsPanel multiLang{L"LYRICS",
        L"À l'horizon doré les vagues murmurent",
        L"星の向こうへ · Golden light across the harbour · مساء هادئ على البحر",
        L"Every wave remembers where the twilight met the sea",
        0,6,0,false,s.session,s.track,4000,6000,12000};
    v.lines.change(multiLang,s,Time{}+14s,0);
    assert(r.draw(nullptr,s,{},Time{}+14s,&multiLang,&v,{false,0,-1,true,false,true,540,390}));
    assert(!r.lyricHits().empty());
    capturePanel(r,shotPath(L"immersive_long_multilingual.png").c_str());

    a.fitToWindow=1;
    v.update(a,s.cover,Time{}+15s);
    assert(r.draw(nullptr,s,{},Time{}+15s,&multiLang,&v,{false,0,-1,true,false,true,540,390}));
    assert(!r.lastContextVisible() && r.lastCurrentFontSize()>=14.f);
    capturePanel(r,shotPath(L"immersive_fit_to_window.png").c_str());
    a.fitToWindow=0;

    LyricsPanel inst{L"LYRICS",L"Hold fast",L"♪",L"Fading shore",0,0,0,false,s.session,s.track,3000,6000,9000};
    v.lines.change(inst,s,Time{}+16s,0);
    assert(r.draw(nullptr,s,{},Time{}+16s,&inst,&v,{false,0,-1,true,false,true,540,390}));
    capturePanel(r,shotPath(L"immersive_instrumental.png").c_str());

    LyricsPanel plain{L"PLAIN",L"Line one of verse",L"Un-timed plain lyric fallback in immersive view",L"Next line below"};
    v.lines.change(plain,s,Time{}+17s,0);
    assert(r.draw(nullptr,s,{},Time{}+17s,&plain,&v,{false,0,-1,true,false,true,540,390}));
    assert(r.lyricHits().empty()); // Plain lyrics never expose seek targets!
    capturePanel(r,shotPath(L"immersive_plain_fallback.png").c_str());

    // 6-frame Ambient Flow demo in 540x390 Immersive + reduced motion determinism.
    a.bgStyle=2; a.bgIntensity=75; a.bgMotion=75; a.motion=2; a.reduced=0; a.lyricGlow=1; a.glowIntensity=50;
    v.update(a,s.cover,Time{}+18s);
    v.lines.change(synced,s,Time{}+19s,0);
    std::vector<std::vector<BYTE>> frames(6, std::vector<BYTE>(540*390*4));
    for (int f=0; f<6; ++f) {
        Time ft = Time{} + 19s + std::chrono::milliseconds(f * 2000);
        assert(r.draw(nullptr,s,{},ft,&synced,&v,{false,0,-1,true,false,true,540,390}));
        assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,540*4,UINT(frames[f].size()),frames[f].data())));
        auto name=L"immersive_ambient_frame_"+std::to_wstring(f)+L".png";
        capturePanel(r,shotPath(name.c_str()).c_str());
    }
    std::vector<BYTE> tick33(540*390*4);
    assert(r.draw(nullptr,s,{},Time{}+19s+33ms,&synced,&v,{false,0,-1,true,false,true,540,390}));
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,540*4,UINT(tick33.size()),tick33.data())));
    size_t moved=0;
    int maxTick=0;
    for (int py=42; py<304; ++py) {
        for (int px=0; px<540; ++px) {
            size_t i=(size_t(py)*540+px)*4;
            int d03=std::abs(int(frames[3][i])-int(frames[0][i]))+std::abs(int(frames[3][i+1])-int(frames[0][i+1]))+std::abs(int(frames[3][i+2])-int(frames[0][i+2]));
            moved += d03 >= 1;
            for (int c=0;c<3;++c) maxTick=std::max(maxTick, std::abs(int(tick33[i+c])-int(frames[0][i+c])));
        }
    }
    assert(moved > 20000);
    assert(maxTick <= 4);

    a.reduced=1;
    State pausedS=s; pausedS.status=Status::paused; pausedS.clock.update(Sample{87,218,1,{}},Status::paused,1,{});
    v.update(a,pausedS.cover,Time{}+30s);
    std::vector<BYTE> redA(540*390*4), redB(540*390*4);
    assert(r.draw(nullptr,pausedS,{},Time{}+31s,&synced,&v,{false,0,-1,true,false,true,540,390}));
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,540*4,UINT(redA.size()),redA.data())));
    assert(r.draw(nullptr,pausedS,{},Time{}+36s,&synced,&v,{false,0,-1,true,false,true,540,390}));
    assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,540*4,UINT(redB.size()),redB.data())));
    assert(redA == redB);
    a.reduced=0;

    // General Settings page with Immersive lyrics toggle + overlap check.
    {
        Settings uiCfg;
        uiCfg.look=a; uiCfg.look.immersive=1;
        auto rows=SettingsWindow::layoutCategory(SettingsCategory::General,uiCfg,0,false);
        for (size_t i=0;i+1<rows.size();++i) assert(rows[i].rowRect.bottom<=rows[i+1].rowRect.top+0.01f);
        assert(rows.back().rowRect.bottom < float(SettingsWindow::windowHeight));
        winrt::com_ptr<IWICBitmap> bmpGen;
        assert(SettingsWindow::drawOffscreen(bmpGen.put(),96,SettingsCategory::General,uiCfg,v,0,false,
               SettingsWindow::FocusZone::Row,2,0));
        saveBitmap(bmpGen.get(),shotPath(L"settings_general_immersive.png").c_str());
    }

    // Immersive 540x390 frame benchmark (Effects OFF vs Ambient+Glow).
    {
        auto benchImm=[&](wchar_t const* label, Appearance cfg, bool advance) {
            Visuals bv;
            Renderer br;
            bv.update(cfg,s.cover,Time{});
            bv.lines.change(synced,s,Time{},0);
            for (int w=0;w<10;++w)
                assert(br.draw(nullptr,s,{},Time{}+std::chrono::milliseconds(advance?w*33:0),&synced,&bv,{false,0,-1,true,false,true,540,390}));
            PROCESS_MEMORY_COUNTERS_EX mem{};
            auto t0=Clock::now();
            for (int f=0;f<180;++f)
                assert(br.draw(nullptr,s,{},Time{}+std::chrono::milliseconds(advance?f*33:0),&synced,&bv,{false,0,-1,true,false,true,540,390}));
            double ms=std::chrono::duration<double,std::milli>(Clock::now()-t0).count()/180.0;
            GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem));
            printf("Stage12 bench [%ls]: immersive_540x390=%.3f ms/frame ws=%zu bytes priv=%zu bytes\n",
                   label, ms, size_t(mem.WorkingSetSize), size_t(mem.PrivateUsage));
        };
        Appearance off=a; off.bgStyle=0; off.lyricGlow=0;
        Appearance on=a; on.bgStyle=2; on.bgIntensity=70; on.bgMotion=60; on.lyricGlow=1; on.glowIntensity=50;
        benchImm(L"Immersive Solid No-Glow", off, false);
        benchImm(L"Immersive Ambient + Glow", on, true);
    }
}
#include "immersive.h"
#include "polish.h"

void productPolish() {
    fs::path dir=L"regression/stage15";
    fs::create_directories(dir);
    Renderer r;
    Visuals v;
    Settings prefs;
    auto s=song();
    v.update(prefs.look,s.cover,{});
    auto shot=[&](const wchar_t* file,PlayerChrome chrome,LyricsPanel const* panel=nullptr) {
        assert(r.draw(nullptr,s,{},Time{},panel,&v,chrome));
        capturePanel(r,(dir/file).c_str());
    };
    PlayerChrome chrome;
    s.reset(Status::empty);
    for (UINT dpi:{96,120,144,192}) {
        chrome.captureDpi=dpi;
        assert(r.draw(nullptr,s,{},Time{},nullptr,&v,chrome) && !r.titleWasTrimmed());
        // Sample the cyan left stroke of Undertow inside the 92 DIP fallback tile.
        WICRect stroke{MulDiv(32,dpi,96),MulDiv(57,dpi,96),1,1};
        BYTE pixel[4]{};
        assert(SUCCEEDED(r.pixels()->CopyPixels(&stroke,4,4,pixel)));
        assert(pixel[0]>160 && pixel[1]>140 && pixel[2]<145 && pixel[3]==255);
    }
    chrome.captureDpi=96;
    shot(L"disconnected.png",chrome);
    s.reset(Status::unavailable);
    shot(L"reconnecting.png",chrome);
    s=song();
    s.title.clear(); s.metadataPending=true;
    shot(L"loading.png",chrome);
    s.metadataPending=false;
    shot(L"unknown.png",chrome);
    s=song();
    assert(modeTip(lyricsToggleChildId,false,true,false,false)==L"Hide lyrics in player");
    assert(modeTip(immersiveToggleChildId,true,false,false,false).empty());
    assert(modeTip(lyricsToggleChildId,true,false,false,false).empty());
    assert(modeTip(fullscreenId,true,false,false,true)==L"Exit fullscreen  ·  F11");
    assert(modeTip(floatingToggleChildId,true,false,true,false)==L"Hide floating lyrics");
    assert(modeTip(settingsChildId,false,false,false,false).empty());
    chrome.showModeTip=true;
    chrome.hoverChild=immersiveToggleChildId;
    shot(L"immersive-tip.png",chrome);
    chrome.hoverChild=floatingToggleChildId;
    shot(L"floating-tip.png",chrome);
    auto p=chorus();
    chrome.immersive=true; chrome.windowW=540; chrome.windowH=390;
    chrome.hoverChild=fullscreenId;
    shot(L"fullscreen-tip.png",chrome,&p);
    LyricsPanel hint{L"LYRICS",L"",L"Settings → Lyrics: choose a local folder or enable online lookup.",L"",0,0,0,true};
    chrome={}; chrome.lyricsExpanded=true;
    shot(L"setup.png",chrome,&hint);

    using Cat=SettingsCategory;
    prefs.look.playerOpacity=1;
    prefs.lyrics.enabled=true; prefs.look.floating=1; prefs.look.locked=0;
    auto rows=[&](Cat cat){return SettingsWindow::layoutCategory(cat,prefs,0,true,100);};
    auto slider=rows(Cat::Appearance)[2];
    assert(SettingsWindow::parseNumericInput(L"0%",slider.sliderMin,slider.sliderMax)==20);
    assert(slider.sliderMin==20 && slider.sliderMax==100 && slider.sliderValue==20);
    assert(rows(Cat::Floating)[5].sliderMin==0);
    assert(rows(Cat::Floating)[1].description.find(L"click-through")!=std::wstring::npos);
    prefs.look.pass=0;
    assert(rows(Cat::Floating)[1].description.find(L"interactive")!=std::wstring::npos);
    auto typography=rows(Cat::Typography);
    for (int i:{2,5}) assert(typography[i].description.find(L"Full Lyrics")!=std::wstring::npos);
    auto settingsShot=[&](Cat cat,const wchar_t* file,UINT dpi=96,bool confirm=false) {
        winrt::com_ptr<IWICBitmap> bmp;
        assert(SettingsWindow::drawOffscreen(bmp.put(),dpi,cat,prefs,v,0,true,
            confirm?SettingsWindow::FocusZone::Confirm:SettingsWindow::FocusZone::Sidebar,
            0,0,-1,L"",confirm,0));
        saveBitmap(bmp.get(),(dir/file).c_str());
    };
    settingsShot(Cat::Appearance,L"opacity.png");
    settingsShot(Cat::Typography,L"typography.png");
    settingsShot(Cat::Floating,L"editing.png");
    settingsShot(Cat::General,L"recovery.png");
    settingsShot(Cat::General,L"reset.png",96,true);
    settingsShot(Cat::General,L"reset-144.png",144,true);
    puts("PASS Stage15 status fit, mode labels, opacity ranges, descriptions and settings renders");
}
int main(int argc,char** argv) {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    if (argc==2 && std::string_view(argv[1])=="product") {
        productPolish();
        winrt::uninit_apartment();
        return 0;
    }
    if (argc==2 && std::string_view(argv[1])=="polish") {
        polish();
        winrt::uninit_apartment();
        return 0;
    }
    if (argc==2 && std::string_view(argv[1])=="immersive") {
        stage13();
        winrt::uninit_apartment();
        return 0;
    }
    animations();
    scenes();
    windows();
    measure();
    stage09();
    stage10();
    stage11();
    stage12();
    stage13();
    polish();
    productPolish();
    winrt::uninit_apartment();
    puts("PASS visuals, motion, artwork, hidden overlay, click-through, DPI and cleanup");
}
