#include "render.h"
#include "brand.h"
#include <array>
#include <cmath>
#include <cwchar>

namespace wave {
using winrt::check_hresult;
using namespace D2D1;
using theme::Color;

namespace {
D2D1_COLOR_F color(Color c, float opacity = 1.0f) {
    return ColorF(c.to_rgb24(), c.a_f() * opacity);
}

struct Canvas {
    ID2D1Factory* factory;
    ID2D1RenderTarget* rt;
    IDWriteFactory* fonts;
    winrt::com_ptr<ID2D1SolidColorBrush> ink;

    Canvas(ID2D1Factory* fac, ID2D1RenderTarget* t, IDWriteFactory* f)
        : factory(fac), rt(t), fonts(f) {
        check_hresult(rt->CreateSolidColorBrush(ColorF(0xffffff), ink.put()));
    }

    void pill(D2D1_RECT_F rect, float r, Color c, float opacity = 1.0f) {
        ink->SetColor(color(c, opacity));
        rt->FillRoundedRectangle(RoundedRect(rect, r, r), ink.get());
    }

    void strokePill(D2D1_RECT_F rect, float r, Color c, float stroke = 1.0f, float opacity = 1.0f) {
        ink->SetColor(color(c, opacity));
        rt->DrawRoundedRectangle(RoundedRect(rect, r, r), ink.get(), stroke);
    }

    void dot(float x, float y, float r, Color c, float opacity = 1.0f) {
        ink->SetColor(color(c, opacity));
        rt->FillEllipse(Ellipse(Point2F(x, y), r, r), ink.get());
    }

    void line(float x1, float y1, float x2, float y2, Color c, float stroke = 1.5f, float opacity = 1.0f) {
        ink->SetColor(color(c, opacity));
        rt->DrawLine(Point2F(x1, y1), Point2F(x2, y2), ink.get(), stroke);
    }

    void triangle(D2D1_POINT_2F p0, D2D1_POINT_2F p1, D2D1_POINT_2F p2, Color c) {
        winrt::com_ptr<ID2D1PathGeometry> path;
        check_hresult(factory->CreatePathGeometry(path.put()));
        winrt::com_ptr<ID2D1GeometrySink> sink;
        check_hresult(path->Open(sink.put()));
        sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(p1);
        sink->AddLine(p2);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check_hresult(sink->Close());
        ink->SetColor(color(c));
        rt->FillGeometry(path.get(), ink.get());
    }

    winrt::com_ptr<IDWriteTextFormat> format(theme::TypographyStyle const& style, bool wrap = false) {
        auto name = winrt::to_hstring(style.font_family);
        winrt::com_ptr<IDWriteTextFormat> f;
        check_hresult(fonts->CreateTextFormat(
            name.c_str(),
            nullptr,
            DWRITE_FONT_WEIGHT(style.weight),
            style.style == theme::FontStyle::italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            style.size_dip,
            L"en-US",
            f.put()));
        f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER};
            winrt::com_ptr<IDWriteInlineObject> ellipsis;
            check_hresult(fonts->CreateEllipsisTrimmingSign(f.get(), ellipsis.put()));
            f->SetTrimming(&trim, ellipsis.get());
        }
        return f;
    }

    bool measureClipped(std::wstring_view s, IDWriteTextFormat* f, float maxW) {
        if (s.empty() || maxW <= 1.f) return false;
        winrt::com_ptr<IDWriteTextLayout> layout;
        check_hresult(fonts->CreateTextLayout(s.data(), UINT32(s.size()), f, maxW, 32.f, layout.put()));
        DWRITE_TEXT_METRICS metrics{};
        check_hresult(layout->GetMetrics(&metrics));
        DWRITE_LINE_METRICS lm{};
        UINT32 lines{};
        layout->GetLineMetrics(&lm, 1, &lines);
        return lm.isTrimmed != FALSE || metrics.widthIncludingTrailingWhitespace > maxW + 0.5f;
    }

