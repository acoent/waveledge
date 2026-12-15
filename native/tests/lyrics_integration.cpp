#include "lyrics_controller.h"
#include "visuals.h"
#include "render.h"
#include "events.h"
#include <atomic>
#include <cassert>
#include <fstream>
#include <semaphore>
#include <thread>
#include <psapi.h>
using namespace wave;
using namespace wave::lyrics;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
void capturePanel(Renderer const&,wchar_t const*);

struct Fixture {
    fs::path dir=fs::current_path()/(L"cues-"+std::to_wstring(GetCurrentProcessId()));
    LyricsOptions options{true,false,dir};
    State s;
    Time now{};
    int64_t stamp{};
    std::counting_semaphore<> ready{0};
    LyricsController controller{[this]{ready.release();}};
    Fixture() {
        assert(fs::create_directory(dir));
        std::ofstream(dir/"Orbit.lrc")<<"[00:00]Signal in the dark\n"
            "[00:02]<00:02>🌙 Café <00:03>夜空 <00:04>above the bay\n"
            "[00:05]Morning on the water\n[00:07]Waves along the shore\n";
        std::ofstream(dir/"Paper.txt")<<"One open window\nBlue shadows on the wall\n"
            "Clouds in the garden\nA quiet afternoon\n";
        s.session=9; s.track=2; s.title=L"Orbit"; s.artist=L"Waveledge Ensemble";
        s.caps={true,true,true,true,true,true,true};
        s.audio={L"test",.6f,false}; s.shuffle=false;
        sample(3.25);
    }
    void sample(double value,Status status=Status::playing,double speed=1) {
        s.observeStatus(status);
        s.observeTimeline(Sample{value,180,++stamp,now},speed,now);
    }
    void sync(bool visible=true) { controller.update(s,options,now,visible); }
    void load() {
        sync();
        assert(ready.try_acquire_for(4s));
        sync();
    }
    ~Fixture() {
        controller.shutdown();
        assert(fs::remove(dir/"Orbit.lrc") && fs::remove(dir/"Paper.txt") && fs::remove(dir));
    }
};

void syncTest() {
    Fixture f;
    auto& c=f.controller;
    auto& p=c.panel;
    f.sync(false);
    assert(!c.delay && p.current.empty() && !f.ready.try_acquire());
    f.load();
    assert(p.previous==L"Signal in the dark" && p.next==L"Morning on the water");
    assert(p.current.substr(p.start,p.length)==L"夜空" && p.start==8 && c.delay==750u);
    Renderer renderer;
    assert(renderer.draw(nullptr,f.s,{},f.now,&p));
    capturePanel(renderer,L"words.png");
    f.s.observeStatus(Status::paused);
    f.s.observeTimeline({},1,f.now);
    f.now+=10s;
    f.sync();
    assert(!c.delay && p.current.substr(p.start,p.length)==L"夜空");
    f.s.observeStatus(Status::playing);
    f.s.observeTimeline({},1,f.now);
    f.now+=750ms;
    f.sync();
    assert(p.current.substr(p.start,p.length)==L"above the bay");
    f.sample(6); f.sync();
    assert(!p.length && p.current==L"Morning on the water");
    f.sample(1.9,Status::playing,2); f.sync();
    assert(c.delay==50u);
    c.adjust(f.s,100); f.sync();
    assert(p.current.substr(p.start,p.length)==L"🌙 Café");
    f.sample(0); f.sync();
    assert(p.current==L"Signal in the dark" && p.offset==100);
    f.sync(false);
    f.now+=5s; f.sync();
    assert(p.current==L"Morning on the water");
    assert(!f.ready.try_acquire());
    f.s.changeTrack(); f.sync();
    assert(p.current==L"Waiting for track…" && p.offset==0);
    f.s.title=L"Paper"; f.sample(0,Status::paused); f.load();
    assert(!p.length && !c.delay && p.current==L"Blue shadows on the wall");
    assert(renderer.draw(nullptr,f.s,{},f.now,&p));
    capturePanel(renderer,L"plain.png");
    c.scroll(1); f.sync();
    assert(p.next==L"A quiet afternoon");
    c.scroll(1); f.sync();
    assert(p.current==L"A quiet afternoon" && p.next.empty());
    for (int i=0;i<4;++i) c.scroll(-1);
    f.sync();
    assert(p.previous.empty() && p.current==L"One open window");
    f.s.changeTrack(); f.s.title=L"Orbit"; f.s.artist=L"Waveledge Ensemble"; f.load();
    assert(!c.delay && p.current==L"Waiting for playback time…");
    f.sample(3.25); f.load();
    for (int i=0;i<500;++i) {
        f.options.enabled=false; f.sync();
        assert(p.current.empty() && !c.delay);
        ++f.s.session;
        f.options.enabled=true; f.load();
        assert(p.current.substr(p.start,p.length)==L"夜空");
    }
}

