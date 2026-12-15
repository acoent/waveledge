#include "events.h"
#include "audio.h"
#include "layout.h"
#include <cassert>
#include <cstdio>
#include <thread>
#include <latch>

using namespace wave;
using namespace std::chrono_literals;

namespace {
State ready() {
    State s;
    s.session=1;
    s.track=7;
    s.status=Status::playing;
    s.caps={true,true,true,true,true,true,true};
    s.shuffle=false;
    s.audio={L"one",.6f,false};
    s.start=50000000;
    s.end=1050000000;
    s.clock.update(Sample{15,100,1,Time{}},s.status,1,Time{});
    return s;
}

void availability() {
    auto s=ready();
    assert(s.title.empty() && !s.cover && enabled(s,play) && enabled(s,next));
    assert(enabled(s,shuffle) && !*s.shuffle);
    s.shuffle.reset();
    assert(!enabled(s,shuffle));
    s.shuffle=true;
    s.caps.shuffle=false;
    assert(!enabled(s,shuffle));
    s.observeStatus(Status::changing);
    assert(s.status==Status::playing && s.transitional);
    s.observeStatus(Status::paused);
    assert(!s.transitional && s.status==Status::paused);
    s.caps={};
    assert(!enabled(s,play) && !enabled(s,previous) && !enabled(s,seek));
    s.reset(Status::empty);
    assert(!enabled(s,volume) && !enabled(s,mute));
}

void ordering() {
    Queue queue;
    auto s=ready();
    uint64_t id{};
    for (auto a:{next,seek,seek,previous,seek,play,shuffle,play})
        assert(queue.push(intent(s,a,++id)));
    for (auto expected:{1,3,4,5,6,7,8}) {
        auto c=queue.pop();
        assert(c && c->ticket==uint64_t(expected));
    }
    assert(!queue.pop());
    for (size_t i=0;i<Queue::capacity;++i) assert(queue.push(intent(s,play,i+1)));
    assert(!queue.push(intent(s,next,100)));
    for (size_t i=0;i<Queue::capacity;++i) assert(queue.pop()->ticket==i+1);
    assert(!queue.push(intent(s,seek,101,std::numeric_limits<double>::quiet_NaN())));
}

void toggles() {
    State s=ready();
    Queue queue;
    Pending ui;
    for (unsigned i=1;i<=8;++i) {
        auto cmd=intent(s,i%2 ? play : shuffle,i);
        assert(queue.push(cmd));
        ui.submitted(cmd);
    }
    unsigned sent{};
    while (auto c=queue.pop()) {
        int polls{};
        Request sentRequest;
        auto send=[&](Request const& r) {
            assert(!r.relative);
            assert(++sent==c->ticket);
            sentRequest=r;
            return true;
        };
        auto observe=[&] {
            assert(++polls<=3);
            if (polls==3) {
                if (c->action==play) s.observeStatus(sentRequest.desired?Status::playing:Status::paused);
                else s.shuffle=sentRequest.desired;
            }
            return true;
        };
        assert(dispatch(s,*c,send,observe));
        complete(s,*c,true);
        if (sent<7) assert(ui.active(s,play));
    }
    assert(sent==8 && s.status==Status::playing && s.shuffle==false && !ui.active(s,shuffle));
    s.caps.pause=false;
    int calls{},observations{};
    assert(!dispatch(s,intent(s,play,9),[&](Request r){
        ++calls; assert(r.relative); return true;
    },[&]{return ++observations<=5;}));
    assert(calls==1 && observations==6);
}

void seeking() {
    auto s=ready();
    assert(scrub.contains(151,56) && scrub.fraction(238)==123./246);
    auto c=intent(s,seek,1,.5);
    assert(plan(s,c).ticks==550000000); // start 5 s plus 50 s
    auto repeat = plan(s,intent(s,seek,1,.15));
    assert(!repeat.confirmed(s));
    s.clock.update(Sample{15,100,2,Time{}},s.status,1,Time{});
    assert(repeat.confirmed(s));
    s.minimum=80000000;
    s.maximum=950000000;
    assert(seekTarget(s,0)==s.minimum && seekTarget(s,1)==s.maximum);
    Pending ui;
    ui.submitted(c);
    assert(ui.preview(s,seek)==.5);
    auto reject=[](Request){return false;};
    assert(!dispatch(s,c,reject,[]{return false;}));
    complete(s,c,false);
    assert(!ui.preview(s,seek) && s.clock.position(Time{}+1s)==16 && s.failed==1);
    auto newer=intent(s,seek,2,.6);
    ui.submitted(newer);
    assert(dispatch(s,newer,[](Request r){return r.ticks==650000000;},[&] {
        s.clock.update(Sample{60,100,3,Time{}+2s},s.status,1,Time{}+2s);
        return true;
    }));
    complete(s,newer,true);
    complete(s,c,false);
    assert(s.completed==2 && !ui.preview(s,seek) && s.clock.reported()==60);
}

void replacement() {
    auto s=ready();
    auto stale=intent(s,seek,2,.1);
    int sends{};
    auto send=[&](Request){++sends;return true;};
    auto no=[] {return false;};
    assert(dispatch(s,intent(s,next,1),send,no));
    assert(!enabled(s,seek) && !dispatch(s,stale,send,no));
    auto restart=ready();
    auto obsolete=intent(restart,seek,1,.6);
    assert(dispatch(restart,intent(restart,previous,2),[](Request){return true;},no));
    restart.observeTimeline(Sample{16,100,2,Time{}},1,Time{});
    assert(!enabled(restart,seek));
    restart.observeTimeline(Sample{0,100,3,Time{}},1,Time{});
    assert(enabled(restart,seek) && !obsolete.targets(restart) && restart.track==obsolete.track);
    s.changeTrack();
    assert(!dispatch(s,stale,send,no) && sends==1);
    complete(s,stale,false);
    assert(!s.completed && !s.failed);
    State swapped = ready();
    auto skip = intent(swapped,next,3);
    assert(!dispatch(swapped,skip,[&](Request){++swapped.session;return true;},no));
    assert(!swapped.navigating);
    auto old=intent(s,play,3);
    assert(!dispatch(s,old,send,[&]{s=ready();s.session=2;return true;}));
    complete(s,old,true);
    assert(s.completed==0 && !dispatch(s,old,send,no) && sends==2);
    auto replacement=intent(s,play,4);
    Pending ui;
    ui.submitted(replacement);
    complete(s,old,false);
    assert(ui.active(s,play) && s.failed==0);
}

void sourceSelection() {
    struct Fake { Source id; Status status; };
    Fake spotify{classify(L"spotify.exe"),Status::playing};
    Fake browser{classify(L"browser.exe"),Status::playing};
    Fake video{classify(L"spotify.exe.video"),Status::playing};
    Fake returned{classify(L"spotifyab.spotifymusic_zpdnekdrzrea0!spotify"),Status::paused};
    auto choose=[](std::initializer_list<Fake*> items,Fake* bound=nullptr){
        return selectPlayer(items,bound,[](Fake* item){return item->id;});
    };
    auto bound=choose({&browser,&spotify});
    assert(bound==&spotify);
    spotify.status=Status::paused;
    assert(choose({&video,&browser,&spotify},bound)==bound);
    assert(choose({&video,&browser,&spotify})==bound);
    assert(!choose({&browser,&video},bound));
    assert(!choose({}));
    assert(choose({&browser,&returned})==&returned);
    assert(!choose({&spotify,&returned}));
    assert(choose({&spotify,&returned},&returned)==&returned);
    assert(choose({&browser,&spotify},&browser)==&spotify);

    State state=ready();
    Properties prior;
    acceptProperties(state,prior,{1,L"Song",L"Artist",L"Album",1});
    auto recording=state.track;
    state.metadataPending=true;
    assert(!enabled(state,seek));
    acceptProperties(state,prior,{2,L"Song",L"Artist"});
    assert(!state.metadataPending && state.track==recording && state.album==L"Album");
    acceptProperties(state,prior,{3});
    assert(state.title.empty() && state.track==recording);
    acceptProperties(state,prior,{4,L"Song",L"Artist",L"Album",1});
    assert(state.track==recording);
    acceptProperties(state,prior,{5,L"Song",L"Artist",L"Album",2});
    assert(state.track==recording+1);
    puts("PASS Spotify selection, paused binding, ambiguity, reconnect and metadata identity");
}

void audio() {
    assert(classify(L"notspotify.exe")==Source::other);
    AudioMatch match;
    auto desktop=Source::desktop;
    assert(!match.consider(desktop,Source::other,false,true));
    assert(!match.consider(desktop,desktop,true,true) && !match.unique());
    assert(match.consider(desktop,desktop,false,true) && match.unique());
    assert(!match.consider(desktop,desktop,false,true) && !match.unique());
    AudioMatch multiple;
    assert(!multiple.consider(desktop,desktop,false,false) && !multiple.unique());
    State s=ready();
    AudioWrite write{L"one",.5f,{}};
    assert(!write.validFor(s.audio));
    write.stillSelected=[] {return true;};
    assert(write.validFor(s.audio));
    auto old=intent(s,volume,1,.25);
    Pending ui;
    ui.submitted(old);
    auto absent = s;
    absent.audio = {};
    ui.reconcile(absent);
    assert(!ui.preview(s,volume));
    s.audio.instance=L"two";
    assert(!write.validFor(s.audio));
    auto never=[](Request){assert(false);return false;};
    assert(!dispatch(s,old,never,[]{return false;}));
    assert(dispatch(s,intent(s,mute,2),[&](Request r){s.audio.muted=r.desired;return true;},
                    []{return true;}));
    assert(s.audio.muted);
    assert(dispatch(s,intent(s,volume,3,.25),[&](Request r){s.audio.level=float(r.level);return true;},
                    []{return true;}));
    assert(!dispatch(s,intent(s,mute,4),[&](Request){s.audio={};return false;},[]{return false;}));
    assert(!enabled(s,mute) && !write.validFor(s.audio));
}

void eventsAndShutdown() {
    auto inbox=std::make_shared<Inbox>();
    Signals events(inbox);
    events.binding=5;
    events.signal(true,4);
    assert(events.revision==1 && !events.trackEvents);
    events.signal(true,5);
    assert(events.revision==2 && events.trackEvents==1);
    events.deliver(events.properties,Properties{1,L"stale"});
    events.deliver(events.artwork,Artwork{1,std::make_shared<Cover>()});
    assert(!events.properties && !events.artwork);
    std::latch started(1),release(1);
    std::jthread loader([&] {
        started.count_down();
        release.wait();
        events.deliver(events.properties,Properties{2,L"old"});
    });
    started.wait();
    auto s=ready();
    // A stalled metadata request holds neither the command queue nor the state owner.
    assert(inbox->submit(intent(s,play,1)));
    assert(events.next({},Time::max())==2);
    auto c=inbox->commands.pop();
    assert(c && dispatch(s,*c,[](Request){return true;},[&]{s.status=Status::paused;return true;}));
    events.signal(true,5);
    events.deliver(events.properties,Properties{3,L"new"});
    release.count_down();
    loader.join();
    assert(events.properties->title==L"new");
    events.next({},Time::max());
    std::latch waiting(1);
    std::jthread worker([&](std::stop_token token){
        waiting.count_down();
        events.next(token,Time::max());
    });
    waiting.wait();
    worker.request_stop();
    worker.join();
    assert(inbox->submit(intent(s,next,2)));
    inbox->close();
    assert(inbox->commands.empty() && !inbox->submit(intent(s,previous,3)));
}
}

int main() {
    sourceSelection(); availability(); ordering(); toggles(); seeking(); replacement(); audio(); eventsAndShutdown();
    puts("PASS 7 control groups: capabilities, queue, toggles, seeking, replacement, audio, shutdown");
}