    void text(std::wstring_view lineStr, IDWriteTextFormat* f, D2D1_RECT_F rect, Color c,
              DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING) {
        ink->SetColor(color(c));
        f->SetTextAlignment(alignment);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rt->DrawText(lineStr.data(), UINT32(lineStr.size()), f, rect, ink.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void drawPlayPause(float cx, float cy, bool playing, Color c, bool compact) {
        if (playing && compact) {
            // Snap the pair together. Keep rounded, antialiased corners, but
            // never split a straight edge between adjacent physical pixels.
            float dx{},dy{};
            rt->GetDpi(&dx,&dy);
            float sx=dx/96.f, sy=dy/96.f;
            float bar=std::round(3*sx);
            float leftEnd=std::round((cx-1.5f)*sx);
            float rightStart=std::round(2*cx*sx)-leftEnd;
            float twiceY=std::round(2*cy*sy);
            float top=std::round((twiceY-11*sy)*.5f);
            float bottom=twiceY-top;
            for (float x:{leftEnd-bar,rightStart})
                pill(RectF(x/sx,top/sy,(x+bar)/sx,bottom/sy),1.f,c);
        } else if (playing) {
            pill(RectF(cx - 4.5f, cy - 5.5f, cx - 1.5f, cy + 5.5f), 1.0f, c);
            pill(RectF(cx + 1.5f, cy - 5.5f, cx + 4.5f, cy + 5.5f), 1.0f, c);
        } else {
            triangle(Point2F(cx - 3.5f, cy - 5.8f), Point2F(cx + 6.0f, cy), Point2F(cx - 3.5f, cy + 5.8f), c);
        }
    }

    void drawSkip(float cx, float cy, bool nextDir, Color c) {
        if (nextDir) {
            triangle(Point2F(cx - 5.5f, cy - 5.0f), Point2F(cx + 2.5f, cy), Point2F(cx - 5.5f, cy + 5.0f), c);
            pill(RectF(cx + 3.2f, cy - 5.0f, cx + 5.2f, cy + 5.0f), 0.8f, c);
        } else {
            pill(RectF(cx - 5.2f, cy - 5.0f, cx - 3.2f, cy + 5.0f), 0.8f, c);
            triangle(Point2F(cx + 5.5f, cy - 5.0f), Point2F(cx - 2.5f, cy), Point2F(cx + 5.5f, cy + 5.0f), c);
        }
    }

    void drawSpeaker(float cx, float cy, float level, bool muted, Color c, Color muteAccent) {
        // Speaker body
        winrt::com_ptr<ID2D1PathGeometry> body;
        check_hresult(factory->CreatePathGeometry(body.put()));
        winrt::com_ptr<ID2D1GeometrySink> sink;
        check_hresult(body->Open(sink.put()));
        sink->BeginFigure(Point2F(cx - 6.0f, cy - 2.5f), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(Point2F(cx - 2.8f, cy - 2.5f));
        sink->AddLine(Point2F(cx + 1.0f, cy - 5.8f));
        sink->AddLine(Point2F(cx + 1.0f, cy + 5.8f));
        sink->AddLine(Point2F(cx - 2.8f, cy + 2.5f));
        sink->AddLine(Point2F(cx - 6.0f, cy + 2.5f));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        check_hresult(sink->Close());
        ink->SetColor(color(c));
        rt->FillGeometry(body.get(), ink.get());
        if (muted) {
            line(cx + 3.0f, cy - 3.0f, cx + 7.2f, cy + 3.0f, muteAccent, 1.6f);
            line(cx + 7.2f, cy - 3.0f, cx + 3.0f, cy + 3.0f, muteAccent, 1.6f);
        } else {
            if (level > 0.05f) line(cx + 3.3f, cy - 2.4f, cx + 3.3f, cy + 2.4f, c, 1.5f);
            if (level > 0.45f) line(cx + 5.8f, cy - 4.4f, cx + 5.8f, cy + 4.4f, c, 1.5f);
        }
    }

    void drawCloseIcon(float cx, float cy, Color c) {
        line(cx - 4.2f, cy - 4.2f, cx + 4.2f, cy + 4.2f, c, 1.5f);
        line(cx + 4.2f, cy - 4.2f, cx - 4.2f, cy + 4.2f, c, 1.5f);
    }

    void drawLyricsButtonIcon(float cx, float cy, bool expanded, Color c) {
        // Compact two lyric bars + up/down chevron below
        pill(RectF(cx - 5.5f, cy - 4.8f, cx + 5.5f, cy - 3.2f), 0.7f, c);
        pill(RectF(cx - 5.5f, cy - 1.6f, cx + 2.5f, cy + 0.0f), 0.7f, c);
        if (expanded) {
            line(cx - 3.8f, cy + 4.6f, cx, cy + 1.8f, c, 1.5f);
            line(cx, cy + 1.8f, cx + 3.8f, cy + 4.6f, c, 1.5f);
        } else {
            line(cx - 3.8f, cy + 2.2f, cx, cy + 5.0f, c, 1.5f);
            line(cx, cy + 5.0f, cx + 3.8f, cy + 2.2f, c, 1.5f);
        }
    }

    void drawFloatingButtonIcon(float cx, float cy, bool active, Color c, Color innerLine) {
        // Outer window outline + elevated floating overlay pill in corner
        strokePill(RectF(cx - 6.0f, cy - 5.2f, cx + 3.0f, cy + 2.4f), 1.6f, c, 1.25f, active ? 0.78f : 0.65f);
        pill(RectF(cx - 1.6f, cy - 1.0f, cx + 6.2f, cy + 5.2f), 1.6f, c, active ? 1.0f : 0.88f);
        pill(RectF(cx + 0.1f, cy + 1.4f, cx + 4.5f, cy + 2.7f), 0.6f, innerLine, 0.92f);
    }

    void drawImmersiveButtonIcon(float cx, float cy, Color c) {
        // Expandable stage corners + subtle center lyric stroke
        line(cx - 5.5f, cy - 2.0f, cx - 5.5f, cy - 5.0f, c, 1.45f);
        line(cx - 5.5f, cy - 5.0f, cx - 2.5f, cy - 5.0f, c, 1.45f);
        line(cx + 2.5f, cy - 5.0f, cx + 5.5f, cy - 5.0f, c, 1.45f);
        line(cx + 5.5f, cy - 5.0f, cx + 5.5f, cy - 2.0f, c, 1.45f);
        line(cx - 5.5f, cy + 2.0f, cx - 5.5f, cy + 5.0f, c, 1.45f);
        line(cx - 5.5f, cy + 5.0f, cx - 2.5f, cy + 5.0f, c, 1.45f);
        line(cx + 2.5f, cy + 5.0f, cx + 5.5f, cy + 5.0f, c, 1.45f);
        line(cx + 5.5f, cy + 5.0f, cx + 5.5f, cy + 2.0f, c, 1.45f);
        pill(RectF(cx - 3.2f, cy - 0.9f, cx + 3.2f, cy + 0.9f), 0.8f, c, 0.95f);
    }

    void drawClassicReturnIcon(float cx, float cy, Color c) {
        // Compact mini-player card silhouette with left artwork block
        strokePill(RectF(cx - 6.0f, cy - 4.0f, cx + 6.0f, cy + 4.0f), 1.6f, c, 1.3f, 0.9f);
        pill(RectF(cx - 4.3f, cy - 2.3f, cx - 0.7f, cy + 2.3f), 0.7f, c, 0.95f);
        line(cx + 0.8f, cy - 1.2f, cx + 4.4f, cy - 1.2f, c, 1.2f);
        line(cx + 0.8f, cy + 1.2f, cx + 3.4f, cy + 1.2f, c, 1.2f);
    }
};

// The moving Ambient field. Four color masses drift on their own paths at
// unrelated speeds, over a deeper, slower layer, and the whole plane is bent by
// a gentle two-octave warp. All frequencies are multiples of 0.001 (see Visuals).
template<class Pixels>
void ambientField(Pixels& pixels, int cols, int rows, float t, float intensity,
                  Color base, AmbientPalette const& palette) {
    struct Mass { float x, y, weight; float r, g, b; };
    auto squared = [](Color col, float scale) {
        return std::array<float, 3>{float(col.r) * col.r * scale, float(col.g) * col.g * scale, float(col.b) * col.b * scale};
    };
    auto wave01 = [t](float f, float p) { return std::sin(f * t + p); };
    Color blend = mix(palette.secondary, palette.primary, .32f);
    Color sources[4]{palette.primary, palette.secondary, palette.tertiary, blend};
    float xs[4]{.24f + .27f * wave01(.531f, 0.f), .79f + .23f * wave01(.433f, 3.7f),
                .76f + .26f * wave01(.673f, 3.3f), .22f + .25f * wave01(.611f, 5.6f)};
    float ys[4]{.26f + .26f * wave01(.713f, 2.0f), .75f + .25f * wave01(.593f, 1.2f),
                .18f + .23f * wave01(.389f, 4.2f), .83f + .20f * wave01(.467f, 5.1f)};
    float weights[4]{1.f * (.80f + .20f * wave01(.277f, .5f)), .96f * (.78f + .22f * wave01(.331f, 2.4f)),
                     .94f * (.72f + .28f * wave01(.241f, 4.4f)), .64f * (.70f + .30f * wave01(.359f, 1.6f))};
    Mass masses[4];
    for (int k = 0; k < 4; ++k) {
        auto q = squared(sources[k], 1.f);
        masses[k] = {xs[k], ys[k], weights[k], q[0], q[1], q[2]};
    }
    // A slow shadow that drifts beneath the colors and gives the field its depth.
    float deepX = .50f + .34f * wave01(.193f, 1.1f), deepY = .52f + .30f * wave01(.157f, 2.9f);
    auto ground = squared(base, 1.f);
    constexpr int maxCols = 160, maxRows = 100;
    float warpXRow[maxRows], warpYCol[maxCols];
    for (int j = 0; j < rows; ++j) {
        float v = (j + .5f) / rows;
        warpXRow[j] = .105f * std::sin(2.3f * v + .617f * t) + .055f * std::sin(4.6f * v - .373f * t + 1.7f);
    }
    for (int i = 0; i < cols; ++i) {
        float u = (i + .5f) / cols;
        warpYCol[i] = .115f * std::sin(2.0f * u - .471f * t + .9f) + .050f * std::sin(4.1f * u + .829f * t);
    }
    auto lobe = [](float dx, float dy) {
        float q = 1.f + 4.3f * dx * dx + 3.4f * dy * dy;
        return 1.f / (q * q);
    };
    for (int j = 0; j < rows; ++j) {
        float v = (j + .5f) / rows;
        for (int i = 0; i < cols; ++i) {
            float u = (i + .5f) / cols;
            float x = u + warpXRow[j], y = v + warpYCol[i];
            // Coverage comes from the plain sum of the masses. Color is weighted far
            // more steeply, so each mass keeps its own hue instead of averaging to grey.
            float total = 0, own = 0, r = 0, g = 0, b = 0;
            for (auto const& m : masses) {
                float w = m.weight * lobe(x - m.x, y - m.y);
                float h = w * w * w;
                total += w; own += h; r += h * m.r; g += h * m.g; b += h * m.b;
            }
            float shade = 1.f - .46f * lobe((x - deepX) * 1.25f, (y - deepY) * 1.25f);
            float tone = shade * shade * total / std::max(own, 1e-12f);
            r *= tone; g *= tone; b *= tone;
            // The middle, where text sits, stays closest to the theme background.
            float calm = .24f + 1.02f * lobe(u - .5f, v - .5f);
            float k = intensity / (calm + total);
            float rest = 1.f - k * total;
            unsigned hash = unsigned(i + j * cols) * 2654435761u;
            float noise = float((hash ^ (hash >> 13)) & 255) / 255.f;
            auto out = [&](float sum, float under) {
                return unsigned(std::min(255.f, std::sqrt(std::max(0.f, rest * under + k * sum)) + noise));
            };
            pixels[j * cols + i] = 0xff000000u | (out(r, ground[0]) << 16) | (out(g, ground[1]) << 8) | out(b, ground[2]);
        }
    }
}

void drawAmbientBackground(
    ID2D1RenderTarget* rt,
    D2D1_RECT_F bounds,
    float cornerRadius,
    BYTE surfaceAlpha,
    Color baseColor,
    theme::ResolvedTheme const&,
    Appearance const& a,
    Visuals const* visuals,
    Time now) {
    if (!rt || surfaceAlpha == 0) return;
    float bw = bounds.right - bounds.left, bh = bounds.bottom - bounds.top;
    if (bw <= 1.f || bh <= 1.f) return;

    auto fillShape = [&](ID2D1Brush* brush) {
        if (cornerRadius > 0.f) {
            rt->FillRoundedRectangle(RoundedRect(bounds, cornerRadius, cornerRadius), brush);
        } else {
            rt->FillRectangle(bounds, brush);
        }
    };

    if (!a.bgStyle || !a.bgIntensity || !visuals) {
        winrt::com_ptr<ID2D1SolidColorBrush> base;
        check_hresult(rt->CreateSolidColorBrush(color(baseColor.with_alpha(surfaceAlpha)),base.put()));
        fillShape(base.get());
        return;
    }
    // A single normalized field has no radial cutoffs or overlapping alpha
    // layers. Interpolate in a small texture and let D2D filter at device DPI.
    auto palette=visuals->ambientColors(now);
    float phase=hasAmbientAnimation(a)?visuals->ambientAngle(now):0.f;
    float intensity=std::sqrt(a.bgIntensity*.01f)*(a.preset==2?.64f:a.preset==3?1.f:.88f);
    float sn=std::sin(phase),cs=std::cos(phase);
    constexpr int cols=160,rows=100;
    std::array<uint32_t,cols*rows> pixels;
    if (a.bgStyle==2) {
        ambientField(pixels,cols,rows,phase,intensity,baseColor,palette);
    } else {
    auto lobe=[](float dx,float dy) {
        float q=1.f+4.f*dx*dx+3.2f*dy*dy;
        return 1.f/(q*q);
    };
    for (int j=0;j<rows;++j) {
        float v=(j+.5f)/rows;
        float bend=.095f*std::sin(5.4f*v+phase);
        for (int i=0;i<cols;++i) {
            float u=(i+.5f)/cols;
            float x=u+bend, y=v+.13f*std::sin(4.f*u-phase+.6f*v);
            float p=lobe(x-.10f-.21f*sn,y-.10f-.18f*cs);
            float q=lobe(x-.85f-.18f*cs,y-.87f+.16f*sn);
            float r=lobe(x-.87f+.19f*sn,y-.03f-.21f*cs)*.78f;
            float s=lobe(x-.17f+.18f*cs,y-.91f-.14f*sn)*.63f;
            float depth=.19f+1.05f*lobe(u-.51f,v-.49f);
            float k=intensity/(depth+p+q+r+s);
            p*=k; q*=k; r*=k; s*=k;
            float b=1.f-p-q-r-s;
            // Stationary sub-code-value dither, identical across frames.
            unsigned hash=unsigned(i+j*cols)*2654435761u;
            float noise=float((hash^(hash>>13))&255)/255.f;
            auto channel=[&](uint8_t theme::Color::* c) {
                return unsigned(b*(baseColor.*c)+p*(palette.primary.*c)+q*(palette.secondary.*c)+
                    r*(palette.tertiary.*c)+s*(.68f*(palette.secondary.*c)+.32f*(palette.primary.*c))+noise);
            };
            pixels[j*cols+i]=0xff000000u|(channel(&Color::r)<<16)|(channel(&Color::g)<<8)|channel(&Color::b);
        }
    }
    }
    winrt::com_ptr<ID2D1Bitmap> map;
    check_hresult(rt->CreateBitmap(SizeU(cols,rows),pixels.data(),cols*4,
        BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED)),map.put()));
    if (!cornerRadius) {
        rt->DrawBitmap(map.get(),bounds,surfaceAlpha/255.f);
    } else {
        winrt::com_ptr<ID2D1BitmapBrush> brush;
        check_hresult(rt->CreateBitmapBrush(map.get(),brush.put()));
        brush->SetTransform(Matrix3x2F::Scale(bw/cols,bh/rows)*Matrix3x2F::Translation(bounds.left,bounds.top));
        brush->SetOpacity(surfaceAlpha/255.f);
        fillShape(brush.get());
    }
}

std::wstring clockText(double seconds) {
    wchar_t stamp[48]{};
    swprintf_s(stamp, L"%lld:%02lld", int64_t(seconds) / 60, int64_t(seconds) % 60);
    return stamp;
}
} // namespace