void presentationTest() {
    Fixture f;
    auto& c=f.controller;
    auto& p=c.panel;
    std::ofstream(f.dir/"Orbit.lrc")<<
        "[offset:+20]\n[00:06]<00:06>A<00:06.035>B<00:06.070>C<00:06.100>\n"
        "[00:07]Second\n[00:08]\n[00:08.2]Third\n[00:10]\n[00:12]\n"
        "[00:15]<00:15>Final<00:16>\n";
    f.sample(0); f.load();
    assert(p.current==L"♪" && p.next==L"ABC");
    f.sample(5.98); f.sync();
    assert(p.current==L"ABC" && p.start==0 && p.length==1 && c.delay==35u);
    f.now+=75ms; f.sync(); // Deliberately miss B, catch up to C with no replay.
    assert(p.start==2 && p.length==1 && c.delay==25u);
    f.sample(6.02); f.sync(); // backwards correction
    assert(p.start==1 && p.length==1);
    f.sample(6.1); f.sync();
    assert(p.current==L"ABC" && !p.length && p.next==L"Second");
    f.sample(8.05); f.sync();
    assert(p.current==L"Second" && p.previous==L"ABC" && p.next==L"Third");
    for (auto position:{10.,12.1,14.97}) {
        f.sample(position); f.sync();
        assert(p.current==L"♪" && p.previous==L"Third" && p.next==L"Final");
    }
    f.sample(16); f.sync();
    assert(p.current==L"♪" && p.previous==L"Final");
    f.sample(180); f.sync();
    assert(p.current.empty() && !c.delay);
    f.sample(5.88); c.adjust(f.s,100); f.sync();
    assert(p.offset==100 && p.start==0 && p.length==1); // +20 tag and +100 manual
    f.sample(5.88,Status::paused); f.sync();
    assert(p.offset==100 && !c.delay);
    f.sample(6.9); f.sync();
    assert(p.offset==100 && p.current==L"Second");
    Properties prior{1,f.s.title,f.s.artist};
    auto savedVerses=p.verses;
    auto savedLine=p.current;
    f.s.metadataPending=true; f.sync();
    assert(savedVerses && savedVerses==p.verses && !p.message && savedLine==p.current);
    assert(!enabled(f.s,seek));
    acceptProperties(f.s,prior,{2,L"Orbit",L"Waveledge Ensemble"});
    f.s.cover=std::make_shared<Cover>();
    f.sync();
    assert(p.offset==100 && !f.ready.try_acquire());
    assert(dispatch(f.s,intent(f.s,previous,1),[](Request){return true;},[]{return false;}));
    f.sync();
    f.sample(0); f.load();
    assert(p.offset==100 && !f.s.navigating);
    c.adjust(f.s,0); f.sync();
    assert(p.offset==0 && c.delay==5980u);
    c.adjust(f.s,-100); f.sync();
    assert(p.offset==-100 && c.delay==6080u);
    ++f.s.session; f.load();
    assert(p.offset==0 && c.delay==5980u);
    c.adjust(f.s,200);
    acceptProperties(f.s,prior,{3,L"Paper",L"Waveledge Ensemble"});
    f.load();
    assert(p.offset==0 && p.label.starts_with(L"PLAIN"));
    puts("PASS gap policy, track offsets, 35 ms cues, 75 ms late wake and backwards correction");
}

