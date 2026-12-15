#include "model.h"
#include <cassert>
#include <cstdio>
using namespace wave;
using namespace std::chrono_literals;

int main() {
    PlaybackClock coarse;
    Time base{};
    coarse.update(Sample{10,60,1,base},Status::playing,1,base);
    for (int i=1;i<=9;++i) {
        auto time=base+100ms*i;
        coarse.update(Sample{10,60,1+i,time},Status::playing,1,time);
        assert(std::abs(coarse.position(time)-(10+i*.1))<1e-8 && coarse.stamp()==1+i);
    }
    coarse.update(Sample{10,60,12,base+950ms},Status::playing,1,base+950ms,true);
    assert(coarse.position(base+950ms)==10);
    State s;
    auto& c = s.clock;
    Time t{};
    assert(!c.available() && !c.moving(t));
    Sample attached{15,60,10000000,t};
    assert(initialAnchor(attached,30000000,Status::playing,1)==t-2s);
    assert(initialAnchor(attached,30000000,Status::paused,1)==t);
    assert(initialAnchor(attached,900000000,Status::playing,1)==t);
    c.update(Sample{999,60,1,t},Status::playing,1,t);
    assert(!c.available());
    c.update(Sample{10,60,10,t},Status::playing,1.5,t);
    assert(c.position(t+2s)==13 && c.moving(t));
    c.update(Sample{10,60,10,t},Status::paused,1,t+2s);
    assert(c.position(t+8s)==13 && !c.moving(t+8s));
    c.update({},Status::playing,1,t+8s);
    assert(c.position(t+9s)==14);
    c.update(Sample{6,60,11,t+9s},Status::playing,1,t+9s);
    assert(c.position(t+9s)==6); // fresh eight-second correction
    c.update(Sample{50,60,9,t+10s},Status::changing,0,t+10s);
    assert(c.position(t+11s)==8);
    assert(c.position(t+100s)==60 && !c.moving(t+100s));
    auto cover = std::make_shared<Cover>();
    assert(s.attach(0, cover));
    s.title = L"previous";
    s.reset(Status::empty);
    assert(!s.cover && s.title.empty() && !c.available() && !s.attach(0,cover));
    c.update(Sample{-2,0,0,t},Status::playing,1,t);
    assert(c.position(t)==0 && !c.moving(t));
    c.update(Sample{20,0,0,t+1s},Status::playing,1,t+1s);
    assert(c.position(t+2s)==21);
    c.update(Sample{20,0,0,t+2s},Status::playing,1,t+2s);
    assert(c.position(t+3s)==22);
    c.update(Sample{5,60,42,t+4s},Status::playing,1,t+4s);
    c.update(Sample{37,60,42,t+5s},Status::playing,1,t+5s);
    assert(c.position(t+6s)==38);
    c.update(Sample{37,60,42,t+6s},Status::playing,1,t+6s);
    assert(c.position(t+7s)==39);
    puts("PASS playback clock, discontinuities, state reset and stale artwork");
}
