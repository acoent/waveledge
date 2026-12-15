// Native rendering fixtures. No desktop DPI change or window activation.
void polish() {
    fs::path dir=L"regression/stage14";
    fs::create_directories(dir);
    auto s=song();
    Renderer r;
    Visuals v;
    Appearance a;
    a.bgStyle=0;
    v.update(a,s.cover,{});
    for (UINT dpi:{96,120,144,168,192,216}) {
        PlayerChrome chrome{};
        chrome.captureDpi=dpi;
        assert(r.draw(nullptr,s,{},Time{},nullptr,&v,chrome));
        auto filename=dir/(L"classic-"+std::to_wstring(dpi)+L".png");
        capturePanel(r,filename.c_str());
        UINT w{},h{};
        assert(SUCCEEDED(r.pixels()->GetSize(&w,&h)));
        assert(int(w)==MulDiv(width,dpi,96) && int(h)==MulDiv(height,dpi,96));
        int cx=MulDiv(194,dpi,96),cy=MulDiv(93,dpi,96);
        int span=MulDiv(7,dpi,96);
        WICRect box{cx-span,cy-span,2*span,2*span};
        int side=box.Width;
        std::vector<uint32_t> pixels(side*side);
        assert(SUCCEEDED(r.pixels()->CopyPixels(&box,side*4,UINT(pixels.size()*4),reinterpret_cast<BYTE*>(pixels.data()))));
        // Compare the actual raster, including corner coverage, not the
        // coordinates passed to Direct2D. Green separates mint from dark ink.
        auto green=[&](int x,int y){return int((pixels[y*side+x]>>8)&255);};
        int first=-1,last=-1,count=0,runs=0;
        for (int x=0;x<side;++x) {
            int g=green(x,span);
            assert(g<24 || g>220);
            if (g>=24) continue;
            if (last+1!=x) ++runs;
            if (first<0) first=x;
            ++count;
            last=x;
        }
        int bar=MulDiv(3,dpi,96);
        assert(runs==2 && count==bar*2 && first>0);
        assert(std::abs(2*box.X+first+last+1-388*dpi/96.)<=.5);
        int top=side,bottom=0;
        for (int y=0;y<side;++y) {
            for (int k=0;k<bar;++k)
                assert(std::abs(green(first+k,y)-green(last-bar+1+k,y))<=5);
            int g=green(first+bar/2,y);
            assert(g<25 || g>220);
            if (g<25) {top=std::min(top,y); bottom=y;}
        }
        assert(std::abs(2*box.Y+top+bottom+1-186*dpi/96.)<=.5);
        assert(std::abs(bottom-top+1-11*dpi/96.)<=1);
        printf("Classic %u dpi, each bar %dx%d px, gap %d px\n",dpi,bar,bottom-top+1,last-first+1-count);
    }

    auto rows=std::make_shared<Verses>();
    for (int i=0;i<42;++i) rows->push_back({i%5==4 ?
        L"Across the tides 星明かりをたどって、遠くの海まで歩いていこう  على ضفاف البحر" :
        L"Over the tide",i*3000});
    auto p=chorus();
    p.verses=rows; p.session=s.session; p.track=s.track;
    p.activeRow=2; p.current=rows->at(2).text; p.length=0;
    a.fullLyrics=a.immersive=a.reduced=1;
    v.update(a,s.cover,{});
    PlayerChrome chrome{false,0,-1,true,false,true,820,560};
    auto redraw=[&] {
        assert(r.draw(nullptr,s,{},Time{}+1s,&p,&v,chrome));
        return r.scrollbar();
    };
    auto rail=redraw();
    auto hitWidth=[&](int index) {
        for (auto hit:r.lyricHits()) if (hit.kind==index+3) return hit.rect.right-hit.rect.left;
        return 0.f;
    };
    assert(hitWidth(1)>0 && hitWidth(2)>1.15f*hitWidth(1));
    float y=rail.thumb+rail.length*.8f;
    assert(rail.contains(rail.x+6,y) && !rail.contains(rail.x-10,y));
    assert(!r.hitTestLyric(rail.x,y));
    assert(std::abs(rail.position(y,rail.grip(y))-rail.fraction)<.0001f);
    assert(rail.grip(rail.bottom)==.5f);
    // A wrapped row contributes more distance than a short one.
    auto center=r.scrollPosition({});
    p.activeRow=3;
    redraw();
    float shortStep=r.scrollPosition({})-center;
    p.activeRow=5;
    redraw();
    assert(r.scrollPosition({})-center>shortStep*3.5f);
    r.browseTo(.62f);
    assert(r.lyricHits().empty());
    chrome.railHot=true;
    rail=redraw();
    p.activeRow=40;
    assert(r.browsing() && std::abs(redraw().fraction-.62f)<.0001f);
    chrome.windowW=400; chrome.windowH=300; chrome.captureDpi=144;
    auto narrow=redraw();
    assert(narrow.length>=26 && narrow.x<400 && std::abs(narrow.fraction-.62f)<.0001f);
    capturePanel(r,(dir/"narrow-drag.png").c_str());
    for (float f:{0.f,.25f,.75f,1.f}) {
        float pointer=narrow.top+(narrow.bottom-narrow.top-narrow.length)*f+narrow.length*.8f;
        r.browseTo(narrow.position(pointer,.8f));
        assert(std::abs(redraw().fraction-f)<.0001f);
    }
    r.browseTo(narrow.position(-50,.8f));
    assert(redraw().fraction==0 && hitWidth(0)>0);
    r.browseTo(narrow.position(800,.8f));
    assert(redraw().fraction>.999f && hitWidth(41)>0);
    r.follow();
    chrome.railHot=false;
    redraw();
    assert(!r.browsing() && hitWidth(40)>0);
    p.current=L"♪"; p.activeRow.reset(); p.nextRow=20;
    rail=redraw();
    r.browseTo(rail.fraction);
    assert(std::abs(redraw().fraction-rail.fraction)<.0001f);
    auto plain=std::make_shared<Verses>(*rows);
    for (auto& row:*plain) row.startMs.reset();
    p={}; p.verses=plain; p.current=plain->front().text;
    assert(redraw().fraction==0 && !r.browsing());
    r.browse(100000,{});
    assert(redraw().fraction>.999f && r.lyricHits().empty());
    p.verses=std::make_shared<Verses>(1,plain->front());
    assert(!redraw().length && !r.browsing());
    p.verses=rows; p.message=true;
    assert(!redraw().length);
    puts("PASS Stage14 pause pixels, emphasis, measured rail, manual/auto, resize, DPI and plain documents");
}
