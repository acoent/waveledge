// Diagnostic executable only. No live media, input, desktop sampling or global tracing.
#include "render.h"
#include <cassert>
#include <charconv>
#include <cstdio>
#include <psapi.h>
#include <thread>
using namespace wave;
using namespace std::chrono_literals;
void cycle(int,bool);
void renderCycle(State&,Pending&,Renderer*,bool);
State example();
void captures();
void commandStress();
void concurrency();
void clearCycle();
void releaseProbe(int);

struct Profile {
    size_t allocated{}, committed{}, busy{}, blocks{}, large{}, mainCommitted{},mainAllocated{};
    DWORD heaps{}, walked{};
};

// No allocations, logging or calls to other heaps while holding a heap lock.
Profile profile() {
    Profile p;
    HANDLE heaps[256]{};
    p.heaps=GetProcessHeaps(DWORD(std::size(heaps)),heaps);
    assert(p.heaps && p.heaps<=std::size(heaps));
    for (DWORD i=0;i<p.heaps;++i) {
        HEAP_SUMMARY h{sizeof(h)};
        if (!HeapSummary(heaps[i],0,&h)) continue;
        p.allocated+=h.cbAllocated;
        p.committed+=h.cbCommitted;
        if (heaps[i]==GetProcessHeap()) {
            p.mainCommitted=h.cbCommitted;
            p.mainAllocated=h.cbAllocated;
        }
        if (!HeapLock(heaps[i])) continue;
        PROCESS_HEAP_ENTRY e{};
        while (HeapWalk(heaps[i],&e)) {
            if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY) {
                ++p.blocks;
                p.busy+=e.cbData;
                if (e.cbData>=128*1024) p.large+=e.cbData;
            }
        }
        bool complete=GetLastError()==ERROR_NO_MORE_ITEMS;
        HeapUnlock(heaps[i]);
        if (complete) ++p.walked;
    }
    return p;
}

void sample(int n,const char* phase) {
    auto p=profile();
    auto proc=GetCurrentProcess();
    PROCESS_MEMORY_COUNTERS_EX m{};
    DWORD handles{};
    assert(GetProcessHandleCount(proc,&handles));
    assert(GetProcessMemoryInfo(proc,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof(m)));
    printf("%d,%s,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%zu,%lu,%lu,%lu,%lu,%lu\n",
        n,phase,m.PrivateUsage,m.WorkingSetSize,p.allocated,p.committed,p.mainAllocated,p.mainCommitted,
        p.busy,p.blocks,p.large,p.heaps,p.walked,handles,GetGuiResources(proc,GR_GDIOBJECTS),
        GetGuiResources(proc,GR_USEROBJECTS));
    fflush(stdout);
}
int main(int argc,char** argv) {
    if (argc!=3) return 2;
    std::string_view mode=argv[1],length=argv[2];
    int total{};
    auto last=length.data()+length.size();
    auto result=std::from_chars(length.data(),last,total);
    if (result.ec!=std::errc{} || result.ptr!=last || total<200 || total>50000) return 2;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    if (mode=="full") {
        captures();
        commandStress();
        concurrency();
    }
    std::optional<Renderer> shared;
    if (mode=="reuse") shared.emplace();
    auto run=[&](int i) {
        if (mode=="full" || mode=="host") cycle(i,mode=="full");
        else if (mode=="render" || mode=="reuse" || mode=="noReadback") {
            State s=example();
            Pending ui;
            renderCycle(s,ui,shared?&*shared:nullptr,mode!="noReadback");
        } else if (mode=="clear") {
            clearCycle();
        } else if (mode=="noArt") {
            Renderer r;
            auto s=example();
            for (int j=0;j<12;++j) {
                if (j%3==0) r.discard();
                assert(r.draw(nullptr,s,{},Time{}));
            }
        } else if (mode=="wic") {
            for (int j=0;j<4;++j) {
                auto f=winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
                winrt::com_ptr<IWICBitmap> bitmap;
                winrt::check_hresult(f->CreateBitmap(width,height,GUID_WICPixelFormat32bppPBGRA,
                                               WICBitmapCacheOnLoad,bitmap.put()));
                winrt::com_ptr<IWICBitmapLock> lock;
                winrt::check_hresult(bitmap->Lock(nullptr,WICBitmapLockWrite,lock.put()));
                UINT bytes{};
                BYTE* ptr{};
                winrt::check_hresult(lock->GetDataPointer(&bytes,&ptr));
                memset(ptr,0,bytes);
            }
        } else if (mode=="formats") {
            Renderer renderer;
        } else if (mode=="buffers") {
            std::vector<uint8_t> cover(Cover::size*Cover::size*4,255);
            for (int j=0;j<12;++j) {
                std::vector<uint32_t> copy(263*30,cover[0]);
                assert(copy.back()==255);
            }
        } else std::abort();
    };
    puts("cycle,phase,private,ws,allocated,committed,main_alloc,main_commit,busy,blocks,large,heaps,walked,handles,gdi,user");
    for (int i=0;i<20;++i) run(i);
    sample(0,"warm");
    for (int i=1;i<=total;++i) {
        run(i);
        if (i%200==0 || i==total) sample(i,"running");
    }
    if (mode=="render") {
        releaseProbe(total);
        sample(total,"released");
    }
    shared.reset();
    sample(total,"destroyed");
    std::this_thread::sleep_for(2s);
    sample(total,"idle");
    winrt::uninit_apartment();
    sample(total,"uninit");
    // Causal check after the normal run, confined to this disposable process.
    HEAP_OPTIMIZE_RESOURCES_INFORMATION opt{HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION,0};
    if (mode=="render" && HeapSetInformation(GetProcessHeap(),HeapOptimizeResources,&opt,sizeof(opt)))
        sample(total,"mainTrim");
    if (HeapSetInformation(nullptr,HeapOptimizeResources,&opt,sizeof(opt))) sample(total,"trim");
    return 0;
}
