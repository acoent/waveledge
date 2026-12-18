#pragma once
// The single source of Waveledge's visual identity inside the application.
//
// The mark is the "Undertow" icon in branding/waveledge.ico, compiled in as
// resource 101. Every surface that shows the logo gets it from here or from
// that resource. Do not draw, trace or approximate the logo in code.
#include <windows.h>
#include <d2d1.h>
#include <wincodec.h>
#include <winrt/base.h>

namespace wave::brand {
constexpr int appIcon = 101;       // branding/waveledge.ico
constexpr int trayDarkIcon = 102;  // branding/tray-black.ico, for a light taskbar
constexpr int trayLightIcon = 103; // branding/tray-white.ico, for a dark taskbar

// The official mark at an exact pixel size, ready to draw on `target`.
// Downscaled from the largest frame so intermediate DPIs stay clean.
// Null if the resource is missing; callers then draw nothing branded.
inline winrt::com_ptr<ID2D1Bitmap> mark(ID2D1RenderTarget* target, UINT px) {
    winrt::com_ptr<ID2D1Bitmap> result;
    int frame = px > 128 ? 256 : 128;
    auto handle = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(appIcon), IMAGE_ICON, frame, frame, 0));
    if (!handle) return result;
    auto wic = winrt::try_create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    winrt::com_ptr<IWICBitmap> source;
    auto made = wic ? wic->CreateBitmapFromHICON(handle, source.put()) : E_FAIL;
    DestroyIcon(handle);
    if (FAILED(made)) return result;
    winrt::com_ptr<IWICBitmapSource> premultiplied;
    if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source.get(), premultiplied.put()))) return result;
    winrt::com_ptr<IWICBitmapScaler> scaled;
    if (FAILED(wic->CreateBitmapScaler(scaled.put())) ||
        FAILED(scaled->Initialize(premultiplied.get(), px, px, WICBitmapInterpolationModeFant))) return result;
    target->CreateBitmapFromWicBitmap(scaled.get(), result.put());
    return result;
}
} // namespace wave::brand
