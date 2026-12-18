#include "lifecycle.h"
#include "settings.h"
#include "model.h"
#include <cassert>
#include <fstream>
#include <cstdio>

using namespace wave;
namespace fs=std::filesystem;

void persistence() {
    Settings modes;
    auto toggle=[&](Menu item) {assert(changeAppearance(nullptr,modes,item));};
    toggle(Menu::overlay); toggle(Menu::immersiveToggle); toggle(Menu::overlay);
    assert(modes.look.immersive && modes.lyrics.enabled && !modes.lyrics.online);
    toggle(Menu::embedded); toggle(Menu::embedded);
    assert(modes.lyrics.enabled && !modes.look.inlineLyrics);
    toggle(Menu::immersiveToggle);
    assert(!modes.lyrics.enabled);
    for (int mask=0; mask<8; ++mask) {
        for (auto item:{Menu::embedded,Menu::overlay,Menu::immersiveToggle}) {
            modes={}; modes.lyrics.enabled=true;
            modes.look.inlineLyrics=mask&1;
            modes.look.floating=(mask>>1)&1;
            modes.look.immersive=mask>>2;
            toggle(item);
            int expected=mask^(item==Menu::embedded?1:item==Menu::overlay?2:4);
            assert(modes.lyrics.enabled==(expected!=0) && !modes.lyrics.online);
            assert(modes.look.inlineLyrics+2*modes.look.floating+4*modes.look.immersive==expected);
        }
    }
    modes.lyrics.enabled=false;
    modes.look.immersive=1;
    toggle(Menu::immersiveToggle);
    assert(!modes.lyrics.enabled);
    for (int opacity:{0,1,19,20,75,100}) {
        modes.look.playerOpacity=opacity;
        modes.look.backdrop=0;
        auto migrated=parse(serialize(modes));
        assert(migrated.status==Load::valid && migrated.values.look.playerOpacity==std::max(20,opacity));
        assert(!migrated.values.look.backdrop);
    }
    auto dir=fs::current_path()/(L"settings-test-"+std::to_wstring(GetCurrentProcessId()));
    assert(fs::create_directory(dir));
    auto file=dir/L"test.ini";
    Settings a{-1234,60,false}, b{48,-123,true};
    assert(loadSettings(file).status==Load::missing);
    assert(parse(serialize(a)).values==a);
    auto legacy=parse("version=1\nplayer.x=1\nplayer.y=2\nplayer.closeToTray=1\n");
    assert(legacy.status==Load::valid && !legacy.values.lyrics.online && !legacy.values.lyrics.enabled);
    Settings opt=a;
    auto migrated3=parse("version=3\nplayer.x=1\nplayer.y=2\nplayer.closeToTray=1\n"
        "lyrics.enabled=1\nlyrics.online=0\nlyrics.folder=\n");
    assert(migrated3.status==Load::valid && migrated3.values.look.inlineLyrics && !migrated3.values.look.floating);
    auto migrated4=parse("version=4\nplayer.x=1\nplayer.y=2\nplayer.closeToTray=1\n"
        "lyrics.enabled=1\nlyrics.online=0\nlyrics.folder=\n"
        "overlay.show=1\noverlay.top=1\noverlay.pass=1\nlyrics.inline=1\nlyrics.context=1\n"
        "overlay.x=100\noverlay.y=100\noverlay.width=680\noverlay.height=186\n"
        "theme.preset=0\ntheme.accent=-1\ntheme.family=0\nlyrics.size=28\nlyrics.align=1\nlyrics.spacing=12\n"
        "overlay.opacity=88\nplayer.opacity=100\ntheme.motion=2\ntheme.reduced=0\n");
    assert(migrated4.status==Load::valid && migrated4.values.look.pass && migrated4.values.look.locked && migrated4.values.look.fitToWindow==0);
    auto migrated5=parse("version=5\nplayer.x=1\nplayer.y=2\nplayer.closeToTray=1\n"
        "lyrics.enabled=1\nlyrics.online=0\nlyrics.folder=\n"
        "overlay.show=1\noverlay.top=1\noverlay.pass=0\nlyrics.inline=1\nlyrics.context=1\n"
        "overlay.x=100\noverlay.y=100\noverlay.width=680\noverlay.height=186\n"
        "theme.preset=0\ntheme.accent=-1\ntheme.family=0\nlyrics.size=36\nlyrics.align=1\nlyrics.spacing=12\n"
        "overlay.opacity=64\nplayer.opacity=100\ntheme.motion=2\ntheme.reduced=0\noverlay.lock=1\n");
    assert(migrated5.status==Load::valid && migrated5.values.look.lyricSize==36 && migrated5.values.look.backdrop==64 && !migrated5.values.look.fitToWindow);
    auto migrated6=parse("version=6\nplayer.x=1\nplayer.y=2\nplayer.closeToTray=1\n"
        "lyrics.enabled=1\nlyrics.online=0\nlyrics.folder=\n"
        "overlay.show=1\noverlay.top=1\noverlay.pass=0\nlyrics.inline=1\nlyrics.context=1\n"
        "overlay.x=100\noverlay.y=100\noverlay.width=680\noverlay.height=186\n"
        "theme.preset=0\ntheme.accent=-1\ntheme.family=0\nlyrics.size=44\nlyrics.align=1\nlyrics.spacing=12\n"
        "overlay.opacity=72\nplayer.opacity=80\ntheme.motion=2\ntheme.reduced=0\noverlay.lock=1\nlyrics.fit=1\n");
    assert(migrated6.status==Load::valid && migrated6.values.look.lyricSize==44 && migrated6.values.look.playerOpacity==80 &&
           migrated6.values.look.fitToWindow==1 && migrated6.values.look.bgStyle==1 && migrated6.values.look.lyricGlow==1);
    auto migrated7=parse("version=7\nplayer.x=1\nplayer.y=2\nplayer.closeToTray=1\n"
        "lyrics.enabled=1\nlyrics.online=0\nlyrics.folder=\n"
        "overlay.show=1\noverlay.top=1\noverlay.pass=0\nlyrics.inline=1\nlyrics.context=1\n"
        "overlay.x=100\noverlay.y=100\noverlay.width=680\noverlay.height=186\n"
        "theme.preset=0\ntheme.accent=-1\ntheme.family=0\nlyrics.size=32\nlyrics.align=1\nlyrics.spacing=10\n"
        "overlay.opacity=88\nplayer.opacity=90\ntheme.motion=2\ntheme.reduced=0\noverlay.lock=1\nlyrics.fit=0\n"
        "theme.bgStyle=2\ntheme.bgIntensity=64\ntheme.bgMotion=55\nlyrics.glow=1\nlyrics.glowIntensity=40\n");
    assert(migrated7.status==Load::valid && migrated7.values.look.bgStyle==2 && migrated7.values.look.bgIntensity==64 &&
           migrated7.values.look.immersive==0 && migrated7.values.look.immersiveW==540 && migrated7.values.look.immersiveH==390);
    assert(parse("version=10\nplayer.x=1\nplayer.y=2\n").status==Load::protectedFile);
    for (auto change:{Menu::overlay,Menu::moveLeft,Menu::moveDown,Menu::wider,Menu::taller,Menu::adaptive,Menu::transparent,
                      Menu::larger,Menu::expressive,Menu::reduced,Menu::left,Menu::georgia,Menu::soft,Menu::toggleLock,
                      Menu::fitToWindow,Menu::bgAmbient,Menu::lyricGlowToggle,Menu::immersiveToggle})
        assert(changeAppearance(nullptr,opt,change));
    assert(opt.lyrics.enabled && opt.look.floating && !opt.look.inlineLyrics && opt.look.preset==3 &&
           opt.look.locked==0 && opt.look.fitToWindow==1 && opt.look.bgStyle==2 && opt.look.lyricGlow==0 && opt.look.immersive==1);
    opt.look.lyricSize=144;
    opt.look.backdrop=37;
    opt.look.playerOpacity=0;
    opt.look.bgIntensity=82;
    opt.look.bgMotion=65;
    opt.look.glowIntensity=70;
    opt.look.immersiveX=-900;
    opt.look.immersiveY=120;
    opt.look.immersiveW=780;
    opt.look.immersiveH=520;
    auto v8=serialize(opt);
    opt.look.playerOpacity=20;
    v8[8]='8';
    v8.resize(v8.find("immersive.fullLyrics"));
    assert(parse(v8).status==Load::valid && parse(v8).values==opt);
    opt.look.fullLyrics=1;
    assert(parse(serialize(opt)).values==opt);
    assert(parse(serialize(opt)).values==opt);
    opt.look.playerOpacity=85;
    assert(changeAppearance(nullptr,opt,Menu::lyricGlowToggle) && opt.look.lyricGlow==1);
    assert(changeAppearance(nullptr,opt,Menu::bgSolid) && opt.look.bgStyle==0);
    assert(changeAppearance(nullptr,opt,Menu::bgGradient) && opt.look.bgStyle==1);
    assert(changeAppearance(nullptr,opt,Menu::immersiveToggle) && opt.look.immersive==0);
    Settings badRange=opt; badRange.look.lyricSize=321; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.fitToWindow=2; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.backdrop=101; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.playerOpacity=101; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.bgStyle=3; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.bgIntensity=-1; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.bgMotion=101; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.lyricGlow=2; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.glowIntensity=101; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.immersive=2; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.immersiveW=399; assert(parse(serialize(badRange)).status==Load::corrupt);
    badRange=opt; badRange.look.immersiveH=299; assert(parse(serialize(badRange)).status==Load::corrupt);
    assert(opt.look.left==40 && opt.look.topY==120);
    assert(opt.look.playerOpacity==85 && opt.look.motion==3 && opt.look.reduced && opt.look.family==1);
    assert(parse(serialize(opt)).values==opt);
    Settings invalid=opt;
    invalid.look.spacing=-1;
    assert(parse(serialize(invalid)).status==Load::corrupt);
    invalid=opt; invalid.look.preset=4;
    assert(parse(serialize(invalid)).status==Load::corrupt);
    assert(changeAppearance(nullptr,invalid,Menu::restore));
    assert(!invalid.look.pass && !invalid.look.locked && invalid.look.top && invalid.look.backdrop && invalid.look.w==680);
    assert(changeAppearance(nullptr,invalid,Menu::overlay) && !invalid.lyrics.enabled);
    opt.lyrics={true,true,dir/L"夜空"};
    assert(parse(serialize(opt)).values==opt);
    assert(saveSettings(file,opt));
    std::ofstream(file)<<"broken";
    auto backup=loadSettings(file);
    assert(backup.status==Load::recovered && !backup.values.lyrics.online);
    assert(fs::remove(file) && fs::remove(dir/L"test.ini.bak"));
    assert(serialize(opt).find("lyrics.offset")==std::string::npos);
    auto v2=std::string("version=2\nplayer.x=1\nplayer.y=2\nplayer.closeToTray=1\n"
        "lyrics.enabled=1\nlyrics.online=0\nlyrics.offset=-350\nlyrics.folder=\n");
    auto migrated=parse(v2);
    assert(migrated.status==Load::valid && migrated.values.lyrics.enabled);
    assert(serialize(migrated.values).find("lyrics.offset")==std::string::npos);
    v2.replace(v2.find("-350"),4,"60001");
    assert(parse(v2).status==Load::corrupt);
    for (auto bad:{"","version=1\n","version=1\nplayer.x=999999999999\n",
        "version=1\nplayer.x=0\nplayer.y=-5\nplayer.closeToTray=2\n",
        "version=1\nplayer.x=0\nplayer.x=1\nplayer.y=2\nplayer.closeToTray=1\n"})
        assert(parse(bad).status==Load::corrupt);
    assert(saveSettings(file,a));
    std::ofstream(file)<<"truncated";
    assert(loadSettings(file).status==Load::recovered && loadSettings(file).values==a);
    assert(saveSettings(file,a));
    // Deny delete sharing to force the final rename to fail.
    auto h=CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    assert(h!=INVALID_HANDLE_VALUE);
    assert(!saveSettings(file,b));
    assert(CloseHandle(h));
    assert(loadSettings(file).values==a);
    assert(saveSettings(file,b) && loadSettings(file).values==b);
    std::ofstream(file)<<"version=1\nplayer.x=broken";
    auto recovered=loadSettings(file);
    assert(recovered.status==Load::recovered && recovered.values==a);
    assert(saveSettings(file,recovered.values));
    assert(loadSettings(file).status==Load::valid);
    std::ofstream(file)<<"version=2\nfuture=1\n";
    assert(!saveSettings(file,a) && loadSettings(file).status==Load::protectedFile);
    assert(fs::remove(file));
    assert(loadSettings(file).status==Load::recovered);
    assert(fs::remove(dir/L"test.ini.bak"));
    assert(fs::is_empty(dir) && fs::remove(dir));
}

