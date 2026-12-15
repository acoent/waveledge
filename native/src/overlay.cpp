#include "overlay.h"
#include <windowsx.h>

namespace wave {
void Overlay::releaseBitmap() {
    if (memory && previousBitmap) SelectObject(memory,previousBitmap);
    if (dib) DeleteObject(dib);
    if (memory) DeleteDC(memory);
    memory=nullptr; dib=nullptr; previousBitmap=nullptr; bits=nullptr; size={};
}
void Overlay::allocate(int w,int h) {
    if (bits && w==size.cx && h==size.cy) return;
    releaseBitmap();
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=w;
    info.bmiHeader.biHeight=-h;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    memory=CreateCompatibleDC(nullptr);
    winrt::check_pointer(memory);
    dib=CreateDIBSection(memory,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    winrt::check_pointer(dib);
    previousBitmap=SelectObject(memory,dib);
    winrt::check_pointer(previousBitmap);
    size={w,h};
}
void Overlay::close() {
    if (hwnd) DestroyWindow(hwnd);
    hwnd=nullptr;
    renderer.reset();
    releaseBitmap();
    dragging=false;
    editing_=false;
    hovered_=false;
    hoverButton_=0;
    hoverLyric_=-1;
    pendingSeek_.reset();
    look=nullptr;
}

void Overlay::setEditing(bool on) {
    if (editing_==on) return;
    editing_=on;
    hovered_=false;
    hoverButton_=0;
    hoverLyric_=-1;
    if (look) look->locked=on?0:1;
    if (hwnd && look) {
        bool transparent=look->pass && !editing_;
        auto flags=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,transparent ? (flags|WS_EX_TRANSPARENT) : (flags&~LONG_PTR(WS_EX_TRANSPARENT)));
    }
    if (owner) PostMessageW(owner,redraw,0,0);
}

void Overlay::setSeekAllowed(bool allowed) {
    if (seekAllowed_==allowed) return;
    seekAllowed_=allowed;
    if (!allowed && hoverLyric_!=-1) {
        hoverLyric_=-1;
        if (owner) PostMessageW(owner,redraw,0,0);
    }
}

void Overlay::place(UINT dpi) {
    if (!dpi) dpi=96;
    MONITORINFO monitor{sizeof(MONITORINFO)};
    RECT targetRect{look->left,look->topY,look->left+MulDiv(look->w,int(dpi),96),look->topY+MulDiv(look->h,int(dpi),96)};
    if (!GetMonitorInfoW(MonitorFromRect(&targetRect,MONITOR_DEFAULTTONEAREST),&monitor)) return;
    RECT r=overlayBounds(*look,monitor.rcWork,dpi);
    look->left=r.left; look->topY=r.top;
    SetWindowPos(hwnd,look->top?HWND_TOPMOST:HWND_NOTOPMOST,r.left,r.top,
        r.right-r.left,r.bottom-r.top,SWP_NOACTIVATE|SWP_NOOWNERZORDER|(test?SWP_NOZORDER:0));
}
void Overlay::configure(HWND parent,Settings& settings,bool hiddenTest) {
    if (!floating(settings)) {close();return;}
    owner=parent;
    test=hiddenTest;
    look=&settings.look;
    bool transparent=look->pass && !editing_;
    DWORD ex=WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|(transparent?WS_EX_TRANSPARENT:0);
    if (!hwnd) {
        WNDCLASSW wc{};
        wc.style=CS_DBLCLKS;
        wc.hInstance=GetModuleHandleW(nullptr);
        wc.lpszClassName=L"WaveledgeFloatingLyrics";
        wc.lpfnWndProc=route;
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) winrt::throw_last_error();
        renderer=std::make_unique<Renderer>();
        hwnd=CreateWindowExW(ex,wc.lpszClassName,L"Waveledge lyrics",WS_POPUP,look->left,look->topY,
            look->w,look->h,nullptr,nullptr,wc.hInstance,this);
        winrt::check_pointer(hwnd);
    } else {
        auto flags=GetWindowLongPtrW(hwnd,GWL_EXSTYLE);
        SetWindowLongPtrW(hwnd,GWL_EXSTYLE,transparent ? (flags|WS_EX_TRANSPARENT) : (flags&~LONG_PTR(WS_EX_TRANSPARENT)));
    }
    if (!dragging) place(GetDpiForWindow(hwnd));
}

