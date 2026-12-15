#include "render.h"
#include <cassert>
#include <cstdio>

int main() {
    using namespace wave;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    {
        Renderer r;
        State s;
        Pending ui;
        auto check = [&] {
            assert(r.draw(nullptr,s,ui,Time{}));
            assert(r.hasInk());
        };
        check(); // no player
        s.session = 10;
        s.caps = {true,true,true,true,true,true,true};
        s.status = Status::playing;
        s.title = L"Test";
        check(); // unknown shuffle, no audio
        s.end = 1000000000;
        s.clock.update(Sample{10,100,1,Time{}},s.status,1,Time{});
        s.audio = {L"test",.2f,false};
        s.shuffle = false;
        check();
        for (auto area:areas) {
            assert(enabled(s,area.action));
            assert(area.contains(area.x+1,area.y+1));
            ui.submitted(intent(s,area.action,1+size_t(area.action),.9));
        }
        check(); // preview both sliders and pending buttons
        s.completed = size_t(Action::count);
        s.failed = s.completed;
        s.audio.muted = true;
        s.shuffle = true;
        s.status = Status::paused;
        check();
        r.discard();
        s.reset(Status::unavailable);
        check();
    }
    winrt::uninit_apartment();
    puts("PASS six WIC control renders including no session, unavailable, pending, rejected and device reset");
}