void transitions() {
    using enum Phase;
    Lifecycle app;
    assert(app.apply(Intent::close,true,true)==tucked);
    assert(app.apply(Intent::lostTray,false,true)==visible);
    assert(app.apply(Intent::hide,false,true)==visible);
    assert(app.apply(Intent::toggle,true,true)==tucked);
    assert(app.apply(Intent::show,true,true)==visible);
    assert(app.apply(Intent::hide,true,false)==tucked);
    assert(app.apply(Intent::quit,true,false)==exiting);
    assert(app.apply(Intent::show,true,false)==exiting);
    assert(Lifecycle{}.apply(Intent::close,false,true)==exiting);
    assert(Lifecycle{}.apply(Intent::close,true,false)==exiting);
    auto a=fit({2300,-500},{-1600,0,0,960},414,209);
    assert(a.x==-414 && a.y==0);
    auto b=fit({-9000,6000},{0,0,1920,1080},621,314);
    assert(b.x==0 && b.y==766);
    auto c=fit({700,800},{-50,-100,150,0},414,209);
    assert(c.x==-50 && c.y==-100);
    auto d=fit({-900,50},{-1600,0,0,960},414,209);
    assert(d.x==-900 && d.y==50);
}

namespace {
bool present{}, versionSupported=true,failOnce{};
unsigned additions{}, removals{};
BOOL WINAPI simulatedShell(DWORD op, NOTIFYICONDATAW* data) {
    assert(data->uCallbackMessage==Tray::callback);
    switch (op) {
    case NIM_MODIFY:
        if (failOnce) {failOnce=false;return FALSE;}
        return present;
    case NIM_ADD:
        if (present) return FALSE;
        ++additions; present=true; return TRUE;
    case NIM_SETVERSION: return versionSupported;
    case NIM_DELETE: ++removals; present=false; return TRUE;
    default: return FALSE;
    }
}
void restart() {
    auto window=reinterpret_cast<HWND>(1);
    auto icon=reinterpret_cast<HICON>(1);
    {
        Tray tray(simulatedShell);
        assert(tray.ensure(window,icon));
        assert(tray.ensure(window,icon) && additions==1);
        failOnce=true;
        assert(tray.ensure(window,icon) && additions==1);
        present=false;
        assert(tray.ensure(window,icon) && additions==2);
        present=false;
        versionSupported=false;
        assert(!tray.ensure(window,icon) && !present && removals==1);
        versionSupported=true;
        assert(tray.ensure(window,icon));
    }
    assert(!present && removals==2);
}
}

