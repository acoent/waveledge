#include "access.h"
#include "events.h"
#include "render.h"
#include "settings.h"
#include "lifecycle.h"
#include <cassert>
#include <cstdio>
#include <psapi.h>
#include <thread>
#include <barrier>
#include <fstream>

using namespace wave;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
using winrt::check_hresult;
#ifdef WAVE_PROFILE
void sample(int,const char*);
#endif

namespace wave {
struct RenderCapture {
#ifdef WAVE_PROFILE
    // Exercise the same WIC target without laying out text or uploading art.
    static void clears(Renderer& r) {
        for (int i=0;i<12;++i) {
            if (i%3==0) r.discard();
            r.prepare(nullptr);
            r.target->BeginDraw();
            r.target->Clear(D2D1::ColorF(0x151923));
            check_hresult(r.target->EndDraw());
        }
    }
    static void checkDiscard(Renderer& r) {
        assert(!r.buffer && !r.target && !r.image && !r.cached);
    }
#endif
    static void save(Renderer const& r,wchar_t const* name) {
        auto f=winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
        winrt::com_ptr<IWICStream> stream;
        check_hresult(f->CreateStream(stream.put()));
        check_hresult(stream->InitializeFromFilename(name,GENERIC_WRITE));
        winrt::com_ptr<IWICBitmapEncoder> encoder;
        check_hresult(f->CreateEncoder(GUID_ContainerFormatPng,nullptr,encoder.put()));
        check_hresult(encoder->Initialize(stream.get(),WICBitmapEncoderNoCache));
        winrt::com_ptr<IWICBitmapFrameEncode> frame;
        check_hresult(encoder->CreateNewFrame(frame.put(),nullptr));
        check_hresult(frame->Initialize(nullptr));
        UINT w{},h{};
        check_hresult(r.buffer->GetSize(&w,&h));
        check_hresult(frame->SetSize(w,h));
        auto format=GUID_WICPixelFormat32bppBGRA;
        check_hresult(frame->SetPixelFormat(&format));
        winrt::com_ptr<IWICBitmapSource> source;
        check_hresult(WICConvertBitmapSource(format,r.buffer.get(),source.put()));
        check_hresult(frame->WriteSource(source.get(),nullptr));
        check_hresult(frame->Commit());
        check_hresult(encoder->Commit());
    }
};
}

State example() {
    State s;
    s.session=1;
    s.track=1;
    s.status=Status::playing;
    s.caps={true,true,true,true,true,true,true};
    s.start=50000000;
    s.end=2150000000;
    s.clock.update(Sample{80,210,1,Time{}},s.status,1,Time{});
    s.shuffle=true;
    s.audio={L"test",.62f,false};
    s.title=L"Northern Lights";
    s.artist=L"Waveledge Ensemble";
    return s;
}

void captures() {
    Renderer r;
    auto s=example();
    Pending ui;
    assert(r.draw(nullptr,s,ui,Time{}));
    RenderCapture::save(r,L"playing.png");
    ui.focus=3;
    ui.submitted(intent(s,seek,1,.74));
    s.title=L"Crème brûlée · Καλημέρα · 月光 · A long song title";
    assert(r.draw(nullptr,s,ui,Time{}));
    RenderCapture::save(r,L"pending.png");
    s.reset(Status::empty);
    assert(r.draw(nullptr,s,{},Time{}));
    RenderCapture::save(r,L"waiting.png");
}

void commandStress() {
    auto s=example();
    Queue queue;
    unsigned sent{};
    for (unsigned i=0;i<10000;i++) {
        ++s.session;
        for (int j=0;j<12;j++)
            assert(queue.push(intent(s,j%2?play:shuffle,i*12+j+1)));
        while (auto c=queue.pop()) {
            Request r{};
            int reads{};
            auto send=[&](Request req){r=req;assert(++sent==c->ticket);return true;};
            auto observe=[&] {
                if (++reads==4) {
                    if (r.action==play) s.status=r.desired?Status::playing:Status::paused;
                    else s.shuffle=r.desired;
                }
                return reads<=4;
            };
            assert(dispatch(s,*c,send,observe));
            complete(s,*c,true);
        }
        assert(s.status==Status::playing && s.shuffle==true);
        auto old=intent(s,seek,0,.5);
        s.changeTrack();
        assert(!old.targets(s));
        s.clock.update(Sample{0,210,i+2,Time{}},s.status,1,Time{});
    }
    PlaybackClock clock;
    clock.update(Sample{0,0,1,Time{}},Status::playing,1.25,Time{});
    for (int i=1;i<=604800;++i) {
        auto t=Time{}+std::chrono::seconds(i);
        clock.update({},Status::playing,1.25,t);
        assert(clock.position(t)==i*1.25);
    }
}

void concurrency() {
    auto inbox=std::make_shared<Inbox>();
    Signals events(inbox);
    std::barrier gate(3);
    auto cover=std::make_shared<Cover>();
    auto producer=[&](bool image) {
        for (uint64_t n=2;n<=10001;++n) {
            gate.arrive_and_wait();
            if (image) {
                events.deliver(events.artwork,Artwork{n,cover});
                events.deliver(events.artwork,Artwork{n-1,{}});
            } else {
                events.deliver(events.properties,Properties{n,L"current"});
                events.deliver(events.properties,Properties{n-1,L"stale"});
            }
            events.signal(true,n-1);
            gate.arrive_and_wait();
        }
    };
    std::jthread a(producer,true),b(producer,false);
    for (uint64_t n=2;n<=10001;++n) {
        events.binding=n;
        events.signal(true,n);
        gate.arrive_and_wait();
        gate.arrive_and_wait();
        assert(events.revision==n && events.properties->revision==n && events.properties->title==L"current");
        assert(events.artwork->revision==n && events.artwork->pixels==cover);
    }
}