Renderer::Renderer() {
    check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.put()));
    check_hresult(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(fonts.put())));
}

void Renderer::discard() {
    fallbackIcon=nullptr;
    outgoing=nullptr;
    image = nullptr;
    cached.reset();
    target = nullptr;
    buffer = nullptr;
}

void Renderer::bitmap(UINT w, UINT h, UINT dpi) {
    if (target && buffer && w == px && h == py && dpi == resolution) return;
    discard();
    px = w;
    py = h;
    resolution = dpi;
    auto wic = winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    check_hresult(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, buffer.put()));
    auto props = RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        float(dpi),
        float(dpi));
    check_hresult(factory->CreateWicBitmapRenderTarget(buffer.get(), props, target.put()));
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
}

void Renderer::prepare(HWND hwnd, UINT targetW, UINT targetH, UINT captureDpi) {
    if (floatingTarget || (target && bool(hwnd) == bool(buffer))) discard();
    floatingTarget = false;
    if (!hwnd) {
        bitmap(MulDiv(targetW,captureDpi,96),MulDiv(targetH,captureDpi,96),captureDpi);
        return;
    }
    RECT bounds{};
    winrt::check_bool(GetClientRect(hwnd, &bounds));
    UINT w = std::max<UINT>(1, bounds.right - bounds.left);
    UINT h = std::max<UINT>(1, bounds.bottom - bounds.top);
    if (target) {
        auto sz = target->GetPixelSize();
        if (sz.width == w && sz.height == h) return;
        winrt::com_ptr<ID2D1HwndRenderTarget> hw;
        if (target.try_as(hw) && SUCCEEDED(hw->Resize(SizeU(w, h)))) return;
        discard();
    }
    auto props = RenderTargetProperties();
    props.dpiX = props.dpiY = float(GetDpiForWindow(hwnd));
    winrt::com_ptr<ID2D1HwndRenderTarget> window;
    check_hresult(factory->CreateHwndRenderTarget(
        props,
        HwndRenderTargetProperties(hwnd, SizeU(w, h)),
        window.put()));
    target = window;
}

void Renderer::browseTo(float fraction) {
    if (!page.initialized || page.high<=page.low) return;
    page.manual=true;
    float y=page.low+std::clamp(fraction,0.f,1.f)*(page.high-page.low);
    page.scroll={y,y};
    hits_.clear();
}

void Renderer::browse(float delta,Time now) {
    if (!page.initialized || !delta || page.high<=page.low) return;
    float center=page.manual ? page.scroll.at(now) : page.low+page.rail.fraction*(page.high-page.low);
    browseTo((center+delta-page.low)/(page.high-page.low));
}