// An obsolete provider that deliberately returns a success after cancellation.
struct Delayed : ILyricsProvider {
    std::atomic<int> calls{},stopped{};
    std::counting_semaphore<> entered{0};
    std::string_view name() const noexcept override {return "delayed";}
    ProviderKind kind() const noexcept override {return ProviderKind::lrclib;}
    bool is_online() const noexcept override {return true;}
    LyricsResult fetch(LyricsRequest const& q,std::stop_token stop) override {
        ++calls;
        if (q.track.title=="Old") {
            entered.release();
            std::binary_semaphore cancelled{0};
            std::stop_callback wake(stop,[&]{cancelled.release();});
            assert(cancelled.try_acquire_for(4s));
            ++stopped;
        }
        LyricsResult result;
        result.status=LyricsStatus::synced;
        result.provider=kind();
        result.document=std::make_shared<const LyricsDocument>(parse_lrc("[00:00]"+q.track.title).document);
        if (q.track.title=="Conflict") result.status=LyricsStatus::ambiguous;
        if (q.track.title=="Solo") result.status=LyricsStatus::instrumental;
        if (q.track.title=="Fail") throw std::runtime_error("synthetic");
        return result;
    }
};

struct HttpMock : IHttpTransport {
    std::atomic<int> calls{};
    HttpResponse get(HttpRequest const& request,std::stop_token) override {
        ++calls;
        HttpResponse r;
        r.status_code=200;
        r.body=R"({"trackName":"Orbit","artistName":"Waveledge Ensemble","duration":180,"syncedLyrics":"[00:00]From mock"})";
        if (request.url.find("/api/search")!=std::string::npos) r.body="["+r.body+"]";
        return r;
    }
};

void onlineTest() {
    Fixture f;
    auto mock=std::make_shared<HttpMock>();
    LyricsController c([&]{f.ready.release();},
        {std::make_shared<LocalLyricsProvider>(),std::make_shared<LrcLibProvider>(LrcLibConfig{},mock)});
    auto load=[&] {
        c.update(f.s,f.options,{},true);
        assert(f.ready.try_acquire_for(4s));
        c.update(f.s,f.options,{},true);
    };
    Settings fresh;
    fresh.look.immersive=1;
    fresh.lyrics.online=true; // Prior consent alone cannot override the disabled master.
    assert(!needsLyrics(fresh,true));
    c.update(f.s,fresh.lyrics,{},true);
    assert(c.panel.current.empty() && !mock->calls);
    fresh={}; fresh.lyrics.enabled=true;
    c.update(f.s,fresh.lyrics,{},true);
    assert(c.panel.current.find(L"Settings → Lyrics")!=std::wstring::npos &&
           c.panel.current.find(L"online lookup")!=std::wstring::npos && !mock->calls);
    f.options.online=true;
    load();
    assert(!mock->calls && c.panel.length);
    f.options.directory.clear();
    load();
    assert(mock->calls==1 && c.panel.current==L"From mock");
    Settings presentation;
    presentation.lyrics=f.options;
    presentation.look.floating=1;
    auto same=c.panel;
    c.update(f.s,f.options,{},needsLyrics(presentation,false));
    assert(c.panel==same && mock->calls==1);
    presentation.look.floating=0;
    c.update(f.s,f.options,{},needsLyrics(presentation,false));
    assert(!c.delay && c.panel.current.empty());
    c.update(f.s,f.options,{},needsLyrics(presentation,true));
    assert(c.panel==same && mock->calls==1);
    for (unsigned i=0;i<100;++i) {
        ++f.s.generation;
        f.s.cover=std::make_shared<Cover>();
        c.update(f.s,f.options,{},true);
    }
    assert(mock->calls==1 && !f.ready.try_acquire());
    f.s.changeTrack(); f.s.title=L"Different"; f.s.artist=L"Waveledge Ensemble";
    load();
    assert(c.panel.current==L"Lyrics unavailable");
    f.options.online=false;
    f.options.directory=f.dir;
    f.s.title=L"Orbit"; f.sample(1);
    load();
    assert(c.panel.current==L"Signal in the dark");
}

