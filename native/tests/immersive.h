// Included by the visuals target to reuse its synthetic artwork and WIC writer.
void stage13() {
    fs::path dir=L"regression/stage13";
    fs::create_directories(dir);
    State s=song();
    s.status=Status::paused;
    s.clock.update(Sample{87,218,2,{}},s.status,1,{});
    auto verses=std::make_shared<Verses>();
    for (auto text : {L"Between the harbor and the hill",L"A little rain is falling still",
                      L"The last boat slips out of view",L"Leaving silver on the blue",
                      L"Watch the lanterns drift apart",L"Count the colors in the dark",
                      L"We traced the shoreline in the dusk",L"All the windows catch the sun",
                      L"And every wave remembers us",L"Underneath a violet sky",
                      L"Where the gulls go flying by",L"Carry home a little light",
                      L"We fold the map by candlelight",L"À la lisière de la nuit",
                      L"星明かりをたどって、遠くの海まで歩いていこう",
                      L"عند المساء يهدأ الموج وتعود الطيور إلى أعشاشها",
                      L"Every lantern we left on the quiet water finds another harbor as the last light disappears",
                      L"Still we walk beside the sea",L"Until the horizon turns to gold"})
        verses->push_back({text,59000+int64_t(verses->size())*4000});
    auto p=chorus();
    p.verses=verses; p.activeRow=7; p.nextRow=8;
    p.session=s.session; p.track=s.track;
    p.previousMs=83000; p.currentMs=87000; p.nextMs=91000;
    p.totalOffset=125; p.offset=125;
    Renderer r;
    Appearance a;
    a.immersive=1; a.bgIntensity=83; a.bgStyle=2; a.preset=3;
    Visuals v;
    v.update(a,s.cover,{});
    v.lines.change(p,s,{},0);
    auto draw=[&](Time at,int w=820,int h=560,bool fsMode=false) {
        assert(r.draw(nullptr,s,{},at,&p,&v,{false,0,-1,true,false,true,w,h,fsMode}));
    };
    auto save=[&](std::wstring name){capturePanel(r,(dir/(name+L".png")).c_str());};
    auto pixels=[&] {
        UINT w{},h{};
        assert(SUCCEEDED(r.pixels()->GetSize(&w,&h)));
        std::vector<BYTE> data(w*h*4);
        assert(SUCCEEDED(r.pixels()->CopyPixels(nullptr,w*4,UINT(data.size()),data.data())));
        return data;
    };
    draw({},400,300); save(L"compact");
    // Interrupt a nonsequential transition twice. The newest line is
    // visible and seekable even at the old crossfade's lowest-opacity point.
    auto original=p;
    for (int j=0;j<2;++j) {
        p.current=j?L"♪":L"New light at the water's edge";
        p.start=p.length=0;
        p.previous.clear(); p.next.clear();
        auto at=Time{}+j*90ms;
        v.lines.change(p,s,at,260);
        draw(at+130ms);
        assert(!r.lyricHits().empty());
        auto ink=pixels();
        size_t bright=0;
        for (int y=220;y<285;++y) for (int x=150;x<670;++x) {
            size_t k=(820*y+x)*4;
            bright+=std::max({ink[k],ink[k+1],ink[k+2]})>145;
        }
        assert(bright>12);
    }
    p=original;
    a.fullLyrics=1;
    v.lines.change(p,s,Time{}+1s,0);
    v.update(a,s.cover,Time{}+1s);
    draw(Time{}+1s,1120,800); save(L"large");
    assert(r.lyricHits().size()>7);
    bool found=false;
    for (auto const& hit:r.lyricHits()) if (hit.kind==10) {
        auto rect=hit.rect;
        auto target=r.hitTestLyric((rect.left+rect.right)*.5f,(rect.top+rect.bottom)*.5f);
        assert(target && target->session==s.session && target->track==s.track && target->playbackMs==86875);
        found=true;
    }
    assert(found);
    draw(Time{}+2s,1920,1080,true); save(L"fullscreen");
    UINT fw{},fh{};
    assert(SUCCEEDED(r.pixels()->GetSize(&fw,&fh)) && fw==1920 && fh==1080);
    int themeId=0;
    for (auto name:{L"dark",L"light",L"oled",L"adaptive"}) {
        a.preset=themeId++;
        auto at=Time{}+themeId*2s;
        v.update(a,s.cover,at);
        draw(at+1s);
        save(name);
    }
    auto at=Time{}+10s;
    draw(at);
    r.browse(455,at);
    assert(r.browsing() && r.lyricHits().empty());
    draw(at); save(L"browse");
    auto stay=r.scrollPosition(at);
    p.activeRow=8; p.current=(*verses)[8].text; p.length=0;
    draw(at+500ms);
    assert(r.browsing() && r.scrollPosition(at+500ms)==stay);
    r.follow(); draw(at+1s);
    assert(!r.browsing() && r.pageMoving(at+1s));
    auto halfway=r.scrollPosition(at+1100ms);
    p=original; draw(at+1100ms);
    assert(r.scrollPosition(at+1100ms)==halfway);
    draw(at+2s);
    assert(!r.pageMoving(at+2s));
    at+=3s;
    for (int i=0;i<17;++i) {
        if (i==4) {
            p.activeRow=8; p.current=(*verses)[8].text; p.start=4; p.length=5;
        }
        draw(at+i*25ms);
        save(L"scroll-"+std::to_wstring(i));
    }
    p.activeRow.reset(); p.nextRow=9; p.current=L"♪"; p.length=0;
    draw(at+1s); draw(at+2s); save(L"interval");
    p=original;
    for (int i=0;i<9;++i) {
        draw(at+3s+i*1s);
        save(L"drift-"+std::to_wstring(i));
    }
    // Around the phase wrap, integer-frequency motion remains continuous.
    a.bgMotion=100;
    Visuals phase;
    phase.update(a,s.cover,{});
    auto capture=[&](Time time) {
        assert(r.draw(nullptr,s,{},time,&p,&phase,{false,0,-1,true,false,true,540,390}));
        return pixels();
    };
    auto before=capture(Time{}+40520ms),after=capture(Time{}+40555ms);
    int peak=0;
    for (size_t i=0;i<before.size();++i) peak=std::max(peak,std::abs(int(before[i])-int(after[i])));
    assert(peak<=5);
    auto warm=phase.ambientColors(Time{}+41s);
    phase.update(a,landscape(true),Time{}+41s);
    assert(phase.ambientColors(Time{}+41s)==warm);
    auto middle=phase.ambientColors(Time{}+41200ms);
    phase.update(a,s.cover,Time{}+41200ms);
    assert(phase.ambientColors(Time{}+41200ms)==middle && middle!=warm);
    a.reduced=1;
    phase.update(a,s.cover,Time{}+43s);
    p.activeRow=10;
    auto reduced=capture(Time{}+43s);
    assert(!r.pageMoving(Time{}+43s) && reduced==capture(Time{}+47s));
    a.preset=2; a.bgStyle=0; a.lyricGlow=0;
    phase.update(a,s.cover,Time{}+48s);
    auto black=capture(Time{}+49s);
    assert(black[4*(540*50+5)]==0 && black[4*(540*50+5)+1]==0 && black[4*(540*50+5)+2]==0);
    auto plain=std::make_shared<Verses>(*verses);
    for (auto& row:*plain) row.startMs.reset();
    p={}; p.verses=plain; p.current=plain->front().text;
    draw(at+19s); save(L"plain");
    assert(!r.browsing() && r.lyricHits().empty());
    r.browse(100000,at+19s);
    draw(at+20s);
    assert(r.browsing() && r.lyricHits().empty());
    p=original;
    for (int effects:{0,1}) {
        a.preset=3; a.bgStyle=effects*2; a.lyricGlow=effects; a.reduced=0;
        auto start=Time{}+std::chrono::seconds(50+effects*10);
        v.update(a,s.cover,start);
        for (int i=0;i<4;++i) draw(start+1s+i*33ms,1120,800);
        auto begin=Clock::now();
        for (int i=0;i<60;++i) draw(start+2s+i*33ms,1120,800);
        auto ms=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
        printf("Stage13 WIC 1120x800 full lyrics effects=%d 60 frames %.3f ms/frame\n",effects,ms/60);
    }
    printf("PASS Stage13 full lyrics, navigation, Unicode, themes, motion, interruptions, wrap peak=%d\n",peak);
}
