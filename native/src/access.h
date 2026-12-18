#pragma once
#include "layout.h"
#include <windows.h>
#include <oleacc.h>
#include <winrt/base.h>

namespace wave {
// STA MSAA simple children. Disconnect before releasing the HWND. Clients
// can hold a marshalled reference beyond the owning player’s lifetime.
class Accessible final : public IAccessible {
    LONG refs=1;
    HWND window;
    State const* state;
    Pending const* ui;
    bool const* lyricsExpanded{};
    bool const* floatingActive{};
    bool const* immersiveActive{};
    bool const* fullscreen{};
    int const* fullLyrics{};
    int countChildren() const {return immersiveActive && *immersiveActive?fullscreenId:children;}
    PlayerLayout currentLayout() const {
        bool imm = immersiveActive && *immersiveActive;
        bool exp = lyricsExpanded && *lyricsExpanded;
        if (!imm || !window) return computePlayerLayout(372, 114, false, exp);
        RECT rc{};
        int dpi = int(GetDpiForWindow(window));
        if (!dpi) dpi = 96;
        if (!GetClientRect(window, &rc)) return computePlayerLayout(540, 390, true, exp);
        return computePlayerLayout(MulDiv(rc.right - rc.left, 96, dpi), MulDiv(rc.bottom - rc.top, 96, dpi), true, exp);
    }
    int id(VARIANT v) const {
        return window && v.vt==VT_I4 && v.lVal>=0 && v.lVal<=countChildren() ? v.lVal : -1;
    }
    static HRESULT string(BSTR* out, wchar_t const* name) {
        if (!out) return E_POINTER;
        *out=SysAllocString(name);
        return *out ? S_OK : E_OUTOFMEMORY;
    }
    static HRESULT number(VARIANT* out,LONG value) {
        if (!out) return E_POINTER;
        VariantInit(out);
        out->vt=VT_I4;
        out->lVal=value;
        return S_OK;
    }
public:
    static constexpr UINT invoke=WM_APP+14;
    Accessible(HWND hwnd,State const& s,Pending const& p,bool const* expanded=nullptr,bool const* floating=nullptr,bool const* immersive=nullptr,bool const* fs=nullptr,int const* full=nullptr)
        :window(hwnd),state(&s),ui(&p),lyricsExpanded(expanded),floatingActive(floating),immersiveActive(immersive),fullscreen(fs),fullLyrics(full){}
    void disconnect(){window=nullptr;}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        if (iid!=IID_IUnknown && iid!=IID_IDispatch && iid!=IID_IAccessible) return E_NOINTERFACE;
        *out=static_cast<IAccessible*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return InterlockedIncrement(&refs);}
    ULONG STDMETHODCALLTYPE Release() override {
        auto left=InterlockedDecrement(&refs);
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* n) override {if (!n) return E_POINTER; *n=0;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT,LCID,ITypeInfo**) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID,LPOLESTR*,UINT,LCID,DISPID*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE Invoke(DISPID,REFIID,LCID,WORD,DISPPARAMS*,VARIANT*,EXCEPINFO*,UINT*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE get_accParent(IDispatch** out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        return window ? AccessibleObjectFromWindow(window,OBJID_WINDOW,IID_IDispatch,reinterpret_cast<void**>(out)) : CO_E_OBJNOTCONNECTED;
    }
    HRESULT STDMETHODCALLTYPE get_accChildCount(long* n) override {
        if (!n) return E_POINTER;
        *n=window ? countChildren() : 0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_accChild(VARIANT,IDispatch** out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        return S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE get_accName(VARIANT v,BSTR* out) override {
        int i=id(v);
        if (i<0) return E_INVALIDARG;
        if (!i) return string(out,L"Waveledge");
        if (i==fullscreenId) return string(out,fullscreen && *fullscreen?L"Exit fullscreen":L"Enter fullscreen");
        if (i==lyricsToggleChildId && immersiveActive && *immersiveActive)
            return string(out,fullLyrics && *fullLyrics?L"Focus view":L"Full lyrics view");
        if (i==lyricsToggleChildId)
            return string(out,(lyricsExpanded && *lyricsExpanded)?L"Hide lyrics in player":L"Show lyrics in player");
        if (i==immersiveToggleChildId)
            return string(out,(immersiveActive && *immersiveActive)?L"Exit immersive lyrics":L"Immersive lyrics");
        if (i==floatingToggleChildId) return string(out,L"Floating lyrics");
        if (i==settingsChildId) return string(out,L"Settings");
        if (i==closeChildId) return string(out,L"Close");
        switch(child(i).action) {
        case seek:return string(out,L"Playback position");
        case previous:return string(out,L"Previous track");
        case next:return string(out,L"Next track");
        case play:return string(out,state->status==Status::playing?L"Pause":L"Play");
        case shuffle:return string(out,enabled(*state,shuffle)?L"Shuffle":L"Shuffle unavailable");
        case mute:return string(out,state->audio.muted?L"Unmute":L"Mute");
        case volume:return string(out,L"Spotify volume");
        default:return string(out,L"Close");
        }
    }
    HRESULT STDMETHODCALLTYPE get_accValue(VARIANT v,BSTR* out) override {
        if (!out) return E_POINTER;
        *out=nullptr;
        int i=id(v);
        if (i<0) return E_INVALIDARG;
        if (!i) return string(out,state->title.c_str());
        if (i>=lyricsToggleChildId) return S_FALSE;
        wchar_t buf[80]{};
        if (child(i).action==volume && state->audio)
            swprintf_s(buf,L"%.0f%%",100.*state->audio.level);
        else if (child(i).action==seek && state->clock.available())
            swprintf_s(buf,L"%.0f of %.0f seconds",state->clock.position(std::chrono::steady_clock::now()),state->clock.duration());
        else return S_FALSE;
        return string(out,buf);
    }
    HRESULT STDMETHODCALLTYPE get_accRole(VARIANT v,VARIANT* out) override {
        int i=id(v);
        if (i<0) return E_INVALIDARG;
        if (!i) return number(out,ROLE_SYSTEM_CLIENT);
        if (i==lyricsToggleChildId || i==immersiveToggleChildId || i==floatingToggleChildId)
            return number(out,ROLE_SYSTEM_CHECKBUTTON);
        if (i==fullscreenId || i==settingsChildId || i==closeChildId) return number(out,ROLE_SYSTEM_PUSHBUTTON);
        auto a=child(i).action;
        return number(out,a==volume || a==seek ? ROLE_SYSTEM_SLIDER :
            a==shuffle ? ROLE_SYSTEM_CHECKBUTTON : ROLE_SYSTEM_PUSHBUTTON);
    }
    HRESULT STDMETHODCALLTYPE get_accState(VARIANT v,VARIANT* out) override {
        int i=id(v);
        if (i<0) return E_INVALIDARG;
        LONG flags=IsWindowVisible(window)?0:STATE_SYSTEM_INVISIBLE;
        if (i) {
            bool imm = immersiveActive && *immersiveActive;
            flags |= usable(*state,i,imm) ? STATE_SYSTEM_FOCUSABLE : STATE_SYSTEM_UNAVAILABLE;
            if (i==lyricsToggleChildId && (imm?(fullLyrics && *fullLyrics):(lyricsExpanded && *lyricsExpanded)))
                flags|=STATE_SYSTEM_CHECKED;
            if (i==immersiveToggleChildId && imm)
                flags|=STATE_SYSTEM_CHECKED;
            if (i==floatingToggleChildId && floatingActive && *floatingActive)
                flags|=STATE_SYSTEM_CHECKED;
            if (i<=playbackChildren) {
                auto a=child(i).action;
                if (a==shuffle && state->shuffle.value_or(false)) flags|=STATE_SYSTEM_CHECKED;
                if (a!=count && ui->active(*state,a)) flags|=STATE_SYSTEM_BUSY;
            }
        }
        if (GetFocus()==window && ui->focus==i) flags|=STATE_SYSTEM_FOCUSED;
        return number(out,flags);
    }
    HRESULT STDMETHODCALLTYPE get_accFocus(VARIANT* out) override {
        if (!out) return E_POINTER;
        VariantInit(out);
        return window && GetFocus()==window ? number(out,ui->focus) : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE accLocation(long* x,long* y,long* w,long* h,VARIANT v) override {
        if (!x || !y || !w || !h) return E_POINTER;
        int i=id(v);
        RECT r{};
        if (i<0 || !GetWindowRect(window,&r)) return E_INVALIDARG;
        *x=r.left; *y=r.top; *w=r.right-r.left; *h=r.bottom-r.top;
        if (i) {
            auto a=currentLayout().childArea(i);
            int dpi=GetDpiForWindow(window);
            *x+=MulDiv(a.x,dpi,96); *y+=MulDiv(a.y,dpi,96);
            *w=MulDiv(a.w,dpi,96); *h=MulDiv(a.h,dpi,96);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE accHitTest(long x,long y,VARIANT* out) override {
        if (!window || !out) return E_INVALIDARG;
        VariantInit(out);
        POINT p{x,y};
        RECT r{};
        if (!GetWindowRect(window,&r) || !PtInRect(&r,p)) return S_FALSE;
        int dpi=GetDpiForWindow(window);
        auto L=currentLayout();
        for (int i=1;i<=countChildren();++i)
            if (L.hasChild(i) && L.childArea(i).contains(MulDiv(x-r.left,96,dpi),MulDiv(y-r.top,96,dpi))) return number(out,i);
        return number(out,0);
    }
    HRESULT STDMETHODCALLTYPE get_accDefaultAction(VARIANT v,BSTR* out) override {
        int i=id(v);
        if (!out) return E_POINTER;
        *out=nullptr;
        if (i<=0 || (i<=playbackChildren && (child(i).action==seek || child(i).action==volume))) return S_FALSE;
        return string(out,L"Press");
    }
    HRESULT STDMETHODCALLTYPE accDoDefaultAction(VARIANT v) override {
        int i=id(v);
        bool imm = immersiveActive && *immersiveActive;
        if (i<=0 || !usable(*state,i,imm) || !IsWindowVisible(window)) return E_INVALIDARG;
        if (i<=playbackChildren && (child(i).action==seek || child(i).action==volume)) return E_NOTIMPL;
        return SendMessageW(window,invoke,i,0) ? S_OK : E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE get_accDescription(VARIANT,BSTR*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE get_accHelp(VARIANT,BSTR*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE get_accHelpTopic(BSTR*,VARIANT,long*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE get_accKeyboardShortcut(VARIANT,BSTR*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE get_accSelection(VARIANT*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE accSelect(long,VARIANT) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE accNavigate(long,VARIANT,VARIANT*) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE put_accName(VARIANT,BSTR) override {return E_NOTIMPL;}
    HRESULT STDMETHODCALLTYPE put_accValue(VARIANT,BSTR) override {return E_NOTIMPL;}
};
}