void Renderer::drawPage(LyricsPanel const& panel,theme::ResolvedTheme const& t,
                        Appearance const& a,Time now,D2D1_RECT_F box,PlayerChrome const& chrome,Area resume) {
    Canvas c(factory.get(),target.get(),fonts.get());
    auto const& rows=*panel.verses;
    bool synced=rows.front().startMs.has_value();
    bool interval=synced && !panel.activeRow && panel.current==L"♪";
    if (page.verses!=panel.verses) page={};
    float railBottom=box.bottom-4; // Keep the drag track stable when the narrow resume button appears.
    if (page.manual && synced && resume.y>box.top) box.bottom=float(resume.y)-3.f;
    float h=box.bottom-box.top;
    float w=std::min(1080.f,box.right-box.left-12.f);
    float x=(box.left+box.right-w)*.5f;
    auto style=t.typography.lyric_overlay;
    float scale=a.fitToWindow?std::clamp(h/540.f,.75f,1.6f):
        (chrome.fullscreen?std::clamp(h/780.f,1.f,1.35f):1.f);
    float size=std::clamp(style.size_dip*scale,12.f,std::min(72.f,h*.27f));
    style.size_dip=size;
    style.weight=theme::FontWeight::semibold;
    float gap=std::min(float(a.spacing)+size*.36f,h*.16f);
    auto format=c.format(style,true);
    format->SetTextAlignment(a.alignment==0?DWRITE_TEXT_ALIGNMENT_LEADING:
        a.alignment==1?DWRITE_TEXT_ALIGNMENT_CENTER:DWRITE_TEXT_ALIGNMENT_TRAILING);
    auto layout=[&](std::wstring const& line) {
        winrt::com_ptr<IDWriteTextLayout> result;
        check_hresult(fonts->CreateTextLayout(line.data(),UINT32(line.size()),format.get(),w,1000000.f,result.put()));
        return result;
    };
    // Cache only offsets. Retaining thousands of shaped layouts makes long
    // documents expensive, while per-frame shaping needs only the visible rows.
    if (!page.verses || page.w!=w || page.font!=size || page.gap!=gap || page.family!=a.family || page.viewport!=h) {
        page.verses=panel.verses;
        page.w=w; page.font=size; page.gap=gap; page.family=a.family; page.viewport=h;
        float fraction=page.high>page.low ? (page.scroll.at(now)-page.low)/(page.high-page.low) : 0.f;
        page.top.assign(rows.size()+1,0);
        for (size_t i=0;i<rows.size();++i) {
            float rowHeight=0;
            if (!rows[i].text.empty()) {
                DWRITE_TEXT_METRICS m{};
                check_hresult(layout(rows[i].text)->GetMetrics(&m));
                rowHeight=m.height+gap;
            } else if (!synced) rowHeight=size;
            page.top[i+1]=page.top[i]+rowHeight;
        }
        // Scroll coordinates denote the viewport center. Timed lyrics have
        // leading/trailing space to center the first and last cues. Plain
        // documents and oversized boundary rows scroll up to their edges.
        float end=page.top.back();
        page.low=synced ? std::min(h,page.top[1])*.5f : std::min(h,end)*.5f;
        page.high=end-(synced ? std::min(h,end-page.top[rows.size()-1])*.5f : page.low);
        float center=page.low+std::clamp(fraction,0.f,1.f)*(page.high-page.low);
        page.scroll={center,center};
        page.initialized=false;
    }
    bool note=interval && !page.manual;
    if (note) page.gapBefore=std::min(rows.size(),panel.nextRow.value_or(rows.size()));
    size_t boundary=page.gapBefore;
    float noteHeight=size*1.5f+gap;
    float targetGap=note?noteHeight:0.f;
    if (!page.initialized || page.manual || !t.motion.animations_enabled) page.interlude={targetGap,targetGap};
    else if (page.interlude.to!=targetGap) page.interlude.aim(targetGap,now,t.motion.lyric_scroll_ms);
    float insert=page.interlude.at(now);
    float mid=box.top+h*.5f;
    if (!page.manual) {
        size_t i=std::min(rows.size()-1,panel.activeRow.value_or(panel.nextRow.value_or(0)));
        float dest=note?page.top[boundary]+targetGap*.5f:
            synced?(page.top[i]+page.top[i+1])*.5f:page.low;
        if (!page.initialized || !t.motion.animations_enabled || std::abs(page.scroll.at(now)-dest)>h*2) page.scroll={dest,dest};
        else if (dest!=page.scroll.to) page.scroll.aim(dest,now,t.motion.lyric_scroll_ms);
    }
    page.initialized=true;
    if (!t.motion.animations_enabled) page.scroll.finish();
    float scroll=page.scroll.at(now);
    // The animated instrumental marker occupies space only in follow mode.
    // Project it back onto the permanent document before computing progress.
    float center=scroll-std::clamp(scroll-page.top[boundary],0.f,insert);
    auto& rail=page.rail;
    rail={};
    float range=page.high-page.low;
    if (range>0) {
        rail.x=chrome.windowW-15.f;
        rail.top=box.top+4;
        rail.bottom=railBottom;
        float track=rail.bottom-rail.top;
        rail.length=std::clamp(track*h/(range+h),26.f,track-1);
        rail.fraction=std::clamp((center-page.low)/range,0.f,1.f);
        rail.thumb=rail.top+(track-rail.length)*rail.fraction;
    }
    auto mode=target->GetTextAntialiasMode();
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->PushAxisAlignedClip(box,D2D1_ANTIALIAS_MODE_ALIASED);
    auto it=std::upper_bound(page.top.begin(),page.top.end(),scroll-h*.5f-insert);
    size_t first=it==page.top.begin()?0:size_t(it-page.top.begin()-1);
    for (size_t i=first;i<rows.size();++i) {
        float y=mid+page.top[i]-scroll+gap*.5f+(i>=boundary?insert:0.f);
        if (y>=box.bottom) break;
        auto const& line=rows[i];
        if (line.text.empty()) continue;
        auto row=layout(line.text);
        DWRITE_TEXT_METRICS m{};
        check_hresult(row->GetMetrics(&m));
        if (y+m.height<=box.top) continue;
        bool active=synced && panel.activeRow==i;
        float d=std::abs(y+.5f*m.height-mid);
        float edge=ease((h*.5f-d+std::max(0.f,m.height*.5f-22.f))/std::min(h*.22f,110.f),Ease::smooth);
        float visible=std::min(y+m.height-box.top,box.bottom-y);
        if (visible<m.height*.55f && m.height<h*.4f) continue;
        float emphasis=synced?ease(1.f-d/(size*1.9f+gap),Ease::smooth):1.f;
        // Only the live row gets full scale, even when browsing elsewhere.
        // Scale after shaping so gaining emphasis never reflows a verse.
        float zoom=synced ? .85f+.045f*emphasis : 1.f;
        if (active) zoom=std::clamp(std::min(w/std::max(1.f,m.width),
            1.f+gap*.5f/std::max(1.f,m.height)),1.f,1.065f);
        float anchor=a.alignment==0?x:a.alignment==2?x+w:x+w*.5f;
        float left=anchor+(x+m.left-anchor)*zoom;
        float pad=3+std::max(0.f,zoom-1)*m.height*.5f;
        auto hit=RectF(left-5,std::max(box.top,y-pad),left+m.width*zoom+5,std::min(box.bottom,y+m.height+pad));
        int id=int(i)+3;
        bool hover=false;
        if (line.startMs && chrome.lyricSeekEnabled && !panel.message) {
            auto ms=std::max<int64_t>(0,*line.startMs-panel.totalOffset);
            hits_.push_back({hit,ms,panel.session,panel.track,id});
            hover=chrome.hoverLyric==id;
            if (hover) c.pill(hit,7,t.controls.hover_bg,.68f);
        }
        float opacity=active || hover?1.f:(.18f+.82f*edge)*(synced?.64f+.06f*emphasis:.92f);
        auto fg=active?t.lyrics.active_line:mix(t.text.secondary,t.text.primary,emphasis);
        if (!synced) opacity=.94f;
        auto origin=Point2F(x,y);
        target->SetTransform(Matrix3x2F::Scale(zoom,zoom,Point2F(anchor,y+m.height*.5f)));
        if (active && hasActiveGlow(a) && t.is_dark) {
            c.ink->SetColor(color(t.accents.accent,.0018f*a.glowIntensity));
            for (float dy:{-1.5f,1.5f}) target->DrawTextLayout(Point2F(x,y+dy),row.get(),c.ink.get());
        }
        winrt::com_ptr<ID2D1SolidColorBrush> word;
        if (active && panel.length && line.text==panel.current && uint64_t(panel.start)+panel.length<=line.text.size()) {
            check_hresult(target->CreateSolidColorBrush(color(t.lyrics.active_word),word.put()));
            check_hresult(row->SetDrawingEffect(word.get(),{panel.start,panel.length}));
        }
        c.ink->SetColor(color(fg,opacity));
        target->DrawTextLayout(origin,row.get(),c.ink.get());
        target->SetTransform(Matrix3x2F::Identity());
    }
    if (insert>.5f) {
        float y=mid+page.top[boundary]-scroll;
        c.text(L"♪",format.get(),RectF(x,y,x+w,y+insert),
            t.lyrics.instrumental_hint.with_alpha(BYTE(255*std::min(1.f,insert/noteHeight))),DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    target->PopAxisAlignedClip();
    target->SetTextAntialiasMode(mode);
    if (rail.length>0) {
        c.pill(RectF(rail.x-1,rail.top,rail.x+1,rail.bottom),1,t.text.primary,.13f);
        float radius=chrome.railHot?3.5f:2.5f;
        c.pill(RectF(rail.x-radius,rail.thumb,rail.x+radius,rail.thumb+rail.length),radius,
               chrome.railHot?t.accents.accent:t.text.primary,chrome.railHot?.96f:.55f);
    }
    if (page.manual && synced) {
        auto r=RectF(float(resume.x),float(resume.y),float(resume.x+resume.w),float(resume.y+resume.h));
        c.pill(r,13,t.accents.accent);
        auto label=c.format(t.typography.caption);
        c.text(L"Back to current",label.get(),r,t.accents.on_accent,DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

bool Renderer::draw(
    HWND hwnd,
    State const& state,
    Pending const& ui,
    Time now,
    LyricsPanel const* panel,
    Visuals const* visuals,
    PlayerChrome const& chrome) {
    hits_.clear();
    auto toF = [](DipRect d) {
        return RectF(float(d.left), float(d.top), float(d.right), float(d.bottom));
    };
    auto L = computePlayerLayout(chrome.windowW, chrome.windowH, chrome.immersive, bool(panel));
    if (expanded != bool(panel) || immersiveTarget_ != chrome.immersive) {
        if (!hwnd) discard();
        expanded = bool(panel);
        immersiveTarget_ = chrome.immersive;
    }
    prepare(hwnd, UINT(L.w), UINT(L.h),chrome.captureDpi);
    static const auto base = theme::resolve_theme(themeConfig({}));
    auto t = visuals ? visuals->sample(now) : base;
    auto& type = t.typography;
    auto& surface = t.surfaces;
    auto accent = t.accents.accent;

    if (cached != state.cover) {
        // A new cover fades in over the old one. Identical bytes in a new buffer do not.
        if (!cached || !state.cover || cached->bgra != state.cover->bgra) {
            winrt::com_ptr<ID2D1Bitmap> before = image ? image : fallbackIcon;
            if (before && visuals) {
                motion_.style = motionStyle(visuals->look);
                motion_.artworkChanged(now);
                if (motion_.artMoving(now)) outgoing = before;
            }
        }
        image = nullptr;
        cached.reset();
        if (state.cover && state.cover->bgra.size() == Cover::size * Cover::size * 4) {
            auto props = BitmapProperties(PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            check_hresult(target->CreateBitmap(
                SizeU(Cover::size, Cover::size),
                state.cover->bgra.data(),
                Cover::size * 4,
                props,
                image.put()));
            cached = state.cover;
        }
    }

    Canvas c(factory.get(), target.get(), fonts.get());
    auto titleStyle = type.headline;
    auto artistStyle = type.body;
    if (L.immersive) {
        titleStyle.size_dip = 14.0f;
        artistStyle.size_dip = 11.8f;
    }
    auto titleFont = c.format(titleStyle);
    auto artistFont = c.format(artistStyle);
    auto captionFont = c.format(type.caption);
    auto icons = c.format({"Segoe MDL2 Assets", 14.5f});
    auto smallIcons = c.format({"Segoe MDL2 Assets", 12.0f});

    auto style = visuals ? visuals->look : Appearance{};

    target->BeginDraw();
    drawAmbientBackground(target.get(), RectF(0.f, 0.f, float(L.w), float(L.h)),
                          0.f, 255, surface.background, t, style, visuals, now);

    // Subtle inset card border matching DWMWCP_ROUND window corner radius.
    if (!chrome.fullscreen) c.strokePill(RectF(0.5f, 0.5f, float(L.w) - 0.5f, float(L.h) - 0.5f), 8.0f, surface.border, 1.0f, 0.72f);

    if (L.immersive) {
        D2D1_RECT_F dockR = toF(L.dock);
        c.pill(dockR, 12.f, surface.surface, t.is_dark ? 0.56f : 0.72f);
        c.strokePill(dockR, 12.f, surface.border, 1.0f, 0.55f);
    }

    // 1:1 square album artwork with preserved aspect ratio and rounded corners.
    D2D1_RECT_F tile = toF(L.art);
    float tileRadius = L.immersive ? 6.5f : 9.f;
    if (!image && !fallbackIcon) fallbackIcon=brand::mark(target.get(),128);
    auto art = [&](ID2D1Bitmap* bitmap, float opacity, float scale) {
        winrt::com_ptr<ID2D1RoundedRectangleGeometry> clip;
        check_hresult(factory->CreateRoundedRectangleGeometry(RoundedRect(tile, tileRadius, tileRadius), clip.put()));
        winrt::com_ptr<ID2D1Layer> layer;
        check_hresult(target->CreateLayer(layer.put()));
        target->PushLayer(LayerParameters(tile, clip.get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                          Matrix3x2F::Identity(), opacity), layer.get());
        if (scale != 1.f)
            target->SetTransform(Matrix3x2F::Scale(scale, scale, Point2F((tile.left+tile.right)*.5f, (tile.top+tile.bottom)*.5f)));
        target->DrawBitmap(bitmap, tile);
        target->SetTransform(Matrix3x2F::Identity());
        target->PopLayer();
    };
    ID2D1Bitmap* current = image ? image.get() : fallbackIcon.get();
    if (!motion_.artMoving(now)) outgoing = nullptr;
    if (!current) {
        c.pill(tile,tileRadius,surface.surface);
    } else if (motion_.artMoving(now)) {
        if (outgoing) art(outgoing.get(), 1.f, 1.f);
        art(current, motion_.artOpacity(now), motion_.artScale(now));
    } else if (image) {
        art(current, 1.f, 1.f);
    } else {
        // The official icon has its own rounded corners.
        target->DrawBitmap(current,tile);
    }
    if (image) c.strokePill(tile, tileRadius, surface.border, 1.0f, 0.45f);

    // Track title & top-right utility cluster.
    auto fallback = state.status == Status::empty ? L"Disconnected"
                  : state.status == Status::unavailable ? L"Reconnecting…"
                  : state.metadataPending || state.navigating ? L"Loading track…" : L"Unknown track";
    std::wstring_view titleText = state.status==Status::empty || state.status==Status::unavailable || state.title.empty() ? std::wstring_view(fallback) : std::wstring_view(state.title);
    titleClipped = c.measureClipped(titleText, titleFont.get(), float(std::max(1, L.title.right - L.title.left)));
    std::wstring_view artistText = state.status==Status::empty ? std::wstring_view(L"Spotify") : state.artist.empty() ? std::wstring_view(L"Waveledge") : std::wstring_view(state.artist);
    motion_.observe(visuals ? motionStyle(visuals->look) : MotionStyle{}, now, titleText, artistText,
                    state.status == Status::playing, chrome.hoverChild, bool(panel), L.immersive, style.fullLyrics != 0);
    auto arriving = [&](D2D1_RECT_F r, theme::Color col, bool second) {
        float in = motion_.textIn(now, second), drop = motion_.style.rise * (1.f - in);
        r.top += drop; r.bottom += drop;
        return std::pair{r, col.with_alpha(uint8_t(float(col.a) * motion_.textOpacity(now, second) + .5f))};
    };
    {
        auto [r, col] = arriving(toF(L.title), t.text.primary, false);
        c.text(titleText, titleFont.get(), r, col);
    }

    auto hot = [&](int child) { return motion_.hover(now, child); };
    auto idle = [&](int child) { return mix(t.text.muted, t.text.primary, hot(child)); };
    auto drawUtilBtn = [&](Area a, int childId, bool active) {
        D2D1_RECT_F r = RectF(float(a.x), float(a.y), float(a.x + a.w), float(a.y + a.h));
        float amount = hot(childId);
        if (active) {
            c.pill(r, 6.f, t.accents.accent_subtle);
        } else if (amount > 0.f) {
            float inset = motion_.style.ripple ? 4.f * (1.f - amount) : 0.f;
            r = RectF(r.left + inset, r.top + inset, r.right - inset, r.bottom - inset);
            c.pill(r, 6.f, t.controls.hover_bg, 0.85f * amount);
        }
    };

    if (!L.immersive) {
        drawUtilBtn(L.lyricsToggle, lyricsToggleChildId, chrome.lyricsExpanded);
        c.drawLyricsButtonIcon(
            L.lyricsToggle.x + L.lyricsToggle.w * 0.5f,
            L.lyricsToggle.y + L.lyricsToggle.h * 0.5f,
            chrome.lyricsExpanded,
            chrome.lyricsExpanded ? accent : t.text.muted);

        drawUtilBtn(L.immersiveToggle, immersiveToggleChildId, false);
        c.drawImmersiveButtonIcon(
            L.immersiveToggle.x + L.immersiveToggle.w * 0.5f,
            L.immersiveToggle.y + L.immersiveToggle.h * 0.5f,
            idle(immersiveToggleChildId));
    } else {
        // Explicit labeled return-to-Classic action in Immersive header.
        D2D1_RECT_F cr = RectF(float(L.immersiveToggle.x), float(L.immersiveToggle.y),
                               float(L.immersiveToggle.x + L.immersiveToggle.w), float(L.immersiveToggle.y + L.immersiveToggle.h));
        bool hov = chrome.hoverChild == immersiveToggleChildId;
        c.pill(cr, 6.f, hov ? t.controls.hover_bg : t.surfaces.surface, hov ? 0.96f : 0.72f);
        c.strokePill(cr, 6.f, surface.border, 1.0f, 0.65f);
        Color fg = hov ? t.text.primary : t.text.secondary;
        c.drawClassicReturnIcon(cr.left + 13.f, (cr.top + cr.bottom) * 0.5f, fg);
        c.text(L"Classic", captionFont.get(), RectF(cr.left + 22.f, cr.top, cr.right - 6.f, cr.bottom),
               fg, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    if (L.immersive) {
        auto btn=L.lyricsToggle;
        auto box=RectF(float(btn.x),10,float(btn.x+btn.w),34);
        c.pill(box,7,t.accents.accent,.16f);
        c.strokePill(box,7,t.accents.accent,1,.36f);
        c.text(style.fullLyrics?L"Focus":L"Full lyrics",captionFont.get(),box,t.accents.accent,DWRITE_TEXT_ALIGNMENT_CENTER);
        if (chrome.fullscreen && L.w>700)
            c.text(L"Exit fullscreen",captionFont.get(),RectF(float(L.fullscreen.x-110),10,float(L.fullscreen.x-4),34),
                   t.text.primary,DWRITE_TEXT_ALIGNMENT_TRAILING);
        drawUtilBtn(L.fullscreen,fullscreenId,chrome.fullscreen);
        float left=float(L.fullscreen.x);
        c.text(chrome.fullscreen?L"\uE73F":L"\uE740",icons.get(),RectF(left,10,left+24,34),
               chrome.fullscreen?accent:t.text.primary,DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    drawUtilBtn(L.floatingToggle, floatingToggleChildId, chrome.floatingActive);
    c.drawFloatingButtonIcon(
        L.floatingToggle.x + L.floatingToggle.w * 0.5f,
        L.floatingToggle.y + L.floatingToggle.h * 0.5f,
        chrome.floatingActive,
        chrome.floatingActive ? accent : idle(floatingToggleChildId),
        chrome.floatingActive ? surface.background : surface.surface);

    drawUtilBtn(L.settings, settingsChildId, false);
    c.text(L"\uE713", smallIcons.get(),
           RectF(float(L.settings.x), float(L.settings.y),
                 float(L.settings.x + L.settings.w), float(L.settings.y + L.settings.h)),
           idle(settingsChildId),
           DWRITE_TEXT_ALIGNMENT_CENTER);

    drawUtilBtn(L.close, closeChildId, false);
    c.drawCloseIcon(
        L.close.x + L.close.w * 0.5f,
        L.close.y + L.close.h * 0.5f,
        idle(closeChildId));

    // Artist(s) line preserved verbatim with crisp single-line ellipsis.
    artistClipped = !state.artist.empty() && c.measureClipped(artistText, artistFont.get(), float(std::max(1, L.artist.right - L.artist.left)));
    {
        auto [r, col] = arriving(toF(L.artist), t.text.secondary, true);
        c.text(artistText, artistFont.get(), r, col);
    }

    // Progress seek & optional volume sliders.
    auto slider = [&](Area a, double value, bool available, float hovered) {
        if (a.w <= 0) return;
        float x = float(a.x), y = float(a.y) + a.h * 0.5f;
        auto preview = ui.preview(state, a.action);
        float position = x + float(std::clamp(preview.value_or(value), 0.0, 1.0)) * a.w;
        auto fill = (a.action == seek ? t.lyrics.progress_fill : accent);
        c.pill(RectF(x, y - 2.f, x + a.w, y + 2.f), 2.f, t.lyrics.progress_track);
        if (position > x) {
            c.pill(RectF(x, y - 2.f, position, y + 2.f), 2.f, available ? fill : t.text.muted);
        }
        if (available) {
            c.dot(position, y, preview ? 4.6f : 3.4f + hovered, fill);
        }
    };

    auto duration = state.clock.duration();
    auto pos = state.clock.position(now);
    slider(L.playback[0], duration > 0 ? pos / duration : 0.0, enabled(state, seek), hot(1));
    if (L.showVolumeSlider) {
        slider(L.playback[playbackChildren - 1], state.audio ? state.audio.level : 0.0, enabled(state, volume), hot(playbackChildren));
    }

    if (duration > 0) {
        c.text(clockText(ui.preview(state, seek).value_or(pos / duration) * duration),
               captionFont.get(), toF(L.elapsed), t.text.muted);
        c.text(clockText(duration),
               captionFont.get(), toF(L.duration), t.text.muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    if (!L.immersive && (ui.full || (state.failed && state.failed == state.completed))) {
        c.text(ui.full ? L"Busy" : L"Try again",
               captionFont.get(), RectF(175.f, 63.f, 301.f, 76.f),
               t.controls.pending_indicator, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Transport and mixer buttons.
    for (int idx = 0; idx < playbackChildren; ++idx) {
        auto a = L.playback[idx];
        if (a.action == seek || a.action == volume) continue;
        bool available = enabled(state, a.action);
        float hovered = available ? hot(idx + 1) : 0.f;
        bool pressed = available && chrome.pressedChild == idx + 1;
        float cx = a.x + a.w * 0.5f, cy = a.y + a.h * 0.5f;
        auto fg = available ? t.text.primary : t.controls.disabled_fg;

        switch (a.action) {
        case shuffle: {
            bool on = available && state.shuffle.value_or(false);
            if (on) {
                c.pill(RectF(float(a.x), float(a.y), float(a.x + a.w), float(a.y + a.h)), 6.f, t.accents.accent_subtle);
                fg = accent;
            } else if (hovered > 0.f) {
                c.pill(RectF(float(a.x), float(a.y), float(a.x + a.w), float(a.y + a.h)), 6.f, t.controls.hover_bg, 0.75f * hovered);
            }
            c.text(L"\uE8B1", icons.get(),
                   RectF(cx - 12.f, cy - 12.f, cx + 12.f, cy + 12.f), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
            break;
        }
        case previous:
            if (pressed) c.dot(cx, cy, 12.f, t.controls.hover_bg);
            else if (hovered > 0.f) c.dot(cx, cy, 13.f, t.controls.hover_bg, 0.75f * hovered);
            c.drawSkip(cx, cy, false, fg);
            break;
        case play:
        {
            float radius = 15.5f + hovered;
            auto ink = available ? t.accents.on_accent : fg;
            auto fill = available ? accent : surface.surface;
            // Pressed changes the button, never the icon: the icon only follows confirmed state.
            if (pressed) {
                radius -= 1.5f;
                fill = mix(fill, surface.background, .22f);
            }
            if (motion_.playMoving(now) && motion_.style.ripple) {
                float p = motion_.playPhase(now), e = settle(p);
                c.ink->SetColor(color(accent, .55f * (1.f - e)));
                float ring = radius + 13.f * e;
                target->DrawEllipse(Ellipse(Point2F(cx, cy), ring, ring), c.ink.get(), 2.2f - 1.4f * e);
                radius *= 1.f - .12f * std::sin(3.14159265f * std::min(1.f, p * 2.f));
            }
            c.dot(cx, cy, radius, fill);
            c.drawPlayPause(cx, cy, state.status == Status::playing, ink, !L.immersive);
            break;
        }
        case next:
            if (pressed) c.dot(cx, cy, 12.f, t.controls.hover_bg);
            else if (hovered > 0.f) c.dot(cx, cy, 13.f, t.controls.hover_bg, 0.75f * hovered);
            c.drawSkip(cx, cy, true, fg);
            break;
        case mute:
            if (hovered > 0.f) c.pill(RectF(float(a.x), float(a.y), float(a.x + a.w), float(a.y + a.h)), 6.f, t.controls.hover_bg, 0.75f * hovered);
            c.drawSpeaker(cx - 1.f, cy, state.audio ? state.audio.level : 0.f,
                          state.audio.muted, fg, t.controls.pending_indicator);
            break;
        default:
            break;
        }
    }

    if (ui.focus > 0 && ui.focus <= fullscreenId && L.hasChild(ui.focus)) {
        auto a = L.childArea(ui.focus);
        c.ink->SetColor(color(t.controls.focus_ring));
        target->DrawRoundedRectangle(
            RoundedRect(RectF(float(a.x + 1), float(a.y + 1), float(a.x + a.w - 1), float(a.y + a.h - 1)), 6.f, 6.f),
            c.ink.get(),
            1.6f);
    }

    if (L.immersive || panel) {
        if (!L.immersive) {
            c.pill(RectF(11.f, float(height), float(width - 11), float(height) + 1.f), 0.5f, surface.border);
        }
        LyricsPanel fallbackPanel{L"LYRICS", L"", L"Waiting for track lyrics", L"", 0, 0, 0, true};
        LyricsPanel const& lp = panel ? *panel : fallbackPanel;

        if (!L.immersive) c.text(lp.label, captionFont.get(), toF(L.label), accent);
        c.pill(toF(L.offsetMinus), 5.f, surface.surface, L.immersive ? 0.78f : 1.0f);
        c.text(L"−", artistFont.get(), toF(L.offsetMinus), accent, DWRITE_TEXT_ALIGNMENT_CENTER);
        c.pill(toF(L.offsetReset), 5.f, surface.surface, L.immersive ? 0.78f : 1.0f);
        c.text(std::to_wstring(lp.offset) + L" ms", captionFont.get(), toF(L.offsetReset),
               t.text.muted, DWRITE_TEXT_ALIGNMENT_CENTER);
        c.pill(toF(L.offsetPlus), 5.f, surface.surface, L.immersive ? 0.78f : 1.0f);
        c.text(L"+", artistFont.get(), toF(L.offsetPlus), accent, DWRITE_TEXT_ALIGNMENT_CENTER);

        float arrived = motion_.viewIn(now);
        winrt::com_ptr<ID2D1Layer> veil;
        if (arrived < 1.f) {
            check_hresult(target->CreateLayer(veil.put()));
            target->PushLayer(LayerParameters(InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                              Matrix3x2F::Identity(), motion_.viewOpacity(now)), veil.get());
        }
        if (L.immersive && style.fullLyrics && !lp.message && lp.verses && !lp.verses->empty()) {
            drawPage(lp,t,style,now,toF(L.lyricsBox),chrome,L.resume);
        } else {
            page={};
            if (arrived < 1.f) target->SetTransform(Matrix3x2F::Translation(0.f, motion_.style.rise * (1.f - arrived)));
            lyrics(lp, t, style, now, visuals ? &visuals->lines : nullptr,
               toF(L.lyricsBox), L.immersive ? LyricSurface::Immersive : LyricSurface::Embedded,
               chrome.hoverLyric, chrome.lyricSeekEnabled, &hits_);
            target->SetTransform(Matrix3x2F::Identity());
        }
        if (veil) target->PopLayer();
    }

    // Painted in the player, with no window, focus or hit region of its own.
    if (chrome.showModeTip) {
        auto tip=modeTip(chrome.hoverChild,L.immersive,chrome.lyricsExpanded,chrome.floatingActive,chrome.fullscreen);
        if (!tip.empty()) {
            auto area=L.childArea(chrome.hoverChild);
            float x=std::clamp(area.x+area.w*.5f-76.f,8.f,L.w-160.f);
            float y=float(area.y+area.h)+2;
            auto bubble=RectF(x,y,x+152,y+22);
            c.pill(bubble,6,surface.surface.with_alpha(255));
            c.strokePill(bubble,6,t.accents.accent,1,.48f);
            c.text(tip,captionFont.get(),bubble,t.text.primary,DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    auto hr = target->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard();
        return false;
    }
    check_hresult(hr);
    return true;
}

std::optional<LyricHit> Renderer::hitTestLyric(float dipX, float dipY) const noexcept {
    for (auto const& hit : hits_) {
        if (dipX >= hit.rect.left && dipX <= hit.rect.right &&
            dipY >= hit.rect.top && dipY <= hit.rect.bottom) {
            return hit;
        }
    }
    return std::nullopt;
}

int Renderer::measureMaxFontDip(IDWriteFactory* dwriteFactory, int family, float availW, float availH) {
    if (!dwriteFactory || availW <= 8.f || availH <= 8.f) return 24;
    wchar_t const* face = family == 1 ? L"Georgia" : family == 2 ? L"Calibri" : L"Segoe UI";
    winrt::com_ptr<IDWriteTextFormat> fmt;
    if (FAILED(dwriteFactory->CreateTextFormat(
            face, nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, 100.f, L"en-US", fmt.put()))) {
        return 48;
    }
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    winrt::com_ptr<IDWriteTextLayout> hLayout, wLayout;
    if (FAILED(dwriteFactory->CreateTextLayout(L"Ag", 2, fmt.get(), 4000.f, 4000.f, hLayout.put())) ||
        FAILED(dwriteFactory->CreateTextLayout(L"Wave", 4, fmt.get(), 4000.f, 4000.f, wLayout.put()))) {
        return 48;
    }
    DWRITE_TEXT_METRICS hm{}, wm{};
    if (FAILED(hLayout->GetMetrics(&hm)) || FAILED(wLayout->GetMetrics(&wm)) ||
        hm.height <= 1.f || wm.width <= 1.f) {
        return 48;
    }
    float byH = (availH * 0.94f) / (hm.height / 100.f);
    float byW = (availW * 0.92f) / (wm.width / 100.f);
    return std::clamp(int(std::floor(std::min(byH, byW))), 24, 320);
}

int Renderer::adaptiveOverlayMaxDip(Appearance const& a, IDWriteFactory* dwriteFactory) {
    winrt::com_ptr<IDWriteFactory> local;
    if (!dwriteFactory) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(local.put())))) {
            return 120;
        }
        dwriteFactory = local.get();
    }
    float availW = std::max(80.f, float(a.w) - 44.f);
    float availH = std::max(48.f, float(a.h) - 24.f);
    return measureMaxFontDip(dwriteFactory, a.family, availW, availH);
}

void Renderer::lyrics(
    LyricsPanel const& panel,
    theme::ResolvedTheme const& t,
    Appearance const& a,
    Time now,
    LyricMotion const* motion,
    D2D1_RECT_F rect,
    LyricSurface mode,
    int hoverLyric,
    bool allowSeek,
    std::vector<LyricHit>* outHits) {
    bool floating = (mode == LyricSurface::Floating);
    bool immersive = (mode == LyricSurface::Immersive);
    Canvas c(factory.get(), target.get(), fonts.get());
    float w = rect.right - rect.left, h = rect.bottom - rect.top;
    if (w <= 1.f || h <= 1.f) return;
    bool outline = floating && a.backdrop < 80;
    float haloPad = outline ? 2.f : 0.f;
    float availW = std::max(1.f, w - haloPad * 2.f);
    float availH = std::max(1.f, h - haloPad * 2.f);
    auto align = a.alignment == 0 ? DWRITE_TEXT_ALIGNMENT_LEADING
               : a.alignment == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER
                                  : DWRITE_TEXT_ALIGNMENT_TRAILING;

    auto prevMode = target->GetTextAntialiasMode();
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);

    auto tryLayout = [&](std::wstring_view text, theme::TypographyStyle style, float maxW, float maxH,
                         bool forceWrapFallback = false) -> std::pair<winrt::com_ptr<IDWriteTextLayout>, DWRITE_TEXT_METRICS> {
        auto f = c.format(style, true);
        f->SetTextAlignment(align);
        if (forceWrapFallback) f->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
        winrt::com_ptr<IDWriteTextLayout> layout;
        check_hresult(fonts->CreateTextLayout(text.data(), UINT32(text.size()), f.get(), maxW, maxH, layout.put()));
        DWRITE_TEXT_METRICS m{};
        check_hresult(layout->GetMetrics(&m));
        if (!forceWrapFallback) {
            if (m.height > maxH + 0.35f || m.width > maxW + 0.35f) return {nullptr, m};
            UINT32 lc{};
            layout->GetLineMetrics(nullptr, 0, &lc);
            if (lc > 0) {
                std::vector<DWRITE_LINE_METRICS> lms(lc);
                if (SUCCEEDED(layout->GetLineMetrics(lms.data(), lc, &lc))) {
                    for (UINT32 i = 0; i < lc; ++i) {
                        if (lms[i].isTrimmed) return {nullptr, m};
                    }
                }
            }
        }
        return {layout, m};
    };

    struct FittedRow {
        winrt::com_ptr<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS metrics{};
        float sizeDip{};
    };

    auto fitRow = [&](std::wstring const& text, theme::TypographyStyle baseStyle,
                      float minDip, float maxDip, float maxW, float maxH) -> FittedRow {
        if (text.empty()) return {nullptr, {}, maxDip};
        float lo = std::min(minDip, maxDip);
        float hi = std::max(minDip, maxDip);
        auto fullStyle = baseStyle;
        fullStyle.size_dip = hi;
        if (auto direct = tryLayout(text, fullStyle, maxW, maxH); direct.first) {
            return {direct.first, direct.second, hi};
        }
        winrt::com_ptr<IDWriteTextLayout> bestLayout;
        DWRITE_TEXT_METRICS bestMetrics{};
        float bestSize = lo;
        for (int iter = 0; iter < 14; ++iter) {
            float mid = 0.5f * (lo + hi);
            auto st = baseStyle;
            st.size_dip = mid;
            auto res = tryLayout(text, st, maxW, maxH);
            if (res.first) {
                bestLayout = res.first;
                bestMetrics = res.second;
                bestSize = mid;
                lo = mid;
            } else {
                hi = mid;
            }
        }
        if (!bestLayout) {
            auto st = baseStyle;
            st.size_dip = lo;
            auto fb = tryLayout(text, st, maxW, maxH, true);
            bestLayout = fb.first;
            bestMetrics = fb.second;
            bestMetrics.height = std::min(bestMetrics.height, maxH);
            bestSize = lo;
        }
        return {bestLayout, bestMetrics, bestSize};
    };

    auto drawRow = [&](IDWriteTextLayout* layout, DWRITE_TEXT_METRICS const& m, float y, Color fg, float alpha,
                       LyricsPanel const* line, int kind, std::optional<int64_t> seekMs, bool recordHit) {
        if (!layout || alpha <= 0) return;
        float topY = rect.top + haloPad + y;
        auto loc = Point2F(rect.left + haloPad, topY);
        float leftDip = std::max(rect.left, rect.left + haloPad + m.left - 8.f);
        float rightDip = std::min(rect.right, rect.left + haloPad + m.left + std::max(m.width, 1.f) + 8.f);
        D2D1_RECT_F hitRect = RectF(leftDip, std::max(rect.top, topY - 1.5f),
                                    rightDip, std::min(rect.bottom, topY + m.height + 1.5f));
        bool seekable = recordHit && allowSeek && !panel.message && seekMs.has_value();
        if (recordHit && seekable && outHits) {
            outHits->push_back({hitRect, *seekMs, panel.session, panel.track, kind});
        }
        float drawAlpha = alpha;
        if (seekable && hoverLyric == kind) {
            c.pill(hitRect, 6.f, t.controls.hover_bg, floating ? 0.50f : 0.68f);
            drawAlpha = std::min(1.0f, alpha + 0.28f);
        }
        bool glow = !panel.message && kind == 1 && a.lyricGlow != 0 && a.glowIntensity > 0;
        if (glow) {
            float gs = (std::clamp(a.glowIntensity, 0, 100) / 100.f) * drawAlpha;
            Color glowHue = t.is_dark
                ? mix(fg, t.accents.accent, 0.42f)
                : mix(t.accents.accent, Color::from_rgb24(0xffffff), 0.20f);
            if (!(floating && a.backdrop == 0)) {
                float textCx = loc.x + m.left + m.width * 0.5f;
                float textCy = loc.y + m.top + m.height * 0.5f;
                float radX = std::min(availW * 0.50f, std::max(52.f, m.width * 0.62f + 28.f));
                float radY = std::min(availH * 0.48f, std::max(26.f, m.height * 1.15f + 18.f));
                float bloomAlpha = (t.is_dark ? 0.16f : 0.11f) * gs;
                D2D1_GRADIENT_STOP bloomStops[6]{
                    {0.00f, ColorF(glowHue.to_rgb24(), bloomAlpha)},
                    {0.20f, ColorF(glowHue.to_rgb24(), bloomAlpha * 0.84f)},
                    {0.40f, ColorF(glowHue.to_rgb24(), bloomAlpha * 0.52f)},
                    {0.62f, ColorF(glowHue.to_rgb24(), bloomAlpha * 0.22f)},
                    {0.82f, ColorF(glowHue.to_rgb24(), bloomAlpha * 0.05f)},
                    {1.00f, ColorF(glowHue.to_rgb24(), 0.00f)},
                };
                winrt::com_ptr<ID2D1GradientStopCollection> bloomCol;
                check_hresult(target->CreateGradientStopCollection(bloomStops, 6, D2D1_GAMMA_1_0, D2D1_EXTEND_MODE_CLAMP, bloomCol.put()));
                winrt::com_ptr<ID2D1RadialGradientBrush> bloomBrush;
                check_hresult(target->CreateRadialGradientBrush(
                    RadialGradientBrushProperties(Point2F(textCx, textCy), Point2F(0.f, 0.f), radX, radY),
                    bloomCol.get(),
                    bloomBrush.put()));
                target->FillEllipse(Ellipse(Point2F(textCx, textCy), radX, radY), bloomBrush.get());
            }
            if (t.is_dark) {
                c.ink->SetColor(color(glowHue, 0.11f * gs));
                for (auto shift : {Point2F(-1.4f, 0), Point2F(1.4f, 0), Point2F(0, -1.4f), Point2F(0, 1.4f)})
                    target->DrawTextLayout(Point2F(loc.x + shift.x, loc.y + shift.y), layout, c.ink.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }
        if (outline) {
            auto halo = t.is_dark ? ColorF(0x030509, 0.92f * drawAlpha) : ColorF(0xffffff, 0.94f * drawAlpha);
            c.ink->SetColor(halo);
            for (auto shift : {Point2F(-1, 0), Point2F(1, 0), Point2F(0, -1), Point2F(0, 1), Point2F(0, 2)})
                target->DrawTextLayout(Point2F(loc.x + shift.x, loc.y + shift.y), layout, c.ink.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        winrt::com_ptr<ID2D1SolidColorBrush> highlight;
        if (line && line->length && uint64_t(line->start) + line->length <= line->current.size()) {
            check_hresult(target->CreateSolidColorBrush(color(t.lyrics.active_word, drawAlpha), highlight.put()));
            check_hresult(layout->SetDrawingEffect(highlight.get(), {line->start, line->length}));
        }
        c.ink->SetColor(color(fg, drawAlpha));
        target->DrawTextLayout(loc, layout, c.ink.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };

    auto mainStyle = (floating || immersive) ? t.typography.lyric_overlay : t.typography.lyric_active;
    if (immersive && a.fitToWindow == 0 && availH < 240.f) {
        mainStyle.size_dip = std::min(mainStyle.size_dip, std::max(18.f, availH * 0.14f));
    }
    auto contextStyle = t.typography.lyric_context;
    if (!floating && !immersive) contextStyle.size_dip = std::min(contextStyle.size_dip, 12.5f);

    float gap = immersive
        ? std::clamp(availH * 0.06f, float(a.spacing) * 0.9f, 26.f)
        : float(a.spacing) * (floating ? 1.f : 0.45f);
    float contextH = 0.f;
    bool neighbors = false;
    float available = availH;
    float fitMaxDip = mainStyle.size_dip;

    if (a.fitToWindow != 0) {
        neighbors = false;
        contextH = 0.f;
        available = availH;
        fitMaxDip = std::min(360.f, std::max(28.f, std::max(availH * 1.15f, float(measureMaxFontDip(fonts.get(), a.family, availW, availH)))));
    } else if (a.context && !panel.message) {
        auto tryContext = [&](float ctxSize) -> bool {
            auto st = contextStyle;
            st.size_dip = ctxSize;
            auto probe = fitRow(L"Ag", st, 9.f, st.size_dip, availW, availH * 0.25f);
            float candH = std::min(availH * 0.22f, probe.metrics.height);
            float rem = availH - 2.f * (gap + candH);
            if (rem < mainStyle.size_dip * 1.25f) return false;
            auto activeProbe = panel.current.empty() ? FittedRow{} : fitRow(panel.current, mainStyle, mainStyle.size_dip, mainStyle.size_dip, availW, rem);
            if (!panel.current.empty() && activeProbe.sizeDip < mainStyle.size_dip - 0.1f && rem < availH * 0.85f) return false;
            if (!panel.current.empty() && !tryLayout(panel.current, mainStyle, availW, rem).first) return false;
            contextStyle = st;
            contextH = candH;
            available = rem;
            return true;
        };
        if (tryContext(contextStyle.size_dip)) {
            neighbors = true;
        } else if (float slim = std::min(contextStyle.size_dip, std::max(10.5f, availH * 0.13f)); slim < contextStyle.size_dip - 0.5f && tryContext(slim)) {
            neighbors = true;
        }
    }
    lastNeighbors_ = neighbors;

    auto group = [&](LyricsPanel const& p, float opacity, float travel, bool recordHits) {
        if (opacity <= 0) return;
        auto style = p.message ? contextStyle : mainStyle;
        float minAllowed = (a.fitToWindow != 0 || p.message) ? 8.f : 10.f;
        float maxAllowed = p.message ? contextStyle.size_dip : fitMaxDip;
        auto fitted = fitRow(p.current, style, minAllowed, maxAllowed, availW, available);
        if (recordHits) lastCurrentSize_ = fitted.sizeDip;
        float lh = std::min(fitted.metrics.height, available);
        float cy = (availH - lh) * 0.5f + travel;
        auto active = floating ? t.lyrics.overlay_text : t.lyrics.active_line;
        if (p.current == L"♪" || p.current == L"Instrumental") active = t.lyrics.instrumental_hint;
        drawRow(fitted.layout.get(), fitted.metrics, cy, active, opacity, &p, 1, p.currentMs, recordHits);
        if (neighbors) {
            float alpha = opacity * t.opacity.inactive_lyric_opacity;
            if (!p.previous.empty()) {
                auto prev = fitRow(p.previous, contextStyle, 9.f, contextStyle.size_dip, availW, contextH);
                float ph = std::min(prev.metrics.height, contextH);
                drawRow(prev.layout.get(), prev.metrics, cy - gap - ph,
                        floating ? t.lyrics.overlay_text_secondary : t.lyrics.previous_line, alpha, nullptr, 0, p.previousMs, recordHits);
            }
            if (!p.next.empty()) {
                auto upcoming = fitRow(p.next, contextStyle, 9.f, contextStyle.size_dip, availW, contextH);
                drawRow(upcoming.layout.get(), upcoming.metrics, cy + lh + gap,
                        floating ? t.lyrics.overlay_text_secondary : t.lyrics.upcoming_line, alpha, nullptr, 2, p.nextMs, recordHits);
            }
        }
    };

    float u = motion ? motion->reveal.at(now) : 1.f;
    float distance = ((floating || immersive) ? 14.f : 7.f) * t.motion.duration_scale;
    if (a.fitToWindow == 0 && u < 1 && neighbors && motion->old.current == panel.previous && motion->old.next == panel.current) {
        auto interpolate = [&](std::wstring const& text, float emphasis) {
            auto style = contextStyle;
            style.size_dip = mix(contextStyle.size_dip, mainStyle.size_dip, emphasis);
            style.weight = emphasis > 0.5f ? mainStyle.weight : contextStyle.weight;
            return fitRow(text, style, 9.f, style.size_dip, availW, mix(contextH, available, emphasis));
        };
        auto last = interpolate(panel.previous, 1 - u);
        auto cur = interpolate(panel.current, u);
        lastCurrentSize_ = cur.sizeDip;
        float lh = std::min(last.metrics.height, available);
        float nh = std::min(cur.metrics.height, available);
        float y = availH * 0.5f - mix(lh * 0.5f, lh + gap + nh * 0.5f, u);
        float alpha = t.opacity.inactive_lyric_opacity;
        auto primary = floating ? t.lyrics.overlay_text : t.lyrics.active_line;
        auto prior = floating ? t.lyrics.overlay_text_secondary : t.lyrics.previous_line;
        auto future = floating ? t.lyrics.overlay_text_secondary : t.lyrics.upcoming_line;
        drawRow(last.layout.get(), last.metrics, y, mix(primary, prior, u), mix(1, alpha, u), nullptr, 0, panel.previousMs, true);
        drawRow(cur.layout.get(), cur.metrics, y + lh + gap, mix(future, primary, u), mix(alpha, 1, u), &panel, 1, panel.currentMs, true);
        auto top = fitRow(motion->old.previous, contextStyle, 9.f, contextStyle.size_dip, availW, contextH);
        auto bottom = fitRow(panel.next, contextStyle, 9.f, contextStyle.size_dip, availW, contextH);
        float th = std::min(top.metrics.height, contextH);
        drawRow(top.layout.get(), top.metrics, y - gap - th, prior, alpha * (1 - u), nullptr, 0, std::nullopt, false);
        drawRow(bottom.layout.get(), bottom.metrics, y + lh + 2 * gap + nh, future, alpha * u, nullptr, 2, panel.nextMs, true);
    } else {
        // An interrupted scroll, a seek or a gap has no shared pair of
        // rows. Keep the new word readable from frame zero. Never replay
        // the obsolete highlight on top of it, including in fit mode.
        group(panel,.82f+.18f*u,distance*.48f*(1-u),true);
    }
    target->PopAxisAlignedClip();
    target->SetTextAntialiasMode(prevMode);
}

bool Renderer::drawFloating(
    UINT w,
    UINT h,
    UINT dpi,
    Visuals const& v,
    Time now,
    OverlayRenderState const& overlayState) {
    hits_.clear();
    floatingTarget = true;
    bitmap(w, h, dpi);
    auto t = v.sample(now);
    auto size = target->GetSize();
    Canvas c(factory.get(), target.get(), fonts.get());
    target->BeginDraw();
    target->Clear(ColorF(0, 0.f));

    const bool passiveHoverEdit = !overlayState.editing && !overlayState.passThrough && overlayState.hovered;
    const BYTE backdropAlpha = overlayState.editing
                                   ? BYTE(std::max(220, 255 * v.look.backdrop / 100))
                                   : BYTE(255 * v.look.backdrop / 100);

    if (backdropAlpha > 0) {
        drawAmbientBackground(
            target.get(),
            RectF(1.f, 1.f, size.width - 1.f, size.height - 1.f),
            16.f,
            backdropAlpha,
            mix(t.surfaces.background, t.lyrics.overlay_surface, 0.14f),
            t,
            v.look,
            &v,
            now);
        c.strokePill(
            RectF(1, 1, size.width - 1, size.height - 1),
            16.f,
            overlayState.editing ? t.accents.accent : t.surfaces.border,
            overlayState.editing ? 1.8f : 1.0f,
            overlayState.editing ? 0.95f : 0.55f);
    }

    float lyricTop = 10.f;
    if (overlayState.editing) {
        lyricTop = 32.f;
        auto badgeFont = c.format(t.typography.caption);
        auto iconFont = c.format({"Segoe MDL2 Assets", 11.5f});
        std::wstring_view modeText = overlayState.passThrough
                                         ? L"EDITING  ·  Drag to move  ·  Done resumes click-through"
                                         : L"EDITING  ·  Drag to move  ·  Corner to resize";
        c.pill(RectF(10.f, 7.f, std::max(100.f, size.width - 172.f), 27.f), 6.f, t.surfaces.surface, 0.90f);
        c.text(modeText, badgeFont.get(),
               RectF(18.f, 7.f, std::max(96.f, size.width - 176.f), 27.f),
               t.text.primary);

        // Settings gear, Reset button & Done button.
        D2D1_RECT_F gearRect = RectF(size.width - 166.f, 7.f, size.width - 142.f, 27.f);
        c.pill(gearRect, 6.f,
               overlayState.hoverButton == 3 ? t.controls.hover_bg : t.controls.interactive_bg);
        c.text(L"\uE713", iconFont.get(), gearRect,
               overlayState.hoverButton == 3 ? t.text.primary : t.controls.interactive_fg,
               DWRITE_TEXT_ALIGNMENT_CENTER);

        D2D1_RECT_F restoreRect = RectF(size.width - 138.f, 7.f, size.width - 74.f, 27.f);
        c.pill(restoreRect, 6.f,
               overlayState.hoverButton == 2 ? t.controls.hover_bg : t.controls.interactive_bg);
        c.text(L"Reset", badgeFont.get(), restoreRect, t.controls.interactive_fg, DWRITE_TEXT_ALIGNMENT_CENTER);

        D2D1_RECT_F doneRect = RectF(size.width - 68.f, 7.f, size.width - 10.f, 27.f);
        c.pill(doneRect, 6.f, t.accents.accent, overlayState.hoverButton == 1 ? 0.88f : 1.0f);
        c.text(L"Done", badgeFont.get(), doneRect, t.accents.on_accent, DWRITE_TEXT_ALIGNMENT_CENTER);

        // Corner resize grip lines.
        c.line(size.width - 14.f, size.height - 6.f, size.width - 6.f, size.height - 14.f, t.accents.accent, 1.5f);
        c.line(size.width - 9.f, size.height - 6.f, size.width - 6.f, size.height - 9.f, t.accents.accent, 1.5f);
    } else if (passiveHoverEdit) {
        auto badgeFont = c.format(t.typography.caption);
        auto iconFont = c.format({"Segoe MDL2 Assets", 11.0f});
        D2D1_RECT_F gearRect = RectF(size.width - 86.f, 7.f, size.width - 64.f, 25.f);
        c.pill(gearRect, 6.f,
               overlayState.hoverButton == 3 ? t.controls.hover_bg : t.surfaces.surface,
               overlayState.hoverButton == 3 ? 0.96f : 0.88f);
        c.strokePill(gearRect, 6.f, t.surfaces.border, 1.0f, 0.7f);
        c.text(L"\uE713", iconFont.get(), gearRect,
               overlayState.hoverButton == 3 ? t.text.primary : t.text.secondary,
               DWRITE_TEXT_ALIGNMENT_CENTER);

        D2D1_RECT_F editRect = RectF(size.width - 60.f, 7.f, size.width - 10.f, 25.f);
        c.pill(editRect, 6.f,
               overlayState.hoverButton == 1 ? t.accents.accent : t.surfaces.surface,
               overlayState.hoverButton == 1 ? 0.95f : 0.88f);
        c.strokePill(editRect, 6.f, t.surfaces.border, 1.0f, 0.7f);
        c.text(L"Edit", badgeFont.get(), editRect,
               overlayState.hoverButton == 1 ? t.accents.on_accent : t.text.secondary,
               DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    bool canSeek = !overlayState.editing && !overlayState.passThrough && overlayState.lyricSeekEnabled;
    lyrics(v.lines.current, t, v.look, now, &v.lines,
           RectF(22.f, lyricTop, size.width - 22.f, size.height - 10.f), LyricSurface::Floating,
           overlayState.hoverLyric, canSeek, &hits_);

    auto hr = target->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard();
        return false;
    }
    check_hresult(hr);
    return true;
}

bool Renderer::hasInk() const {
    WICRect region{114, 8, 174, 22};
    std::array<uint32_t, 174 * 22> pixels{};
    check_hresult(buffer->CopyPixels(&region, 174 * 4, sizeof(pixels), reinterpret_cast<BYTE*>(pixels.data())));
    return std::any_of(pixels.begin(), pixels.end(), [&](auto p) { return p != pixels.front(); });
}
}