#ifdef WAVE_PROFILE
void clearCycle() {
    Renderer r;
    RenderCapture::clears(r);
}

void releaseProbe(int n) {
    // Keep the factory and layouts until after the target-specific objects.
    State s=example();
    Renderer r;
    sample(n,"formats");
    auto cover=std::make_shared<Cover>();
    cover->bgra.resize(Cover::size*Cover::size*4,255);
    std::weak_ptr<Cover> observer=cover;
    s.cover=cover;
    sample(n,"cover");
    assert(r.draw(nullptr,s,{},Time{}));
    cover.reset();
    s.cover.reset();
    assert(!observer.expired());
    sample(n,"drawn");
    r.discard();
    RenderCapture::checkDiscard(r);
    assert(observer.expired());
    sample(n,"discard");
}
#endif

void renderCycle(State& s, Pending& ui, Renderer* reuse=nullptr, bool readback=true) {
    std::optional<Renderer> local;
    Renderer& renderer = reuse ? *reuse : local.emplace();
    auto cover=std::make_shared<Cover>();
    cover->bgra.resize(Cover::size*Cover::size*4,255);
    s.cover=cover;
    for (int i=0;i<12;++i) {
        if (!reuse && i%3==0) renderer.discard();
        ui.focus=i%children+1;
        assert(renderer.draw(nullptr,s,ui,Time{}+std::chrono::seconds(i)) && (!readback || renderer.hasInk()));
    }
    if (!reuse) renderer.discard();
    assert(cover.use_count()==(reuse ? 3 : 2));
}

void cycle(int n,bool graphics=true) {
    auto inbox=std::make_shared<Inbox>();
    Signals events(inbox);
    std::jthread worker([&](std::stop_token stop){
        while (!stop.stop_requested()) events.next(stop,Time::max());
    });
    auto hwnd=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,L"STATIC",L"",WS_POPUP,
        -30000,-30000,width,height,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(hwnd && !IsWindowVisible(hwnd));
    auto s=example();
    Pending ui;
    winrt::com_ptr<Accessible> provider;
    provider.attach(new Accessible(hwnd,s,ui));
    long size{};
    assert(provider->get_accChildCount(&size)==S_OK && size==children);
    for (int i=1;i<=children;++i) {
        VARIANT v{},role{};
        v.vt=VT_I4; v.lVal=i;
        BSTR name{};
        assert(provider->get_accName(v,&name)==S_OK && SysStringLen(name)>0);
        SysFreeString(name);
        assert(provider->get_accRole(v,&role)==S_OK);
        assert((role.lVal==ROLE_SYSTEM_SLIDER)==(i==1 || i==7));
        assert(provider->accDoDefaultAction(v)==E_INVALIDARG);
        assert(tab(s,i,false)==i%children+1);
    }
    assert(tab(s,1,true)==children);
    assert(adjust(.5,.05,-1)==.45 && adjust(.99,.05,1)==1.);
    assert(tab(s,1,false)==2);
    s.caps.previous=false;
    assert(tab(s,2,false)==4);
    if (graphics) renderCycle(s,ui);
    provider->disconnect();
    assert(provider->get_accChildCount(&size)==S_OK && size==0);
    assert(DestroyWindow(hwnd));
    worker.request_stop();
    inbox->close();
    worker.join();
    assert(inbox.use_count()==2);
    if (n%10==0) {
        auto dir=fs::current_path()/(L"stress-"+std::to_wstring(GetCurrentProcessId()));
        assert(fs::create_directory(dir));
        auto file=dir/L"player.ini";
        Settings settings{n,-n,false};
        assert(saveSettings(file,settings));
        std::ofstream(file)<<"broken";
        auto config=loadSettings(file);
        assert(config.status==Load::recovered && config.values==settings);
        assert(fs::remove(file) && fs::remove(dir/L"player.ini.bak") && fs::remove(dir));
    }
}

#ifdef WAVE_INTEGRATION
void capturePanel(Renderer const& r,wchar_t const* name) { RenderCapture::save(r,name); }
#elif !defined(WAVE_PROFILE)
struct Counts {
    DWORD handles,gdi,user;
};
Counts sample(int n) {
    PROCESS_MEMORY_COUNTERS_EX mem{};
    HANDLE process=GetCurrentProcess();
    assert(GetProcessMemoryInfo(process,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem)));
    Counts c{};
    assert(GetProcessHandleCount(process,&c.handles));
    c.user=GetGuiResources(process,GR_USEROBJECTS);
    c.gdi=GetGuiResources(process,GR_GDIOBJECTS);
    printf("cycles=%d private=%zu ws=%zu handles=%lu gdi=%lu user=%lu\n",n,mem.PrivateUsage,
           mem.WorkingSetSize,c.handles,c.gdi,c.user);
    fflush(stdout);
    return c;
}
int main() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    captures();
    commandStress();
    concurrency();
    for (int i=0;i<20;++i) cycle(i);
    auto warm=sample(0);
    for (int i=1;i<=2000;++i) {
        cycle(i);
        if(i%200==0) sample(i);
    }
    std::this_thread::sleep_for(2s);
    auto end=sample(2000);
    assert(end.user<=warm.user && end.gdi<=warm.gdi && end.handles<=warm.handles+2);
    winrt::uninit_apartment();
    puts("PASS command, clock, concurrent delivery, window, renderer, accessibility, settings and shutdown stress");
}
#endif