int wmain(int argc,wchar_t** argv) {
    if (argc==2) {
        Instance second;
        return second.acquire(argv[1]) ? 1 : 0;
    }
    persistence();
    transitions();
    restart();
    std::wstring name=L"Local\\Waveledge.Test."+std::to_wstring(GetCurrentProcessId());
    {
        Instance first;
        assert(first.acquire(name.c_str()));
        wchar_t exe[MAX_PATH]{};
        assert(GetModuleFileNameW(nullptr,exe,MAX_PATH)<MAX_PATH);
        std::wstring args=L"test "+name;
        STARTUPINFOW startup{};
        startup.cb=sizeof(startup);
        PROCESS_INFORMATION child{};
        assert(CreateProcessW(exe,args.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
                              nullptr,nullptr,&startup,&child));
        winrt::handle process(child.hProcess),thread(child.hThread);
        assert(WaitForSingleObject(process.get(),5000)==WAIT_OBJECT_0);
        DWORD exitCode{};
        assert(GetExitCodeProcess(process.get(),&exitCode) && exitCode==0);
        assert(WaitForSingleObject(first.handle(),0)==WAIT_OBJECT_0);
        assert(WaitForSingleObject(first.handle(),0)==WAIT_TIMEOUT);
    }
    Instance next;
    assert(next.acquire(name.c_str()));
    { // 2.1: Ambient motion no longer follows the interface profile.
        auto home=fs::current_path()/(L"ambient-migration-"+std::to_wstring(GetCurrentProcessId()));
        fs::create_directories(home);
        auto file=home/L"settings.ini";
        Settings old; old.look.motion=0; old.look.bgStyle=2; old.look.bgMotion=55;
        assert(saveSettings(file,old));
        auto loaded=loadSettings(file);
        adoptIndependentAmbientMotion(file,loaded);
        assert(loaded.values.look.bgMotion==0 && loadSettings(file).values.look.bgMotion==0);
        auto chosen=loaded.values; chosen.look.bgMotion=40;
        assert(saveSettings(file,chosen));
        auto again=loadSettings(file);
        adoptIndependentAmbientMotion(file,again);
        assert(again.values.look.bgMotion==40);
        fs::remove(home/L"ambient-motion-2.1");
        chosen.look.motion=2;
        assert(saveSettings(file,chosen));
        auto standard=loadSettings(file);
        adoptIndependentAmbientMotion(file,standard);
        assert(standard.values.look.bgMotion==40);
        fs::remove_all(home);
    }
    puts("PASS settings, replacement failure, backup, lifecycle, geometry, duplicate process and cleanup");
}