void Overlay::render(Visuals const& visuals,Time now) {
    if (!hwnd || !look) return;
    RECT r{};
    if (!GetWindowRect(hwnd,&r)) return;
    auto w=r.right-r.left,h=r.bottom-r.top;
    if (w<=0 || h<=0) return;
    allocate(w,h);
    OverlayRenderState state{
        editing_,
        look->locked!=0,
        look->pass!=0,
        hovered_ && !look->pass && !editing_,
        hoverButton_,
        hoverLyric_,
        seekAllowed_
    };
    auto draw=[&]{return renderer->drawFloating(w,h,GetDpiForWindow(hwnd),visuals,now,state);};
    if (!draw() && !draw()) return;
    winrt::check_hresult(renderer->pixels()->CopyPixels(nullptr,4*w,4*w*h,static_cast<BYTE*>(bits)));
    POINT src{},dst{r.left,r.top};
    BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    winrt::check_bool(UpdateLayeredWindow(hwnd,nullptr,&dst,&size,memory,&src,0,&blend,ULW_ALPHA));
    if (!test && !IsWindowVisible(hwnd)) ShowWindow(hwnd,SW_SHOWNOACTIVATE);
}

void Overlay::savePosition() {
    RECT r{};
    if (!GetWindowRect(hwnd,&r)) return;
    look->left=r.left; look->topY=r.top;
    place(GetDpiForWindow(hwnd));
    if (owner) PostMessageW(owner,changed,0,0);
}

namespace {
void screenToOverlayDip(HWND h,POINT screenPt,float& outX,float& outY,float& outW) {
    RECT r{};
    outX=-1.f; outY=-1.f; outW=0.f;
    if (!GetWindowRect(h,&r)) return;
    UINT dpi=GetDpiForWindow(h);
    if (!dpi) dpi=96;
    outX=float(MulDiv(screenPt.x-r.left,96,dpi));
    outY=float(MulDiv(screenPt.y-r.top,96,dpi));
    outW=float(MulDiv(r.right-r.left,96,dpi));
}

int hitOverlayButton(HWND h,POINT screenPt,bool editing,bool passThrough,bool hovered) {
    float x{},y{},w{};
    screenToOverlayDip(h,screenPt,x,y,w);
    if (w<=0.f) return 0;
    if (editing) {
        if (x>=w-68.f && x<=w-10.f && y>=7.f && y<=27.f) return 1; // Done
        if (x>=w-138.f && x<=w-74.f && y>=7.f && y<=27.f) return 2; // Reset
        if (x>=w-166.f && x<=w-142.f && y>=7.f && y<=27.f) return 3; // Settings
    } else if (!passThrough && hovered) {
        if (x>=w-60.f && x<=w-10.f && y>=7.f && y<=25.f) return 1; // Edit
        if (x>=w-86.f && x<=w-64.f && y>=7.f && y<=25.f) return 3; // Settings
    }
    return 0;
}

POINT dragScreenPoint(HWND h,LPARAM l,bool isTest) {
    if (!isTest) {
        DWORD mp=GetMessagePos();
        return {GET_X_LPARAM(mp),GET_Y_LPARAM(mp)};
    }
    POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
    ClientToScreen(h,&pt);
    return pt;
}

std::optional<LyricHit> hitOverlayLyric(HWND h,POINT screenPt,Renderer const* renderer,bool editing,bool passThrough,bool seekAllowed) {
    if (editing || passThrough || !seekAllowed || !renderer) return std::nullopt;
    float x{},y{},w{};
    screenToOverlayDip(h,screenPt,x,y,w);
    if (w<=0.f) return std::nullopt;
    return renderer->hitTestLyric(x,y);
}
}