void transitions() {
    auto mock=std::make_shared<Delayed>();
    std::counting_semaphore<> ready{0};
    State s;
    s.session=1; s.artist=L"A";
    s.clock.update(Sample{1,90,1,{}},Status::paused,1,{});
    LyricsOptions opts{true,false};
    LyricsController c([&]{ready.release();},{mock});
    auto set=[&](std::wstring name) {
        ++s.track; s.title=name; c.update(s,opts,{},true);
    };
    set(L"Old");
    assert(!mock->calls);
    opts.online=true;
    for (int i=0;i<50;++i) {
        set(L"Old");
        assert(mock->entered.try_acquire_for(4s));
        c.adjust(s,100);
        c.update(s,opts,{},true);
        assert(c.panel.offset==100);
        if (i%2) ++s.session;
        set(L"New");
        assert(ready.try_acquire_for(4s));
        c.update(s,opts,{},true);
        assert(c.panel.offset==0 && c.panel.current==L"New");
    }
    for (auto name:{L"Conflict",L"Solo",L"Fail"}) {
        set(name);
        assert(ready.try_acquire_for(4s));
        c.update(s,opts,{},true);
        assert(c.panel.current==(s.title==L"Conflict"?L"Multiple possible matches":
            s.title==L"Solo"?L"Instrumental":L"Lyrics provider error"));
    }
    for (int i=0;i<3;++i) {
        opts.enabled=opts.online=true;
        set(L"Old");
        assert(mock->entered.try_acquire_for(4s));
        if (i==0) opts.online=false;
        if (i==1) opts.enabled=false;
        if (i==2) c.shutdown();
        else c.update(s,opts,{},true);
    }
    assert(mock->stopped==53 && !ready.try_acquire());
}

void measure(std::string_view mode) {
    Fixture f;
    Renderer r;
    f.options.enabled=mode!="off";
    if (mode=="idle") f.options.directory.clear();
    f.sample(0);
    if (mode=="active") f.load();
    else f.sync();
    unsigned frames=0;
    auto draw=[&]{
        assert(r.draw(nullptr,f.s,{},f.now,f.options.enabled?&f.controller.panel:nullptr));
        ++frames;
    };
    draw();
    auto cpu=[] {
        FILETIME start,end,k,u;
        assert(GetProcessTimes(GetCurrentProcess(),&start,&end,&k,&u));
        return (uint64_t(k.dwHighDateTime)+u.dwHighDateTime)*4294967296ull+k.dwLowDateTime+u.dwLowDateTime;
    };
    auto start=Clock::now();
    auto before=cpu();
    Time progress=Time{}+688ms;
    auto cue=Time::max();
    auto schedule=[&] {
        cue=f.controller.delay?f.now+std::chrono::milliseconds(*f.controller.delay):Time::max();
    };
    schedule();
    while (std::min(progress,cue)<Time{}+8s) {
        auto due=std::min(progress,cue);
        std::this_thread::sleep_until(start+due.time_since_epoch());
        f.now=Time{}+(Clock::now()-start);
        if (f.now>=progress) progress+=688ms;
        if (f.now>=cue) {f.sync(); schedule();}
        draw();
    }
    std::this_thread::sleep_until(start+8s);
    auto ticks=cpu()-before;
    PROCESS_MEMORY_COUNTERS_EX mem{};
    assert(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem)));
    printf("%s private=%zu ws=%zu CPUms=%.2f frames=%u\n",mode.data(),mem.PrivateUsage,
        mem.WorkingSetSize,ticks/10000.,frames);
}

int main(int argc,char** argv) {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    if (argc==2) measure(argv[1]);
    else {
        presentationTest();
        syncTest();
        onlineTest();
        transitions();
        DWORD before{},after{};
        assert(GetProcessHandleCount(GetCurrentProcess(),&before));
        for (int i=0;i<30;++i) { Fixture f; f.load(); }
        assert(GetProcessHandleCount(GetCurrentProcess(),&after));
        printf("30 controller lifetimes handles %lu -> %lu\n",before,after);
        assert(after<=before+2);
        puts("PASS lyrics integration, Unicode, clock, activation, stale responses and shutdown");
    }
    winrt::uninit_apartment();
}