LRESULT CALLBACK Overlay::route(HWND h,UINT msg,WPARAM w,LPARAM l) noexcept {
    auto self=reinterpret_cast<Overlay*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        self=static_cast<Overlay*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->hwnd=h;
        SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self || !self->look) return DefWindowProcW(h,msg,w,l);
    auto& a=*self->look;
    switch(msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return (a.pass && !self->editing_)?HTTRANSPARENT:HTCLIENT;
    case WM_CLOSE: return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SETCURSOR: {
        POINT cursor{};
        RECT r{};
        GetCursorPos(&cursor);
        GetWindowRect(h,&r);
        if (hitOverlayButton(h,cursor,self->editing_,a.pass!=0,self->hovered_)!=0) {
            SetCursor(LoadCursorW(nullptr,IDC_HAND));
            return TRUE;
        }
        if (!self->editing_) {
            bool overLyric=hitOverlayLyric(h,cursor,self->renderer.get(),self->editing_,a.pass!=0,self->seekAllowed_).has_value();
            SetCursor(LoadCursorW(nullptr,overLyric?IDC_HAND:IDC_ARROW));
            return TRUE;
        }
        auto margin=MulDiv(24,GetDpiForWindow(h),96);
        SetCursor(LoadCursorW(nullptr,cursor.x>r.right-margin && cursor.y>r.bottom-margin?IDC_SIZENWSE:IDC_SIZEALL));
        return TRUE;
    }
    case WM_LBUTTONDOWN: {
        if (a.pass && !self->editing_) return 0;
        POINT cursor{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        ClientToScreen(h,&cursor);
        int btn=hitOverlayButton(h,cursor,self->editing_,a.pass!=0,self->hovered_);
        if (btn==3 && (self->editing_ || !a.pass)) {
            if (self->owner) PostMessageW(self->owner,settingsRequested,0,0);
            return 0;
        }
        if (self->editing_ && btn==1) {
            self->setEditing(false);
            if (self->owner) PostMessageW(self->owner,editDone,0,0);
            return 0;
        }
        if (self->editing_ && btn==2) {
            if (self->owner) PostMessageW(self->owner,restoreRequested,0,0);
            return 0;
        }
        if (!self->editing_ && !a.pass && btn==1) {
            self->setEditing(true);
            if (self->owner) PostMessageW(self->owner,editStarted,0,0);
            return 0;
        }
        if (!self->editing_) {
            if (auto hit=hitOverlayLyric(h,cursor,self->renderer.get(),self->editing_,a.pass!=0,self->seekAllowed_)) {
                self->pendingSeek_=*hit;
                if (self->owner) PostMessageW(self->owner,seekRequested,0,0);
            }
            return 0;
        }
        if (self->test) return 0;
        self->origin=dragScreenPoint(h,l,self->test);
        GetWindowRect(h,&self->initial);
        self->dragDpi_=GetDpiForWindow(h);
        if (!self->dragDpi_) self->dragDpi_=96;
        LONG wPx=std::max<LONG>(1,self->initial.right-self->initial.left);
        LONG hPx=std::max<LONG>(1,self->initial.bottom-self->initial.top);
        self->grabFracX_=std::clamp(double(self->origin.x-self->initial.left)/double(wPx),0.0,1.0);
        self->grabFracY_=std::clamp(double(self->origin.y-self->initial.top)/double(hPx),0.0,1.0);
        auto margin=MulDiv(24,int(self->dragDpi_),96);
        self->resize=self->origin.x>self->initial.right-margin && self->origin.y>self->initial.bottom-margin;
        self->dragging=true;
        SetCapture(h);
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        if (self->editing_ || a.pass) return 0;
        POINT cursor{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        ClientToScreen(h,&cursor);
        if (hitOverlayButton(h,cursor,self->editing_,a.pass!=0,self->hovered_)!=0) return 0;
        if (hitOverlayLyric(h,cursor,self->renderer.get(),self->editing_,a.pass!=0,self->seekAllowed_).has_value()) return 0;
        self->setEditing(true);
        if (self->owner) PostMessageW(self->owner,editStarted,0,0);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (self->dragging) {
            POINT pt=dragScreenPoint(h,l,self->test);
            auto r=self->initial;
            auto dx=pt.x-self->origin.x,dy=pt.y-self->origin.y;
            if (self->resize) {
                UINT dpi=self->dragDpi_?self->dragDpi_:GetDpiForWindow(h);
                if (!dpi) dpi=96;
                a.w=std::clamp(MulDiv(r.right-r.left+dx,96,int(dpi)),280,1600);
                a.h=std::clamp(MulDiv(r.bottom-r.top+dy,96,int(dpi)),96,640);
                LONG nextW=MulDiv(a.w,int(dpi),96);
                LONG nextH=MulDiv(a.h,int(dpi),96);
                SetWindowPos(h,nullptr,r.left,r.top,nextW,nextH,SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER);
            } else {
                SetWindowPos(h,nullptr,r.left+dx,r.top+dy,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOZORDER);
            }
        } else if (!a.pass) {
            TRACKMOUSEEVENT tme{sizeof(tme),TME_LEAVE,h,0};
            TrackMouseEvent(&tme);
            POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            ClientToScreen(h,&pt);
            bool nextHover=true;
            int btn=hitOverlayButton(h,pt,self->editing_,a.pass!=0,nextHover);
            int lyr=-1;
            if (!self->editing_ && btn==0) {
                if (auto hit=hitOverlayLyric(h,pt,self->renderer.get(),self->editing_,a.pass!=0,self->seekAllowed_)) {
                    lyr=hit->kind;
                }
            }
            if (nextHover!=self->hovered_ || btn!=self->hoverButton_ || lyr!=self->hoverLyric_) {
                self->hovered_=nextHover;
                self->hoverButton_=btn;
                self->hoverLyric_=lyr;
                if (self->owner) PostMessageW(self->owner,redraw,0,0);
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (self->hovered_ || self->hoverButton_!=0 || self->hoverLyric_!=-1) {
            self->hovered_=false;
            self->hoverButton_=0;
            self->hoverLyric_=-1;
            if (self->owner) PostMessageW(self->owner,redraw,0,0);
        }
        return 0;
    case WM_LBUTTONUP: case WM_CAPTURECHANGED: case WM_CANCELMODE:
        if (self->dragging) {
            self->dragging=false;
            if (GetCapture()==h) ReleaseCapture();
            self->savePosition();
        }
        return 0;
    case WM_DPICHANGED: {
        UINT newDpi=LOWORD(w);
        if (!newDpi) newDpi=96;
        if (self->dragging && !self->resize) {
            DWORD mp=GetMessagePos();
            POINT cursor{GET_X_LPARAM(mp),GET_Y_LPARAM(mp)};
            RECT nextRect=computeCrossDpiDragRect(cursor,self->grabFracX_,self->grabFracY_,a.w,a.h,newDpi);
            a.left=nextRect.left; a.topY=nextRect.top;
            self->dragDpi_=newDpi;
            self->initial=nextRect;
            self->origin=cursor;
            SetWindowPos(h,nullptr,nextRect.left,nextRect.top,
                nextRect.right-nextRect.left,nextRect.bottom-nextRect.top,SWP_NOACTIVATE|SWP_NOZORDER);
            return 0;
        }
        if (self->dragging && self->resize) {
            self->dragDpi_=newDpi;
            return 0;
        }
        auto suggested=reinterpret_cast<RECT*>(l);
        a.left=suggested->left; a.topY=suggested->top;
        self->place(newDpi);
        if (self->owner) PostMessageW(self->owner,changed,0,0);
        return 0;
    }
    case WM_SIZE:
        if (self->owner) PostMessageW(self->owner,redraw,0,0);
        return 0;
    }
    return DefWindowProcW(h,msg,w,l);
}
}
