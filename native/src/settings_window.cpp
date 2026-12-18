#include "settings_window.h"
#include "brand.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <dwmapi.h>
#include <windowsx.h>

namespace wave {
using namespace D2D1;
using winrt::check_hresult;
using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------- geometry

float SettingsFrame::nav() const noexcept {
    return mode == Mode::Wide ? 196.f : 56.f;
}
float SettingsFrame::contentLeft() const noexcept {
    return nav() + (mode == Mode::Wide ? 16.f : 14.f);
}
float SettingsFrame::contentRight() const noexcept {
    return float(width) - (mode == Mode::Wide ? 16.f : 14.f);
}

SettingsFrame SettingsFrame::fit(int availableWidth, int availableHeight) noexcept {
    SettingsFrame f;
    f.height = std::clamp(availableHeight, 240, SettingsWindow::windowHeight);
    if (availableWidth >= 720) {
        f.mode = Mode::Wide;
        f.width = std::min(availableWidth, SettingsWindow::windowWidth);
    } else {
        f.mode = Mode::Compact;
        f.width = std::clamp(availableWidth, 420, 620);
    }
    return f;
}

SettingsFrame SettingsFrame::forWorkArea(RECT const& workPx, UINT dpi) noexcept {
    if (!dpi) dpi = 96;
    constexpr int margin = 8;
    int w = int((workPx.right - workPx.left) * 96LL / dpi) - 2 * margin;
    int h = int((workPx.bottom - workPx.top) * 96LL / dpi) - 2 * margin;
    return fit(w, h);
}

namespace {

D2D1_COLOR_F toColor(theme::Color c, float opacity = 1.0f) {
    return ColorF(c.to_rgb24(), c.a_f() * opacity);
}

constexpr wchar_t const* kCategoryNames[int(SettingsCategory::Count)] = {
    L"General", L"Appearance", L"Lyrics", L"Floating", L"Typography", L"Animations"
};
// Segoe MDL2 Assets, the icon font the player already uses.
constexpr wchar_t const* kCategoryGlyphs[int(SettingsCategory::Count)] = {
    L"", L"", L"", L"", L"", L""
};

constexpr float kHeader = SettingsFrame::headerHeight;

// One-shot: how long drawing resources stay warm after Settings is closed.
constexpr UINT_PTR kReleaseTimer = 1;
constexpr UINT kReleaseDelayMs = 60000;

bool ptIn(D2D1_RECT_F r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_RECT_F closeRect(SettingsFrame const& f) {
    float right = float(f.width) - 12.f;
    return RectF(right - 32.f, 12.f, right, 44.f);
}

D2D1_RECT_F sidebarItemRect(SettingsFrame const& f, int idx) {
    if (f.mode == SettingsFrame::Mode::Wide) {
        float top = 80.f + float(idx) * 44.f;
        return RectF(12.f, top, f.nav() - 12.f, top + 40.f);
    }
    float pitch = std::clamp((float(f.height) - 56.f) / 6.f, 30.f, 46.f);
    float top = 10.f + float(idx) * pitch;
    return RectF(8.f, top, f.nav() - 8.f, top + pitch - 4.f);
}

D2D1_RECT_F resetSidebarRect(SettingsFrame const& f) {
    float bottom = float(f.height) - 10.f;
    if (f.mode == SettingsFrame::Mode::Wide) return RectF(12.f, bottom - 38.f, f.nav() - 12.f, bottom);
    return RectF(8.f, bottom - 34.f, f.nav() - 8.f, bottom);
}

struct ConfirmRects { D2D1_RECT_F card, text, cancel, accept; };
ConfirmRects confirmRects(SettingsFrame const& f) {
    float w = std::min(392.f, float(f.width) - 24.f);
    float h = std::min(222.f, float(f.height) - 16.f);
    float l = (float(f.width) - w) * .5f, t = (float(f.height) - h) * .5f;
    ConfirmRects r{};
    r.card = RectF(l, t, l + w, t + h);
    r.accept = RectF(l + w - 20.f - 140.f, t + h - 54.f, l + w - 20.f, t + h - 18.f);
    r.cancel = RectF(r.accept.left - 110.f, r.accept.top, r.accept.left - 10.f, r.accept.bottom);
    r.text = RectF(l + 22.f, t + 50.f, l + w - 22.f, r.accept.top - 8.f);
    return r;
}

struct ScrollBar {
    float max{}, x{}, top{}, bottom{}, thumb{}, length{};
    bool visible() const { return max > 0.f; }
};
ScrollBar scrollBar(std::vector<SettingsRow> const& rows, SettingsFrame const& f, float scroll) {
    ScrollBar s;
    s.max = SettingsWindow::maxScroll(rows, f);
    if (s.max <= 0.f) return s;
    s.x = float(f.width) - 7.f;
    s.top = kHeader + 4.f;
    s.bottom = float(f.height) - 8.f;
    float track = s.bottom - s.top, view = float(f.height) - kHeader;
    s.length = std::clamp(track * view / (view + s.max), 28.f, track);
    s.thumb = s.top + (track - s.length) * std::clamp(scroll / s.max, 0.f, 1.f);
    return s;
}

std::wstring formatOffsetLabel(int offsetMs) {
    if (offsetMs > 0) return L"+" + std::to_wstring(offsetMs) + L" ms";
    return std::to_wstring(offsetMs) + L" ms";
}

// ---------------------------------------------------------------- painting

struct Palette {
    theme::Color nav, stage, stageEdge, card, hairline, control, controlHover, track, danger, dangerText;
};

Palette makePalette(theme::ResolvedTheme const& t) {
    auto black = theme::Color::from_rgb24(0x000000);
    auto white = theme::Color::from_rgb24(0xffffff);
    Palette p{};
    auto bg = t.surfaces.background.with_alpha(255);
    auto accent = t.accents.accent;
    if (t.is_dark) {
        // theme::mix blends in linear light, so small weights are already visible.
        p.nav = mix(bg, black, .30f);
        p.stage = mix(mix(bg, black, .42f), accent, .006f);
        p.stageEdge = mix(mix(bg, black, .10f), accent, .030f);
        p.card = mix(bg, white, .010f);
        p.hairline = mix(bg, white, .026f);
        p.control = mix(bg, white, .026f);
        p.controlHover = mix(bg, white, .048f);
        p.track = mix(bg, white, .042f);
        p.danger = theme::Color::from_rgb24(0xC93C4A);
    } else {
        p.nav = mix(bg, black, .045f);
        p.stage = mix(mix(bg, black, .075f), accent, .055f);
        p.stageEdge = mix(mix(bg, black, .03f), accent, .12f);
        p.card = mix(bg, white, .78f);
        p.hairline = mix(bg, black, .075f);
        p.control = mix(bg, black, .055f);
        p.controlHover = mix(bg, black, .105f);
        p.track = mix(bg, black, .11f);
        p.danger = theme::Color::from_rgb24(0xB3261E);
    }
    p.dangerText = white;
    return p;
}

struct DrawCtx {
    ID2D1RenderTarget* rt;
    IDWriteFactory* fonts;
    winrt::com_ptr<ID2D1SolidColorBrush> brush;

    DrawCtx(ID2D1RenderTarget* target, IDWriteFactory* wr) : rt(target), fonts(wr) {
        check_hresult(rt->CreateSolidColorBrush(ColorF(0xffffff), brush.put()));
    }

    void fillRound(D2D1_RECT_F r, float rad, theme::Color c, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->FillRoundedRectangle(RoundedRect(r, rad, rad), brush.get());
    }

    // Three colors blended smoothly from x0 to x1. Equal colors are drawn flat, exactly as fillRound would.
    void fillRamp(D2D1_RECT_F r, float rad, std::array<theme::Color, 3> const& stops, float x0, float x1, float alpha = 1.0f) {
        if (stops[0].to_rgb24() == stops[1].to_rgb24() && stops[1].to_rgb24() == stops[2].to_rgb24()) {
            fillRound(r, rad, stops[0], alpha);
            return;
        }
        D2D1_GRADIENT_STOP g[3];
        for (int i = 0; i < 3; ++i) g[i] = {float(i) * .5f, toColor(stops[size_t(i)])};
        winrt::com_ptr<ID2D1GradientStopCollection> collection;
        winrt::com_ptr<ID2D1LinearGradientBrush> ramp;
        check_hresult(rt->CreateGradientStopCollection(g, 3, collection.put()));
        check_hresult(rt->CreateLinearGradientBrush(LinearGradientBrushProperties(Point2F(x0, 0.f), Point2F(x1, 0.f)),
                                                    collection.get(), ramp.put()));
        ramp->SetOpacity(alpha);
        rt->FillRoundedRectangle(RoundedRect(r, rad, rad), ramp.get());
    }

    void strokeRound(D2D1_RECT_F r, float rad, theme::Color c, float w = 1.0f, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->DrawRoundedRectangle(RoundedRect(r, rad, rad), brush.get(), w);
    }

    void dot(float cx, float cy, float rad, theme::Color c, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->FillEllipse(Ellipse(Point2F(cx, cy), rad, rad), brush.get());
    }

    void ring(float cx, float cy, float rad, theme::Color c, float w = 1.0f, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->DrawEllipse(Ellipse(Point2F(cx, cy), rad, rad), brush.get(), w);
    }

    void line(float x1, float y1, float x2, float y2, theme::Color c, float w = 1.5f, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->DrawLine(Point2F(x1, y1), Point2F(x2, y2), brush.get(), w);
    }

    winrt::com_ptr<IDWriteTextFormat> format(std::string const& family, float size,
                                             theme::FontWeight weight = theme::FontWeight::regular, bool wrap = false) {
        auto face = winrt::to_hstring(family);
        winrt::com_ptr<IDWriteTextFormat> fmt;
        check_hresult(fonts->CreateTextFormat(
            face.c_str(), nullptr, DWRITE_FONT_WEIGHT(weight), DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", fmt.put()));
        fmt->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER};
            winrt::com_ptr<IDWriteInlineObject> ellipsis;
            check_hresult(fonts->CreateEllipsisTrimmingSign(fmt.get(), ellipsis.put()));
            fmt->SetTrimming(&trim, ellipsis.get());
        }
        return fmt;
    }

    void text(std::wstring_view str, IDWriteTextFormat* fmt, D2D1_RECT_F rect, theme::Color c,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, float alpha = 1.0f,
              DWRITE_PARAGRAPH_ALIGNMENT vertical = DWRITE_PARAGRAPH_ALIGNMENT_CENTER) {
        if (str.empty() || rect.right <= rect.left || rect.bottom <= rect.top) return;
        brush->SetColor(toColor(c, alpha));
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(vertical);
        rt->DrawText(str.data(), UINT32(str.size()), fmt, rect, brush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void toggle(D2D1_RECT_F hit, bool on, bool enabled, bool hovered, bool focused,
                theme::ResolvedTheme const& t, Palette const& p) {
        float cx = (hit.left + hit.right) * .5f, cy = (hit.top + hit.bottom) * .5f;
        auto r = RectF(cx - 20.f, cy - 11.f, cx + 20.f, cy + 11.f);
        // A disabled switch keeps its track and knob position. Only its strength drops.
        float alpha = enabled ? 1.f : .42f;
        if (on) {
            fillRound(r, 11.f, t.accents.accent, alpha);
            dot(r.right - 11.f, cy, 8.f, t.accents.on_accent, enabled ? 1.f : .75f);
        } else {
            fillRound(r, 11.f, hovered ? p.controlHover : p.control, alpha);
            strokeRound(RectF(r.left + .75f, r.top + .75f, r.right - .75f, r.bottom - .75f), 10.25f,
                        t.text.muted, 1.5f, enabled ? .85f : .38f);
            dot(r.left + 11.f, cy, 6.5f, t.text.secondary, enabled ? 1.f : .42f);
        }
        if (focused) strokeRound(RectF(r.left - 3.5f, r.top - 3.5f, r.right + 3.5f, r.bottom + 3.5f), 14.5f, t.controls.focus_ring, 1.6f);
    }
};

struct Scene {
    ID2D1RenderTarget* rt;
    IDWriteFactory* fonts;
    UINT dpi;
    ID2D1Bitmap* mark;
    SettingsFrame frame;
    float scroll;
    SettingsCategory category;
    Settings const& settings;
    Visuals const& visuals;
    int offsetMs;
    bool overlayEditing;
    int maxFontDip;
    SettingsWindow::FocusZone focusZone;
    bool focusVisible;
    int focusRow, focusSub;
    int hoverSidebar, hoverRow, hoverSub;
    bool hoverClose, hoverReset;
    bool confirmingReset;
    int confirmFocus, hoverConfirm;
    int numericEditRow;
    std::wstring_view numericText;
};

// Where lyrics appear, as geometry rather than a picture of the player, so it
// stays true when the player is redesigned.
void drawModeArt(DrawCtx& c, SettingsRow::Art art, D2D1_RECT_F box, bool on,
                 theme::ResolvedTheme const& t, Palette const& p) {
    using Art = SettingsRow::Art;
    float x = box.left, y = box.top, w = box.right - box.left, h = box.bottom - box.top;
    auto lyric = on ? t.accents.accent : t.text.secondary;
    auto chrome = t.text.muted;
    auto bar = [&](float cx, float cy, float len, float thick, theme::Color color, float alpha) {
        c.fillRound(RectF(cx - len * .5f, cy - thick * .5f, cx + len * .5f, cy + thick * .5f), thick * .5f, color, alpha);
    };
    c.fillRound(box, 10.f, p.stage);
    c.strokeRound(box, 10.f, on ? t.accents.accent : p.hairline, on ? 1.5f : 1.f, on ? .75f : 1.f);
    float cx = x + w * .5f;
    if (art == Art::InPlayer) {
        // One window: controls on top, lyrics underneath.
        auto win = RectF(x + 16.f, y + 8.f, x + w - 16.f, y + h - 8.f);
        c.fillRound(win, 6.f, p.control);
        c.fillRound(RectF(win.left + 6.f, win.top + 6.f, win.left + 19.f, win.top + 19.f), 3.f, chrome, .55f);
        c.fillRound(RectF(win.left + 24.f, win.top + 8.f, win.right - 9.f, win.top + 11.f), 1.5f, chrome, .55f);
        c.fillRound(RectF(win.left + 24.f, win.top + 15.f, win.right - 22.f, win.top + 18.f), 1.5f, chrome, .35f);
        c.line(win.left + 6.f, win.top + 25.f, win.right - 6.f, win.top + 25.f, chrome, 1.f, .3f);
        float mid = (win.top + 25.f + win.bottom) * .5f;
        bar(cx, mid - 8.f, w * .30f, 3.f, lyric, .38f);
        bar(cx, mid, w * .46f, 4.5f, lyric, 1.f);
        bar(cx, mid + 8.f, w * .36f, 3.f, lyric, .38f);
    } else if (art == Art::Immersive) {
        // The whole window is lyrics, with the controls reduced to a dock.
        auto win = RectF(x + 7.f, y + 7.f, x + w - 7.f, y + h - 7.f);
        c.fillRound(win, 7.f, p.control);
        bar(cx, win.top + 10.f, w * .38f, 3.5f, lyric, .38f);
        bar(cx, win.top + 21.f, w * .60f, 6.f, lyric, 1.f);
        bar(cx, win.top + 32.f, w * .46f, 3.5f, lyric, .38f);
        c.fillRound(RectF(cx - 21.f, win.bottom - 12.f, cx + 21.f, win.bottom - 4.f), 4.f, chrome, .28f);
        c.dot(cx, win.bottom - 8.f, 2.6f, chrome, .85f);
    } else if (art == Art::Floating) {
        // Other work on the desktop, with a detached strip of lyrics above it.
        c.fillRound(RectF(x + 10.f, y + 9.f, x + w * .58f, y + h - 16.f), 5.f, chrome, .16f);
        c.fillRound(RectF(x + w * .46f, y + 15.f, x + w - 10.f, y + h - 10.f), 5.f, chrome, .24f);
        auto strip = RectF(x + 15.f, y + h - 33.f, x + w - 15.f, y + h - 7.f);
        c.fillRound(RectF(strip.left, strip.top + 2.f, strip.right, strip.bottom + 2.f), 8.f, t.text.primary, t.is_dark ? .04f : .07f);
        c.fillRound(strip, 8.f, t.is_dark ? p.controlHover : t.surfaces.background);
        c.strokeRound(strip, 8.f, lyric, 1.f, on ? .7f : .35f);
        bar(cx, strip.top + 10.f, w * .46f, 4.5f, lyric, 1.f);
        bar(cx, strip.top + 19.f, w * .30f, 3.f, lyric, .38f);
    }
}

// What the Adaptive theme resolves to for three sample album covers, computed
// once by the same theme code the player uses.
struct AdaptiveSample { theme::Color cover, background, accent, text; };
std::array<AdaptiveSample, 3> const& adaptiveSamples() {
    static auto const samples = [] {
        std::array<AdaptiveSample, 3> out{};
        constexpr uint32_t covers[]{0xE0703A, 0x3FA05A, 0x8A55D6};
        for (size_t i = 0; i < out.size(); ++i) {
            std::array<uint8_t, 16 * 16 * 4> bgra{};
            for (size_t n = 0; n < bgra.size(); n += 4) {
                bgra[n] = uint8_t(covers[i]); bgra[n + 1] = uint8_t(covers[i] >> 8);
                bgra[n + 2] = uint8_t(covers[i] >> 16); bgra[n + 3] = 255;
            }
            Appearance look{};
            look.preset = 3;
            theme::ThemeController controller;
            theme::ArtworkView view{bgra.data(), bgra.size(), 16, 16};
            controller.set_config(themeConfig(look), i + 1, &view);
            auto const& t = controller.current();
            out[i] = {theme::Color::from_rgb24(covers[i]), t.surfaces.background, t.accents.accent, t.text.primary};
        }
        return out;
    }();
    return samples;
}

// A theme, reduced to what distinguishes it: background, text and accent.
void drawThemeArt(DrawCtx& c, D2D1_RECT_F r, int preset, int accent) {
    float h = r.bottom - r.top;
    using Ramp = std::array<theme::Color, 3>;
    auto flat = [](theme::Color v) { return Ramp{v, v, v}; };
    // Where a ramp stands at fraction f of its width.
    auto sample = [](Ramp const& ramp, float f) {
        f = std::clamp(f, 0.f, 1.f) * 2.f;
        size_t i = std::min<size_t>(1, size_t(f));
        return theme::blend_linear(ramp[i], ramp[i + 1], f - float(i));
    };
    // One player, drawn the same way for every theme. Only the colors differ: a single color
    // each for Dark, Light and OLED, a blend of three covers across the same player for Adaptive.
    auto miniature = [&](D2D1_RECT_F b, Ramp const& background, Ramp const& text, Ramp const& tint, float scale) {
        c.fillRamp(b, 7.f, background, b.left, b.right);
        float l = b.left + 10.f * scale, mid = (b.top + b.bottom) * .5f, right = b.right - 10.f * scale;
        float len = right - l;
        float spanL = b.left, spanR = b.right; // ramps run the full width of the player
        c.fillRamp(RectF(l, mid - 17.f * scale, l + len * .78f, mid - 11.f * scale), 3.f * scale, text, spanL, spanR, .92f);
        c.fillRamp(RectF(l, mid - 5.f * scale, l + len * .52f, mid), 2.5f * scale, text, spanL, spanR, .45f);
        c.fillRamp(RectF(l, mid + 10.f * scale, right, mid + 14.f * scale), 2.f * scale, text, spanL, spanR, .16f);
        c.fillRamp(RectF(l, mid + 10.f * scale, l + len * .58f, mid + 14.f * scale), 2.f * scale, tint, spanL, spanR);
        float dotX = l + len * .58f;
        c.dot(dotX, mid + 12.f * scale, 5.f * scale, sample(tint, (dotX - spanL) / (spanR - spanL)));
    };
    float scale = std::min(1.f, h / 66.f);
    if (preset != 3) {
        Appearance look{};
        look.preset = preset;
        look.accent = accent;
        auto t = theme::resolve_theme(themeConfig(look));
        miniature(r, flat(t.surfaces.background.with_alpha(255)), flat(t.text.primary), flat(t.accents.accent), scale);
        return;
    }
    // Adaptive: the same player, colored by three album covers that melt into one another.
    auto const& samples = adaptiveSamples();
    // The theme background is nearly black at this size; let each cover tint it enough to be seen.
    auto tinted = [&](AdaptiveSample const& s) { return theme::blend_linear(s.background.with_alpha(255), s.cover, .30f); };
    Ramp background{tinted(samples[0]), tinted(samples[1]), tinted(samples[2])};
    Ramp text{samples[0].text, samples[1].text, samples[2].text};
    Ramp tint = accent >= 0 ? flat(theme::Color::from_rgb24(uint32_t(accent)))
                            : Ramp{samples[0].accent, samples[1].accent, samples[2].accent};
    miniature(r, background, text, tint, scale);
}

void drawRows(DrawCtx& c, Scene const& s, theme::ResolvedTheme const& t, Palette const& p,
              std::vector<SettingsRow> const& rows) {
    using Kind = SettingsRow::Kind;
    using Look = SettingsRow::Look;
    auto const& family = t.typography.body.font_family;
    auto labelFmt = c.format(family, 14.f);
    auto descFmt = c.format(family, 12.f, theme::FontWeight::regular, true);
    auto sectionFmt = c.format(family, 12.f, theme::FontWeight::semibold);
    auto optFmt = c.format(family, 12.5f);
    auto optSelectedFmt = c.format(family, 12.5f, theme::FontWeight::semibold);
    auto signFmt = c.format(family, 17.f);
    auto white = theme::Color::from_rgb24(0xffffff);

    float viewTop = kHeader + s.scroll, viewBottom = float(s.frame.height) + s.scroll;

    // Shared surfaces first, so row content sits on top of them.
    for (size_t i = 0; i < rows.size();) {
        if (!rows[i].group) { ++i; continue; }
        size_t j = i + 1;
        while (j < rows.size() && rows[j].group == rows[i].group) ++j;
        auto r = RectF(rows[i].rowRect.left, rows[i].rowRect.top, rows[i].rowRect.right, rows[j - 1].rowRect.bottom);
        if (r.bottom >= viewTop && r.top <= viewBottom) {
            c.fillRound(r, 12.f, p.card);
            if (!t.is_dark) c.strokeRound(r, 12.f, p.hairline, 1.f, .7f);
            for (size_t k = i + 1; k < j; ++k)
                c.line(r.left + 16.f, rows[k].rowRect.top, r.right - 16.f, rows[k].rowRect.top, p.hairline, 1.f);
        }
        i = j;
    }

    for (size_t idx = 0; idx < rows.size(); ++idx) {
        auto const& row = rows[idx];
        auto const& rr = row.rowRect;
        if (rr.bottom < viewTop || rr.top - 30.f > viewBottom) continue;
        bool rowFocused = s.focusVisible && s.focusZone == SettingsWindow::FocusZone::Row && s.focusRow == int(idx);
        bool rowHover = s.hoverRow == int(idx) && row.enabled;

        if (!row.section.empty())
            c.text(row.section, sectionFmt.get(), RectF(rr.left + 6.f, rr.top - 28.f, rr.right, rr.top - 4.f), t.text.muted);

        float labelAlpha = row.enabled ? 1.f : .48f;
        auto label = [&](float left, float top, float right, float bottom) {
            c.text(row.label, labelFmt.get(), RectF(left, top, right, bottom), t.text.primary,
                   DWRITE_TEXT_ALIGNMENT_LEADING, labelAlpha);
        };
        // Descriptions stay fully legible when disabled: they carry the reason.
        auto describe = [&](float left, float top, float right, float bottom) {
            c.text(row.description, descFmt.get(), RectF(left, top, right, bottom), t.text.secondary,
                   DWRITE_TEXT_ALIGNMENT_LEADING, 1.f, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        };

        if (row.kind == Kind::Info) {
            c.text(row.label, sectionFmt.get(), RectF(rr.left + 6.f, rr.top, rr.right, rr.top + 18.f), t.text.muted);
            c.text(row.description, descFmt.get(), RectF(rr.left + 6.f, rr.top + 20.f, rr.right - 6.f, rr.bottom),
                   t.text.muted, DWRITE_TEXT_ALIGNMENT_LEADING, 1.f, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            continue;
        }

        if (row.kind == Kind::Toggle) {
            if (rowHover) c.fillRound(RectF(rr.left + 2.f, rr.top + 2.f, rr.right - 2.f, rr.bottom - 2.f), 10.f, p.control, .38f);
            float textLeft = rr.left + 16.f;
            if (row.art != SettingsRow::Art::None) {
                auto box = RectF(rr.left + 10.f, rr.top + 9.f, rr.left + 122.f, rr.bottom - 9.f);
                drawModeArt(c, row.art, box, row.checked, t, p);
                textLeft = box.right + 16.f;
            }
            auto const& hit = row.options[0].rect;
            float textRight = hit.left - 8.f;
            if (row.description.empty()) {
                label(textLeft, rr.top, textRight, rr.bottom);
            } else {
                auto measure = c.format(family, 12.f, theme::FontWeight::regular, true);
                winrt::com_ptr<IDWriteTextLayout> layout;
                check_hresult(c.fonts->CreateTextLayout(row.description.data(), UINT32(row.description.size()),
                    measure.get(), textRight - textLeft, 200.f, layout.put()));
                DWRITE_TEXT_METRICS m{};
                check_hresult(layout->GetMetrics(&m));
                float block = 20.f + m.height;
                float top = rr.top + std::max(6.f, (rr.bottom - rr.top - block) * .5f);
                label(textLeft, top, textRight, top + 20.f);
                describe(textLeft, top + 20.f, textRight, rr.bottom - 3.f);
            }
            c.toggle(hit, row.checked, row.enabled, rowHover, rowFocused, t, p);
            continue;
        }

        if (row.kind == Kind::SliderNumeric && row.options.size() >= 2) {
            auto const& tr = row.options[0].rect;
            auto const& num = row.options[1].rect;
            label(rr.left + 16.f, rr.top + 8.f, rr.right - 16.f, rr.top + 30.f);
            float left = tr.left + 8.f, right = tr.right - 8.f, y = (tr.top + tr.bottom) * .5f;
            float span = float(std::max(1, row.sliderMax - row.sliderMin));
            float x = left + std::clamp(float(row.sliderValue - row.sliderMin) / span, 0.f, 1.f) * std::max(1.f, right - left);
            float alpha = row.enabled ? 1.f : .38f;
            c.fillRound(RectF(left, y - 2.f, right, y + 2.f), 2.f, p.track, row.enabled ? 1.f : .7f);
            if (x > left) c.fillRound(RectF(left, y - 2.f, x, y + 2.f), 2.f, t.accents.accent, alpha);
            bool hot = rowHover && s.hoverSub == 0;
            bool sliderFocus = rowFocused && s.focusSub == 0;
            c.dot(x, y, hot || sliderFocus ? 9.f : 8.f, t.accents.accent, alpha);
            if (sliderFocus) c.ring(x, y, 12.5f, t.controls.focus_ring, 1.6f);

            bool editing = s.numericEditRow == int(idx);
            bool numFocus = (rowFocused && s.focusSub == 1) || editing;
            c.fillRound(num, 8.f, editing ? t.surfaces.background : (rowHover && s.hoverSub == 1 ? p.controlHover : p.control),
                        row.enabled ? 1.f : .55f);
            if (numFocus) c.strokeRound(num, 8.f, t.controls.focus_ring, 1.6f);
            std::wstring display = editing ? std::wstring(s.numericText) + L"|" : std::to_wstring(row.sliderValue) + row.unitSuffix;
            c.text(display, optFmt.get(), num, t.text.primary, DWRITE_TEXT_ALIGNMENT_CENTER, labelAlpha);
            if (!row.description.empty()) describe(rr.left + 16.f, tr.bottom + 1.f, rr.right - 16.f, rr.bottom);
            continue;
        }

        if (row.kind == Kind::Segment && row.look == Look::ThemeTiles) {
            for (size_t i = 0; i < row.options.size(); ++i) {
                auto const& opt = row.options[i];
                auto r = opt.rect;
                bool hot = rowHover && s.hoverSub == int(i);
                c.fillRound(r, 11.f, opt.selected ? t.accents.accent_subtle : hot ? p.controlHover : p.card);
                if (opt.selected) c.strokeRound(r, 11.f, t.accents.accent, 1.6f);
                auto img = RectF(r.left + 6.f, r.top + 6.f, r.right - 6.f, r.bottom - 28.f);
                drawThemeArt(c, img, int(i), s.settings.look.accent);
                c.strokeRound(img, 7.f, p.hairline, 1.f);
                c.text(opt.text, (opt.selected ? optSelectedFmt : optFmt).get(), RectF(r.left, r.bottom - 27.f, r.right, r.bottom - 3.f),
                       opt.selected ? t.text.primary : t.text.secondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                if (rowFocused && s.focusSub == int(i))
                    c.strokeRound(RectF(r.left - 2.5f, r.top - 2.5f, r.right + 2.5f, r.bottom + 2.5f), 13.f, t.controls.focus_ring, 1.6f);
            }
            continue;
        }

        if (row.kind == Kind::Segment && row.look == Look::FontTiles) {
            static constexpr char const* faces[]{"Segoe UI", "Georgia", "Calibri"};
            for (size_t i = 0; i < row.options.size(); ++i) {
                auto const& opt = row.options[i];
                auto r = opt.rect;
                bool hot = rowHover && s.hoverSub == int(i);
                c.fillRound(r, 11.f, opt.selected ? t.accents.accent_subtle : hot ? p.controlHover : p.card);
                if (opt.selected) c.strokeRound(r, 11.f, t.accents.accent, 1.6f);
                auto big = c.format(faces[i], 30.f);
                auto name = c.format(faces[i], 12.5f);
                c.text(L"Aa", big.get(), RectF(r.left, r.top + 6.f, r.right, r.bottom - 26.f),
                       opt.selected ? t.text.primary : t.text.secondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                c.text(opt.text, name.get(), RectF(r.left, r.bottom - 28.f, r.right, r.bottom - 6.f),
                       opt.selected ? t.text.primary : t.text.secondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                if (rowFocused && s.focusSub == int(i))
                    c.strokeRound(RectF(r.left - 2.5f, r.top - 2.5f, r.right + 2.5f, r.bottom + 2.5f), 13.f, t.controls.focus_ring, 1.6f);
            }
            continue;
        }

        if (row.kind == Kind::Segment) {
            label(rr.left + 16.f, rr.top + 8.f, rr.right - 16.f, rr.top + 30.f);
            auto first = row.options.front().rect, last = row.options.back().rect;
            if (!row.description.empty()) describe(rr.left + 16.f, last.bottom + 9.f, rr.right - 16.f, rr.bottom - 2.f);
            c.fillRound(RectF(first.left - 3.f, first.top - 3.f, last.right + 3.f, last.bottom + 3.f), 11.f, p.control);
            for (size_t i = 0; i < row.options.size(); ++i) {
                auto const& opt = row.options[i];
                bool hot = rowHover && s.hoverSub == int(i);
                if (opt.selected) c.fillRound(opt.rect, 8.f, t.accents.accent);
                else if (hot) c.fillRound(opt.rect, 8.f, p.controlHover);
                c.text(opt.text, (opt.selected ? optSelectedFmt : optFmt).get(), opt.rect,
                       opt.selected ? t.accents.on_accent : t.text.secondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                if (rowFocused && s.focusSub == int(i))
                    c.strokeRound(RectF(opt.rect.left - 2.f, opt.rect.top - 2.f, opt.rect.right + 2.f, opt.rect.bottom + 2.f), 10.f,
                                  opt.selected ? mix(t.controls.focus_ring, white, .45f) : t.controls.focus_ring, 1.6f);
            }
            continue;
        }

        auto button = [&](size_t i, IDWriteTextFormat* fmt) {
            auto const& opt = row.options[i];
            bool usable = row.enabled && opt.enabled;
            bool hot = usable && rowHover && s.hoverSub == int(i);
            float alpha = usable ? 1.f : .42f;
            if (opt.selected) c.fillRound(opt.rect, 9.f, t.accents.accent, alpha);
            else c.fillRound(opt.rect, 9.f, hot ? p.controlHover : p.control, usable ? 1.f : .55f);
            c.text(opt.text, fmt, opt.rect, opt.selected ? t.accents.on_accent : t.text.primary,
                   DWRITE_TEXT_ALIGNMENT_CENTER, alpha);
            if (rowFocused && s.focusSub == int(i))
                c.strokeRound(RectF(opt.rect.left - 2.f, opt.rect.top - 2.f, opt.rect.right + 2.f, opt.rect.bottom + 2.f),
                              11.f, t.controls.focus_ring, 1.6f);
        };

        if (row.kind == Kind::DualStepper && row.options.size() == 4) {
            for (int line = 0; line < 2; ++line) {
                auto const& minus = row.options[size_t(line) * 2].rect;
                auto const& plus = row.options[size_t(line) * 2 + 1].rect;
                c.text(line ? L"Height" : L"Width", labelFmt.get(), RectF(rr.left + 16.f, minus.top, minus.left - 8.f, minus.bottom),
                       t.text.primary, DWRITE_TEXT_ALIGNMENT_LEADING, labelAlpha);
                c.text(line ? row.secondaryValueText : row.valueText, optFmt.get(),
                       RectF(minus.right, minus.top, plus.left, minus.bottom), t.text.primary, DWRITE_TEXT_ALIGNMENT_CENTER, labelAlpha);
            }
            for (size_t i = 0; i < 4; ++i) button(i, signFmt.get());
            continue;
        }

        if (row.kind == Kind::Stepper && row.options.size() == 2) {
            auto const& minus = row.options[0].rect;
            auto const& plus = row.options[1].rect;
            label(rr.left + 16.f, rr.top, minus.left - 8.f, rr.bottom);
            c.text(row.valueText, optFmt.get(), RectF(minus.right, minus.top, plus.left, minus.bottom),
                   t.text.primary, DWRITE_TEXT_ALIGNMENT_CENTER, labelAlpha);
            button(0, signFmt.get());
            button(1, signFmt.get());
            continue;
        }

        if (row.hasSwatch && !row.options.empty()) {
            auto const& first = row.options.front().rect;
            float cx = first.left - 24.f, cy = (first.top + first.bottom) * .5f;
            c.dot(cx, cy, 13.f, theme::Color::from_rgb24(row.swatchRgb));
            c.ring(cx, cy, 13.f, t.text.muted, 1.f, .55f);
            label(rr.left + 16.f, rr.top + 8.f, cx - 18.f, rr.top + 29.f);
            c.text(row.valueText, descFmt.get(), RectF(rr.left + 16.f, rr.top + 28.f, cx - 18.f, rr.top + 46.f), t.text.secondary);
            for (size_t i = 0; i < row.options.size(); ++i) button(i, (row.options[i].selected ? optSelectedFmt : optFmt).get());
            continue;
        }

        // Label, explanation, then a row of buttons.
        label(rr.left + 16.f, rr.top + 10.f, rr.right - 16.f, rr.top + 31.f);
        float firstTop = row.options.empty() ? rr.bottom : row.options.front().rect.top;
        describe(rr.left + 16.f, rr.top + 32.f, rr.right - 16.f, firstTop - 4.f);
        for (size_t i = 0; i < row.options.size(); ++i) button(i, optFmt.get());
    }
}

void renderScene(Scene const& s) {
    using Zone = SettingsWindow::FocusZone;
    auto t = s.visuals.sample(Clock::now());
    auto p = makePalette(t);
    DrawCtx c(s.rt, s.fonts);
    auto const& f = s.frame;
    auto const& family = t.typography.body.font_family;
    bool wide = f.mode == SettingsFrame::Mode::Wide;
    float W = float(f.width), H = float(f.height);

    auto titleFmt = c.format(family, 20.f, theme::FontWeight::semibold);
    auto navFmt = c.format(family, 13.5f);
    auto navSelectedFmt = c.format(family, 13.5f, theme::FontWeight::semibold);
    auto iconFmt = c.format("Segoe MDL2 Assets", 16.f);
    auto smallIconFmt = c.format("Segoe MDL2 Assets", 12.f);
    auto captionFmt = c.format(family, 12.f);

    s.rt->BeginDraw();
    s.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    s.rt->Clear(toColor(t.surfaces.background.with_alpha(255)));

    // Settings column, clipped below the header so rows scroll underneath it.
    s.rt->PushAxisAlignedClip(RectF(f.nav(), kHeader, W, H), D2D1_ANTIALIAS_MODE_ALIASED);
    {
        auto rows = SettingsWindow::layoutCategory(s.category, s.settings, s.offsetMs, s.overlayEditing, s.maxFontDip, f);
        s.rt->SetTransform(Matrix3x2F::Translation(0.f, -s.scroll));
        drawRows(c, s, t, p, rows);
        s.rt->SetTransform(Matrix3x2F::Identity());
        auto bar = scrollBar(rows, f, s.scroll);
        if (bar.visible())
            c.fillRound(RectF(bar.x - 2.f, bar.thumb, bar.x + 2.f, bar.thumb + bar.length), 2.f, t.text.muted, .6f);
    }
    s.rt->PopAxisAlignedClip();

    // Header.
    c.text(kCategoryNames[int(s.category)], titleFmt.get(),
           RectF(f.contentLeft() + 6.f, 10.f, closeRect(f).left - 8.f, 46.f), t.text.primary);

    {
        auto r = closeRect(f);
        bool focus = s.focusVisible && s.focusZone == Zone::Close;
        if (s.hoverClose || focus) c.fillRound(r, 9.f, p.controlHover);
        auto fg = s.hoverClose || focus ? t.text.primary : t.text.secondary;
        float cx = (r.left + r.right) * .5f, cy = (r.top + r.bottom) * .5f;
        c.line(cx - 5.f, cy - 5.f, cx + 5.f, cy + 5.f, fg, 1.5f);
        c.line(cx + 5.f, cy - 5.f, cx - 5.f, cy + 5.f, fg, 1.5f);
        if (focus) c.strokeRound(r, 9.f, t.controls.focus_ring, 1.6f);
    }

    // Navigation.
    c.brush->SetColor(toColor(p.nav));
    s.rt->FillRectangle(RectF(0.f, 0.f, f.nav(), H), c.brush.get());
    if (wide) {
        if (s.mark) s.rt->DrawBitmap(s.mark, RectF(20.f, 23.f, 52.f, 55.f));
        c.text(L"Waveledge", c.format(family, 15.f, theme::FontWeight::semibold).get(),
               RectF(62.f, 19.f, f.nav() - 6.f, 41.f), t.text.primary);
        c.text(L"Settings", captionFmt.get(), RectF(62.f, 38.f, f.nav() - 6.f, 57.f), t.text.muted);
    }
    for (int i = 0; i < int(SettingsCategory::Count); ++i) {
        auto r = sidebarItemRect(f, i);
        bool selected = i == int(s.category);
        bool hovered = i == s.hoverSidebar;
        if (selected) c.fillRound(r, 10.f, t.accents.accent_subtle);
        else if (hovered) c.fillRound(r, 10.f, p.controlHover, .6f);
        auto icon = selected ? t.accents.accent : hovered ? t.text.primary : t.text.secondary;
        auto fg = selected || hovered ? t.text.primary : t.text.secondary;
        if (wide) {
            c.text(kCategoryGlyphs[i], iconFmt.get(), RectF(r.left + 10.f, r.top, r.left + 34.f, r.bottom), icon, DWRITE_TEXT_ALIGNMENT_CENTER);
            c.text(kCategoryNames[i], (selected ? navSelectedFmt : navFmt).get(), RectF(r.left + 44.f, r.top, r.right - 6.f, r.bottom), fg);
        } else {
            c.text(kCategoryGlyphs[i], iconFmt.get(), r, icon, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (selected && s.focusVisible && s.focusZone == Zone::Sidebar)
            c.strokeRound(r, 10.f, t.controls.focus_ring, 1.6f);
    }
    {
        auto r = resetSidebarRect(f);
        bool focus = s.focusVisible && s.focusZone == Zone::ResetButton;
        if (s.hoverReset || focus) c.fillRound(r, 10.f, p.controlHover, .6f);
        auto fg = s.hoverReset || focus ? t.text.primary : t.text.muted;
        if (wide) {
            c.text(L"", iconFmt.get(), RectF(r.left + 10.f, r.top, r.left + 34.f, r.bottom), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
            c.text(L"Reset defaults…", captionFmt.get(), RectF(r.left + 44.f, r.top, r.right - 4.f, r.bottom), fg);
        } else {
            c.text(L"", iconFmt.get(), r, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (focus) c.strokeRound(r, 10.f, t.controls.focus_ring, 1.6f);
    }
    // Icon-only navigation names itself on hover.
    if (!wide && !s.confirmingReset && (s.hoverSidebar >= 0 || s.hoverReset)) {
        auto r = s.hoverReset ? resetSidebarRect(f) : sidebarItemRect(f, s.hoverSidebar);
        wchar_t const* name = s.hoverReset ? L"Reset defaults…" : kCategoryNames[s.hoverSidebar];
        float cy = (r.top + r.bottom) * .5f;
        auto tip = RectF(f.nav() + 4.f, cy - 14.f, f.nav() + (s.hoverReset ? 128.f : 104.f), cy + 14.f);
        c.fillRound(tip, 8.f, p.controlHover);
        c.strokeRound(tip, 8.f, t.accents.accent, 1.f, .48f);
        c.text(name, captionFmt.get(), tip, t.text.primary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    c.strokeRound(RectF(.5f, .5f, W - .5f, H - .5f), 8.f, t.surfaces.border, 1.f, .7f);

    if (s.confirmingReset) {
        auto r = confirmRects(f);
        c.brush->SetColor(ColorF(0x000000, t.is_dark ? .60f : .34f));
        s.rt->FillRectangle(RectF(0.f, 0.f, W, H), c.brush.get());
        c.fillRound(r.card, 16.f, mix(t.surfaces.background.with_alpha(255), p.card, .9f));
        c.strokeRound(r.card, 16.f, p.hairline, 1.f);
        c.text(L"Reset settings to defaults?", c.format(family, 17.f, theme::FontWeight::semibold).get(),
               RectF(r.card.left + 22.f, r.card.top + 16.f, r.card.right - 22.f, r.card.top + 46.f), t.text.primary);
        c.text(L"This resets all preferences, including window positions and close behavior. "
               L"Waveledge will forget your lyrics folder and turn off online lookup. "
               L"Your files and music playback are unaffected.",
               c.format(family, 12.5f, theme::FontWeight::regular, true).get(), r.text, t.text.secondary,
               DWRITE_TEXT_ALIGNMENT_LEADING, 1.f, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

        auto btnFmt = c.format(family, 13.f, theme::FontWeight::semibold);
        c.fillRound(r.cancel, 10.f, s.hoverConfirm == 0 ? p.controlHover : p.control);
        c.text(L"Cancel", btnFmt.get(), r.cancel, t.text.primary, DWRITE_TEXT_ALIGNMENT_CENTER);
        c.fillRound(r.accept, 10.f, p.danger, s.hoverConfirm == 1 ? .86f : 1.f);
        c.text(L"Reset defaults", btnFmt.get(), r.accept, p.dangerText, DWRITE_TEXT_ALIGNMENT_CENTER);
        auto focused = s.confirmFocus == 0 ? r.cancel : r.accept;
        c.strokeRound(RectF(focused.left - 2.5f, focused.top - 2.5f, focused.right + 2.5f, focused.bottom + 2.5f),
                      12.f, t.controls.focus_ring, 1.8f);
    }

    auto hr = s.rt->EndDraw();
    if (hr != D2DERR_RECREATE_TARGET) check_hresult(hr);
}

// ---------------------------------------------------------------- row building

// Places rows top to bottom inside the settings column.
struct Builder {
    std::vector<SettingsRow>& rows;
    float left, right;
    float y;
    int group{};

    void section(wchar_t const* title) {
        y += rows.empty() ? 26.f : 36.f;
        ++group;
        pending = title;
    }
    SettingsRow& add(SettingsRow::Kind kind, wchar_t const* label, float h) {
        SettingsRow row;
        row.kind = kind;
        row.label = label;
        row.group = group;
        row.section = std::move(pending);
        pending.clear();
        row.rowRect = RectF(left, y, right, y + h);
        y += h;
        rows.push_back(std::move(row));
        return rows.back();
    }
    SettingsRow& toggle(wchar_t const* label, std::wstring description, bool checked, bool enabled,
                        SettingsAction act, float h, SettingsRow::Art art = SettingsRow::Art::None) {
        auto& row = add(SettingsRow::Kind::Toggle, label, h);
        row.description = std::move(description);
        row.checked = checked;
        row.enabled = enabled;
        row.art = art;
        row.toggleAction = act;
        float mid = (row.rowRect.top + row.rowRect.bottom) * .5f;
        row.options.push_back({L"", act, checked, enabled, RectF(right - 62.f, mid - 16.f, right - 10.f, mid + 16.f)});
        return row;
    }
    // `reason` explains a disabled slider and gets its own line.
    SettingsRow& slider(wchar_t const* label, std::wstring unit, int value, int minVal, int maxVal,
                        bool enabled, SettingsAction act, std::wstring reason) {
        auto& row = add(SettingsRow::Kind::SliderNumeric, label, reason.empty() ? 72.f : 86.f);
        row.description = std::move(reason);
        row.unitSuffix = std::move(unit);
        row.sliderValue = std::clamp(value, minVal, maxVal);
        row.sliderMin = minVal;
        row.sliderMax = maxVal;
        row.enabled = enabled;
        float top = row.rowRect.top + 32.f;
        row.options.push_back({L"Slider", act, false, enabled, RectF(left + 8.f, top, right - 104.f, top + 32.f)});
        row.options.push_back({L"Value", act, false, enabled, RectF(right - 94.f, top, right - 16.f, top + 32.f)});
        return row;
    }
    SettingsRow& segment(wchar_t const* label,
                         std::initializer_list<std::tuple<wchar_t const*, SettingsAction, bool>> items,
                         std::wstring description = {}, float extra = 0.f) {
        auto& row = add(SettingsRow::Kind::Segment, label, 84.f + extra);
        row.description = std::move(description);
        float l = left + 19.f, r = right - 19.f, gap = 3.f;
        float w = (r - l - gap * float(items.size() - 1)) / float(items.size());
        float x = l, top = row.rowRect.top + 39.f;
        for (auto const& [text, act, selected] : items) {
            row.options.push_back({text, act, selected, true, RectF(x, top, x + w, top + 32.f)});
            x += w + gap;
        }
        return row;
    }
    SettingsRow& tiles(wchar_t const* label, SettingsRow::Look look, float h,
                       std::initializer_list<std::tuple<wchar_t const*, SettingsAction, bool>> items) {
        auto& row = add(SettingsRow::Kind::Segment, label, h);
        row.look = look;
        row.group = 0;
        float gap = 8.f;
        float w = (right - left - gap * float(items.size() - 1)) / float(items.size());
        float x = left;
        for (auto const& [text, act, selected] : items) {
            row.options.push_back({text, act, selected, true, RectF(x, row.rowRect.top, x + w, row.rowRect.bottom)});
            x += w + gap;
        }
        return row;
    }

    std::wstring pending{};
};

} // namespace

SettingsWindow::SettingsWindow() = default;
SettingsWindow::~SettingsWindow() { close(); }

std::optional<int> SettingsWindow::parseNumericInput(std::wstring_view text, int minVal, int maxVal) {
    while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\t' || text.back() == L'%')) text.remove_suffix(1);
    if (text.size() >= 3 && (text.ends_with(L"DIP") || text.ends_with(L"dip"))) text.remove_suffix(3);
    while (!text.empty() && text.back() == L' ') text.remove_suffix(1);
    if (text.empty()) return std::nullopt;
    bool neg = false;
    if (text.front() == L'-') {
        neg = true;
        text.remove_prefix(1);
    } else if (text.front() == L'+') {
        text.remove_prefix(1);
    }
    if (text.empty()) return std::nullopt;
    int64_t val = 0;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return std::nullopt;
        val = val * 10 + (ch - L'0');
        if (val > 100000) break;
    }
    if (neg) val = -val;
    return int(std::clamp<int64_t>(val, minVal, maxVal));
}

std::vector<SettingsRow> SettingsWindow::layoutCategory(
    SettingsCategory category,
    Settings const& settings,
    int offsetMs,
    bool overlayEditing,
    int maxFontDip,
    SettingsFrame const& frame) {
    using Kind = SettingsRow::Kind;
    using Look = SettingsRow::Look;
    std::vector<SettingsRow> rows;
    rows.reserve(8);
    Builder b{rows, frame.contentLeft(), frame.contentRight(), kHeader, 0, {}};
    auto const& a = settings.look;
    auto const& l = settings.lyrics;
    bool hasFloating = floating(settings);
    int fontMax = maxFontDip > 0 ? maxFontDip : Renderer::adaptiveOverlayMaxDip(a);
    float right = frame.contentRight();

    switch (category) {
    case SettingsCategory::General: {
        using Art = SettingsRow::Art;
        b.section(L"Where lyrics appear");
        b.toggle(L"Lyrics in player",
                 a.immersive ? L"Below the playback controls. Immersive lyrics is taking its place right now."
                             : L"Below the playback controls.",
                 l.enabled && a.inlineLyrics, true, SettingsAction::ToggleInlineLyrics, 84.f, Art::InPlayer);
        b.toggle(L"Immersive lyrics", L"The player becomes a resizable lyrics view.",
                 a.immersive != 0, true, SettingsAction::ToggleImmersive, 84.f, Art::Immersive);
        b.toggle(L"Floating lyrics", L"A separate window over your desktop. Works alongside either view.",
                 hasFloating, true, SettingsAction::ToggleFloatingLyrics, 84.f, Art::Floating);

        b.section(L"Window");
        b.toggle(L"Close to tray", L"Closing the player keeps Waveledge running.",
                 settings.closeToTray, true, SettingsAction::ToggleCloseToTray, 60.f);
        auto& rec = b.add(Kind::Buttons, L"Can't find the floating lyrics?", 120.f);
        rec.description = L"Brings them back on your main display: on top, unlocked, at least 88% opaque, click-through off.";
        rec.options.push_back({L"Restore overlay", SettingsAction::RestoreOverlay, false, true,
                               RectF(right - 156.f, rec.rowRect.bottom - 44.f, right - 16.f, rec.rowRect.bottom - 12.f)});

        b.y += 16.f;
        b.group = 0;
        auto& info = b.add(Kind::Info, L"Tips", 58.f);
        info.description = L"Tab moves between controls. Shift+F10 or right-click opens the menu. Click a synced lyric line to seek.";
        break;
    }
    case SettingsCategory::Appearance: {
        b.section(L"Theme");
        b.tiles(L"Theme", Look::ThemeTiles, 114.f, {
            {L"Dark", SettingsAction::PresetDark, a.preset == 0},
            {L"Light", SettingsAction::PresetLight, a.preset == 1},
            {L"OLED", SettingsAction::PresetOled, a.preset == 2},
            {L"Adaptive", SettingsAction::PresetAdaptive, a.preset == 3},
        });

        b.y += 12.f;
        ++b.group;
        auto& accent = b.add(Kind::Buttons, L"Accent color", 56.f);
        accent.valueText = a.accent < 0 ? L"Automatic" : L"Custom";
        accent.hasSwatch = true;
        accent.swatchRgb = a.accent >= 0 ? uint32_t(a.accent) : (a.preset == 1 ? 0x168068u : 0x59DCBEu);
        float top = accent.rowRect.top + 12.f;
        accent.options.push_back({L"Choose…", SettingsAction::ChooseAccent, a.accent >= 0, true,
                                  RectF(right - 200.f, top, right - 114.f, top + 32.f)});
        accent.options.push_back({L"Automatic", SettingsAction::ClearAccent, a.accent < 0, true,
                                  RectF(right - 108.f, top, right - 14.f, top + 32.f)});

        b.slider(L"Player opacity", L"%", std::clamp(a.playerOpacity, 20, 100), 20, 100,
                 true, SettingsAction::SetPlayerOpacity,
                 a.preset == 3 ? L"Adaptive takes its colors from the current album cover, and looks like Dark until there is one." : L"");
        if (a.preset == 3) { rows.back().rowRect.bottom += 16.f; b.y += 16.f; }

        b.section(L"Background");
        b.segment(L"Style", {
            {L"Solid", SettingsAction::BgSolid, a.bgStyle == 0},
            {L"Gradient", SettingsAction::BgStaticGradient, a.bgStyle == 1},
            {L"Ambient", SettingsAction::BgAmbientFlow, a.bgStyle == 2},
        });
        b.slider(L"Intensity", L"%", a.bgIntensity, 0, 100, a.bgStyle != 0, SettingsAction::SetBgIntensity,
                 a.bgStyle == 0 ? L"Choose Gradient or Ambient to adjust this." : L"");

        b.section(L"Lyric glow");
        b.toggle(L"Glow behind the current line", L"", a.lyricGlow != 0, true, SettingsAction::ToggleLyricGlow, 52.f);
        b.slider(L"Glow intensity", L"%", a.glowIntensity, 0, 100, a.lyricGlow != 0, SettingsAction::SetGlowIntensity,
                 a.lyricGlow == 0 ? L"Turn on the glow to adjust this." : L"");
        break;
    }
    case SettingsCategory::Lyrics: {
        b.section(L"Lyrics");
        b.toggle(L"Synchronized lyrics", L"Find and show lyrics for the current track.",
                 l.enabled, true, SettingsAction::ToggleLyricsEnabled, 60.f);
        b.toggle(L"Online lookup (LRCLIB)",
                 l.enabled ? L"Used when your folder has no match." : L"Turn on synchronized lyrics first.",
                 l.online, l.enabled, SettingsAction::ToggleOnlineLyrics, 60.f);
        b.toggle(L"Lyrics in player", L"Below the playback controls.",
                 l.enabled && a.inlineLyrics, true, SettingsAction::ToggleInlineLyrics, 60.f);

        b.section(L"Source and timing");
        auto& folder = b.add(Kind::Buttons, L"Local lyrics folder", 108.f);
        folder.description = l.directory.empty() ? L"No folder selected." : l.directory.wstring();
        float ft = folder.rowRect.bottom - 44.f;
        folder.options.push_back({L"Choose folder…", SettingsAction::ChooseLyricsFolder, false, true,
                                  RectF(right - 232.f, ft, right - 98.f, ft + 32.f)});
        folder.options.push_back({L"Clear", SettingsAction::ClearLyricsFolder, false, !l.directory.empty(),
                                  RectF(right - 90.f, ft, right - 16.f, ft + 32.f)});

        auto& offset = b.add(Kind::Buttons, L"Timing for this track", 108.f);
        offset.description = !l.enabled ? L"Turn on synchronized lyrics first."
            : offsetMs ? L"+ shows lyrics earlier, − shows them later. Select the value to reset."
                       : L"+ shows lyrics earlier, − shows them later.";
        offset.valueText = formatOffsetLabel(offsetMs);
        offset.enabled = l.enabled;
        float ot = offset.rowRect.bottom - 44.f;
        offset.options.push_back({L"−100 ms", SettingsAction::OffsetLater, false, l.enabled,
                                  RectF(right - 318.f, ot, right - 228.f, ot + 32.f)});
        offset.options.push_back({offsetMs ? formatOffsetLabel(offsetMs) + L"  ·  Reset" : L"0 ms",
                                  SettingsAction::OffsetReset, false, l.enabled && offsetMs != 0,
                                  RectF(right - 222.f, ot, right - 112.f, ot + 32.f)});
        offset.options.push_back({L"+100 ms", SettingsAction::OffsetEarlier, false, l.enabled,
                                  RectF(right - 106.f, ot, right - 16.f, ot + 32.f)});
        break;
    }
    case SettingsCategory::Floating: {
        b.section(L"Overlay");
        b.toggle(L"Floating lyrics", L"A separate window over your desktop.",
                 hasFloating, true, SettingsAction::ToggleFloatingLyrics, 58.f);

        auto& editor = b.add(Kind::Buttons, L"Placement", 116.f);
        editor.description = !hasFloating
            ? L"Turn on floating lyrics to move or resize them."
            : overlayEditing
                ? (a.pass ? L"Editing: drag to move. Done restores click-through." : L"Editing: drag to move. Done restores interactive mode.")
                : (a.pass
                    ? L"Locked, click-through. Edit here or from the tray menu."
                    : L"Locked, interactive. Double-click the frame to edit.");
        editor.valueText = !hasFloating ? L"Off"
            : overlayEditing ? L"Editing"
            : (a.pass ? L"Click-through" : L"Interactive");
        float et = editor.rowRect.bottom - 44.f;
        editor.options.push_back({
            overlayEditing ? L"Done editing" : L"Edit placement",
            SettingsAction::ToggleEditOverlay, overlayEditing, hasFloating,
            RectF(right - 292.f, et, right - 162.f, et + 32.f)});
        editor.options.push_back({
            L"Restore overlay", SettingsAction::RestoreOverlay, false, true,
            RectF(right - 154.f, et, right - 16.f, et + 32.f)});

        b.section(L"Behavior");
        b.toggle(L"Lock position", L"Unlocking starts placement editing.",
                 a.locked != 0, hasFloating, SettingsAction::ToggleOverlayLock, 58.f);
        b.toggle(L"Click-through", L"Clicks go to the app underneath, so lyric seeking is off.",
                 a.pass != 0, hasFloating, SettingsAction::ToggleOverlayPass, 64.f);
        b.toggle(L"Always on top", L"", a.top != 0, hasFloating, SettingsAction::ToggleOverlayTop, 46.f);

        b.section(L"Size and background");
        b.slider(L"Background opacity", L"%", a.backdrop, 0, 100, hasFloating, SettingsAction::SetOverlayBackdrop, L"");

        auto& dims = b.add(Kind::DualStepper, L"Overlay size", 94.f);
        dims.valueText = std::to_wstring(a.w);
        dims.secondaryValueText = std::to_wstring(a.h);
        dims.enabled = hasFloating;
        float x0 = right - 180.f, t1 = dims.rowRect.top + 10.f, t2 = dims.rowRect.top + 52.f;
        dims.options.push_back({L"−", SettingsAction::OverlayNarrower, false, hasFloating && a.w > 280, RectF(x0, t1, x0 + 40.f, t1 + 32.f)});
        dims.options.push_back({L"+", SettingsAction::OverlayWider, false, hasFloating && a.w < 1600, RectF(right - 56.f, t1, right - 16.f, t1 + 32.f)});
        dims.options.push_back({L"−", SettingsAction::OverlayShorter, false, hasFloating && a.h > 96, RectF(x0, t2, x0 + 40.f, t2 + 32.f)});
        dims.options.push_back({L"+", SettingsAction::OverlayTaller, false, hasFloating && a.h < 640, RectF(right - 56.f, t2, right - 16.f, t2 + 32.f)});
        break;
    }
    case SettingsCategory::Typography: {
        b.section(L"Font");
        b.tiles(L"Font family", Look::FontTiles, 88.f, {
            {L"Segoe UI", SettingsAction::FontSegoe, a.family == 0},
            {L"Georgia", SettingsAction::FontGeorgia, a.family == 1},
            {L"Calibri", SettingsAction::FontCalibri, a.family == 2},
        });

        b.section(L"Size");
        b.slider(L"Lyric size", L"", std::min(a.lyricSize, fontMax), 12, fontMax, !a.fitToWindow, SettingsAction::SetFontSize,
                 a.fitToWindow ? L"Turn off Fit to window to choose a size. " + std::to_wstring(a.lyricSize) + L" is saved." : L"");
        b.toggle(L"Fit to window", L"One line in Classic, Floating and Focus. Scales Full Lyrics.",
                 a.fitToWindow != 0, true, SettingsAction::ToggleFitToWindow, 64.f);

        b.section(L"Layout");
        auto& sp = b.add(Kind::Stepper, L"Line spacing", 56.f);
        sp.valueText = std::to_wstring(a.spacing);
        float st = sp.rowRect.top + 12.f;
        sp.options.push_back({L"−", SettingsAction::SpacingTighter, false, a.spacing > 2, RectF(right - 180.f, st, right - 140.f, st + 32.f)});
        sp.options.push_back({L"+", SettingsAction::SpacingLooser, false, a.spacing < 30, RectF(right - 56.f, st, right - 16.f, st + 32.f)});

        b.segment(L"Alignment", {
            {L"Left", SettingsAction::AlignLeft, a.alignment == 0},
            {L"Center", SettingsAction::AlignCenter, a.alignment == 1},
            {L"Right", SettingsAction::AlignRight, a.alignment == 2},
        });
        b.toggle(L"Show surrounding lines",
                 a.fitToWindow ? L"Turn off Fit to window to show them. Full Lyrics always shows all lines."
                               : L"Classic, Floating and Focus. Full Lyrics always shows all lines.",
                 a.context != 0, a.fitToWindow == 0, SettingsAction::ToggleContextLines, 64.f);
        break;
    }
    case SettingsCategory::Animations: {
        static constexpr wchar_t const* profiles[]{
            L"Everything changes instantly.",
            L"Quick fades for controls, tracks and lyric lines. Nothing travels far.",
            L"Smooth fades with short slides: new tracks ease in and lyric lines glide into place.",
            L"Richer motion: artwork settles in, track text follows in sequence, and the play button ripples.",
        };
        b.section(L"Interface");
        b.segment(L"Motion", {
            {L"Off", SettingsAction::MotionOff, a.motion == 0},
            {L"Subtle", SettingsAction::MotionSubtle, a.motion == 1},
            {L"Standard", SettingsAction::MotionStandard, a.motion == 2},
            {L"Expressive", SettingsAction::MotionExpressive, a.motion == 3},
        }, a.reduced ? L"Reduce motion is on, so everything changes instantly. Your choice is kept."
                     : profiles[std::clamp(a.motion, 0, 3)], 38.f);

        b.section(L"Ambient background");
        if (a.bgStyle != 2) {
            auto& use = b.add(Kind::Buttons, L"Ambient is not your background", 108.f);
            use.description = L"Soft color from the album cover, drifting slowly behind the player.";
            use.options.push_back({L"Use Ambient", SettingsAction::BgAmbientFlow, false, true,
                                   RectF(right - 140.f, use.rowRect.bottom - 44.f, right - 16.f, use.rowRect.bottom - 12.f)});
        }
        b.slider(L"Movement", L"%", a.bgMotion, 0, 100, a.bgStyle == 2 && !a.reduced, SettingsAction::SetBgMotion,
                 a.bgStyle != 2 ? L"Available with the Ambient background."
                 : a.reduced ? L"Held still while Reduce motion is on."
                 : L"0% holds it still. It also comes to rest while playback is paused.");

        b.section(L"Accessibility");
        b.toggle(L"Reduce motion", L"Turns off interface motion and Ambient movement, whatever is chosen above.",
                 a.reduced != 0, true, SettingsAction::ToggleReduceMotion, 64.f);
        break;
    }
    default:
        break;
    }
    return rows;
}

float SettingsWindow::maxScroll(std::vector<SettingsRow> const& rows, SettingsFrame const& frame) noexcept {
    if (rows.empty()) return 0.f;
    return std::max(0.f, rows.back().rowRect.bottom + 14.f - float(frame.height));
}

// ---------------------------------------------------------------- window

void SettingsWindow::ensureFactories() {
    if (!factory_) {
        check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.put()));
    }
    if (!writeFactory_) {
        check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                          reinterpret_cast<IUnknown**>(writeFactory_.put())));
    }
}

void SettingsWindow::ensureTarget() {
    ensureFactories();
    if (target_ || !hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    auto size = SizeU(std::max<UINT>(1, rc.right - rc.left), std::max<UINT>(1, rc.bottom - rc.top));
    auto props = RenderTargetProperties();
    props.dpiX = props.dpiY = float(GetDpiForWindow(hwnd_));
    mark_ = nullptr; // device resource of the previous target
    check_hresult(factory_->CreateHwndRenderTarget(
        props, HwndRenderTargetProperties(hwnd_, size), target_.put()));
}

int SettingsWindow::effectiveMaxFont() const {
    int ovMax = Renderer::adaptiveOverlayMaxDip(snapshot_.look, writeFactory_.get());
    if (!snapshot_.look.immersive) return ovMax;
    int immMax = Renderer::measureMaxFontDip(
        writeFactory_.get(), snapshot_.look.family,
        float(std::max(120, snapshot_.look.immersiveW - 64)),
        float(std::max(120, snapshot_.look.immersiveH - 124)));
    return snapshot_.look.floating ? ovMax : immMax;
}

std::vector<SettingsRow> SettingsWindow::rows() const {
    return layoutCategory(category_, snapshot_, offsetMs_, overlayEditing_, effectiveMaxFont(), frame_);
}

void SettingsWindow::setFrame(SettingsFrame const& frame) {
    frame_ = frame;
    scrollTo(scroll_);
}

void SettingsWindow::scrollTo(float value) {
    auto all = layoutCategory(category_, snapshot_, offsetMs_, overlayEditing_, effectiveMaxFont(), frame_);
    scroll_ = std::clamp(value, 0.f, maxScroll(all, frame_));
}

void SettingsWindow::revealFocus() {
    if (focusZone_ != FocusZone::Row) return;
    auto all = rows();
    if (focusRow_ < 0 || focusRow_ >= int(all.size())) return;
    auto const& row = all[focusRow_];
    float top = row.rowRect.top, bottom = row.rowRect.bottom;
    float view = float(frame_.height) - kHeader;
    if (bottom - top > view && focusSub_ >= 0 && focusSub_ < int(row.options.size())) {
        top = row.options[focusSub_].rect.top;
        bottom = row.options[focusSub_].rect.bottom;
    }
    float lead = row.section.empty() ? 8.f : 30.f;
    float target = scroll_;
    if (bottom + 10.f - target > float(frame_.height)) target = bottom + 10.f - float(frame_.height);
    if (top - lead - target < kHeader) target = top - lead - kHeader;
    scrollTo(target);
}

// A permanently owned popup of a topmost player would stay above unrelated
// applications. Release ownership before demotion so the player keeps its band.
void SettingsWindow::stack(HWND dialog, HWND player, bool active) {
    if (!IsWindow(dialog)) return;
    HWND owner=active && IsWindow(player) && !IsIconic(player) ? player : nullptr;
    if (GetWindow(dialog,GW_OWNER)!=owner)
        SetWindowLongPtrW(dialog,GWLP_HWNDPARENT,reinterpret_cast<LONG_PTR>(owner));
    bool pinned=owner && (GetWindowLongPtrW(owner,GWL_EXSTYLE)&WS_EX_TOPMOST);
    SetWindowPos(dialog,pinned?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,
                 SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER);
}
void SettingsWindow::keepAbovePlayer() {
    if (hwnd_ && GetActiveWindow()==hwnd_) stack(hwnd_,player_,true);
}

// Chooses the arrangement for the window's monitor and keeps the whole window
// inside that monitor's work area.
void SettingsWindow::fitToMonitor(bool center) {
    if (!hwnd_) return;
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    UINT dpi = GetDpiForWindow(hwnd_);
    if (!dpi) dpi = 96;
    auto work = monitor.rcWork;
    setFrame(SettingsFrame::forWorkArea(work, dpi));
    LONG w = MulDiv(frame_.width, int(dpi), 96), h = MulDiv(frame_.height, int(dpi), 96);
    RECT bounds{};
    GetWindowRect(hwnd_, &bounds);
    LONG x = bounds.left, y = bounds.top;
    if (center) {
        x = work.left + (work.right - work.left - w) / 2;
        y = work.top + (work.bottom - work.top - h) / 2;
    }
    x = std::max(work.left, std::min(x, work.right - w));
    y = std::max(work.top, std::min(y, work.bottom - h));
    SetWindowPos(hwnd_, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    target_ = nullptr;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::open(
    HICON icon,
    Settings const& settings,
    Visuals const& visuals,
    int offsetMs,
    bool overlayEditing,
    SettingsCategory initial,
    Callbacks callbacks, HWND player) {
    player_=player;
    if (hwnd_) KillTimer(hwnd_, kReleaseTimer);
    icon_ = icon;
    snapshot_ = settings;
    visuals_ = visuals;
    offsetMs_ = offsetMs;
    overlayEditing_ = overlayEditing;
    category_ = initial;
    callbacks_ = std::move(callbacks);
    focusZone_ = FocusZone::Sidebar;
    focusVisible_ = false;
    focusRow_ = 0;
    focusSub_ = 0;
    scroll_ = 0.f;
    numericRow_ = -1;
    numericText_.clear();
    dragSliderRow_ = -1;
    dragScroll_.reset();
    confirmingReset_ = false;
    confirmFocus_ = 0;
    hoverReset_ = false;
    hoverConfirm_ = -1;
    ensureFactories();

    RECT playerWork{};
    MONITORINFO monitor{sizeof(monitor)};
    bool haveWork = GetMonitorInfoW(MonitorFromWindow(player_, MONITOR_DEFAULTTOPRIMARY), &monitor);
    if (haveWork) playerWork = monitor.rcWork;
    bool created = false;
    if (!hwnd_) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WaveledgeSettings";
        wc.lpfnWndProc = route;
        wc.hIcon = icon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) winrt::throw_last_error();

        // Created on the player's monitor, so GetDpiForWindow reports that monitor's scale.
        hwnd_ = CreateWindowExW(
            WS_EX_APPWINDOW,
            wc.lpszClassName,
            L"Waveledge Settings",
            WS_POPUP | WS_CLIPCHILDREN,
            playerWork.left, playerWork.top, 100, 100,
            nullptr, nullptr, wc.hInstance, this);
        winrt::check_pointer(hwnd_);
        created = true;
        DWM_WINDOW_CORNER_PREFERENCE pref = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));
        if (icon_) {
            auto smallIcon=LoadImageW(wc.hInstance,MAKEINTRESOURCEW(brand::appIcon),IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED);
            SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, LPARAM(smallIcon?smallIcon:icon_));
            SendMessageW(hwnd_, WM_SETICON, ICON_BIG, LPARAM(icon_));
        }
    }
    RECT bounds{};
    bool offScreen = false;
    if (!created && haveWork && GetWindowRect(hwnd_,&bounds)) {
        offScreen = bounds.right<=playerWork.left || bounds.left>=playerWork.right ||
                    bounds.bottom<=playerWork.top || bounds.top>=playerWork.bottom;
        if (offScreen) SetWindowPos(hwnd_,nullptr,playerWork.left,playerWork.top,0,0,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOSIZE);
    }
    fitToMonitor(created || offScreen);
    stack(hwnd_,player_,true);
    ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
    BringWindowToTop(hwnd_);
    SetForegroundWindow(hwnd_);
    if (GetForegroundWindow()==hwnd_) SetFocus(hwnd_);
    else stack(hwnd_,player_,false);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::hide() {
    ShowWindow(hwnd_, SW_HIDE);
    // Direct2D stays warm so reopening is instant, then is released by the timer.
    SetTimer(hwnd_, kReleaseTimer, kReleaseDelayMs, nullptr);
    if (callbacks_.onClosed) callbacks_.onClosed();
}

void SettingsWindow::close() {
    numericRow_ = -1;
    dragSliderRow_ = -1;
    dragScroll_.reset();
    confirmingReset_ = false;
    mark_ = nullptr;
    target_ = nullptr;
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void SettingsWindow::refresh(Settings const& settings, Visuals const& visuals, int offsetMs, bool overlayEditing) {
    snapshot_ = settings;
    visuals_ = visuals;
    offsetMs_ = offsetMs;
    overlayEditing_ = overlayEditing;
    if (numericRow_ >= 0) {
        auto all = rows();
        if (numericRow_ >= int(all.size()) || !all[numericRow_].enabled ||
            all[numericRow_].kind != SettingsRow::Kind::SliderNumeric) {
            numericRow_ = -1;
            numericText_.clear();
        }
    }
    clampFocus();
    scrollTo(scroll_);
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

bool SettingsWindow::isVisible() const noexcept {
    return hwnd_ && IsWindowVisible(hwnd_);
}

void SettingsWindow::setCategory(SettingsCategory c) {
    if (numericRow_ >= 0) commitNumericEdit(true);
    confirmingReset_ = false;
    category_ = c;
    focusRow_ = 0;
    focusSub_ = 0;
    scroll_ = 0.f;
    hoverRow_ = -1;
    hoverSub_ = -1;
    clampFocus();
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::clampFocus() {
    auto all = rows();
    if (focusZone_ != FocusZone::Row) return;
    if (all.empty()) {
        focusZone_ = FocusZone::Sidebar;
        return;
    }
    focusRow_ = std::clamp(focusRow_, 0, int(all.size()) - 1);
    auto findFirstEnabled = [&](int start, int step) {
        for (int n = 0; n < int(all.size()); ++n) {
            int idx = (start + n * step + int(all.size())) % int(all.size());
            if (all[idx].enabled && all[idx].kind != SettingsRow::Kind::Info) return idx;
        }
        return -1;
    };
    if (!all[focusRow_].enabled || all[focusRow_].kind == SettingsRow::Kind::Info) {
        int alt = findFirstEnabled(focusRow_, 1);
        if (alt < 0) {
            focusZone_ = FocusZone::Sidebar;
            return;
        }
        focusRow_ = alt;
    }
    auto const& row = all[focusRow_];
    if (row.options.empty()) {
        focusSub_ = 0;
    } else {
        focusSub_ = std::clamp(focusSub_, 0, int(row.options.size()) - 1);
        if (!row.options[focusSub_].enabled) {
            for (int j = 0; j < int(row.options.size()); ++j) {
                if (row.options[j].enabled) {
                    focusSub_ = j;
                    break;
                }
            }
        }
    }
}

void SettingsWindow::paint() {
    ensureTarget();
    if (!target_) return;
    UINT dpi = GetDpiForWindow(hwnd_);
    if (!mark_ || markDpi_ != dpi) {
        mark_ = brand::mark(target_.get(), UINT(MulDiv(32, int(dpi), 96)));
        markDpi_ = dpi;
    }
    Scene scene{target_.get(), writeFactory_.get(), dpi, mark_.get(), frame_, scroll_,
                category_, snapshot_, visuals_, offsetMs_, overlayEditing_, effectiveMaxFont(),
                focusZone_, focusVisible_, focusRow_, focusSub_,
                hoverSidebar_, hoverRow_, hoverSub_, hoverClose_, hoverReset_,
                confirmingReset_, confirmFocus_, hoverConfirm_, numericRow_, numericText_};
    renderScene(scene);
}

bool SettingsWindow::drawOffscreen(
    IWICBitmap** outBitmap,
    UINT dpi,
    SettingsCategory category,
    Settings const& settings,
    Visuals const& visuals,
    int offsetMs,
    bool overlayEditing,
    FocusZone focusZone,
    int focusRow,
    int focusSub,
    int numericEditRow,
    std::wstring_view numericText,
    bool confirmingReset,
    int confirmFocus,
    SettingsFrame const& frame,
    float scroll) {
    if (!outBitmap) return false;
    winrt::com_ptr<IWICImagingFactory> wic;
    check_hresult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put())));
    UINT pxW = UINT(MulDiv(frame.width, dpi, 96));
    UINT pxH = UINT(MulDiv(frame.height, dpi, 96));
    winrt::com_ptr<IWICBitmap> bmp;
    check_hresult(wic->CreateBitmap(pxW, pxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bmp.put()));
    winrt::com_ptr<ID2D1Factory> fac;
    check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, fac.put()));
    winrt::com_ptr<IDWriteFactory> wr;
    check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                      reinterpret_cast<IUnknown**>(wr.put())));
    auto props = RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        float(dpi), float(dpi));
    winrt::com_ptr<ID2D1RenderTarget> rt;
    check_hresult(fac->CreateWicBitmapRenderTarget(bmp.get(), &props, rt.put()));
    int maxDip = Renderer::adaptiveOverlayMaxDip(settings.look, wr.get());
    auto mark = brand::mark(rt.get(), UINT(MulDiv(32, int(dpi), 96)));
    Scene scene{rt.get(), wr.get(), dpi, mark.get(), frame, scroll,
                category, settings, visuals, offsetMs, overlayEditing, maxDip,
                focusZone, focusZone != FocusZone::Sidebar, focusRow, focusSub,
                -1, -1, -1, false, false,
                confirmingReset, confirmFocus, -1, numericEditRow, numericText};
    renderScene(scene);
    mark = nullptr;
    rt = nullptr;
    *outBitmap = bmp.detach();
    return true;
}

bool SettingsWindow::hitTestPoint(float dipX, float dipY, int& outSidebar, int& outRow, int& outSub, bool& outClose) const {
    outSidebar = -1;
    outRow = -1;
    outSub = -1;
    outClose = ptIn(closeRect(frame_), dipX, dipY);
    if (outClose) return true;
    for (int i = 0; i < int(SettingsCategory::Count); ++i) {
        if (ptIn(sidebarItemRect(frame_, i), dipX, dipY)) {
            outSidebar = i;
            return true;
        }
    }
    if (dipY < kHeader || dipX < frame_.nav() || dipX > float(frame_.width)) return false;
    float y = dipY + scroll_;
    auto all = rows();
    for (int r = 0; r < int(all.size()); ++r) {
        auto const& row = all[r];
        if (!row.enabled || row.kind == SettingsRow::Kind::Info) continue;
        for (int s = 0; s < int(row.options.size()); ++s) {
            if (row.options[s].enabled && ptIn(row.options[s].rect, dipX, y)) {
                outRow = r;
                outSub = s;
                return true;
            }
        }
        if (row.kind == SettingsRow::Kind::Toggle && ptIn(row.rowRect, dipX, y)) {
            outRow = r;
            outSub = 0;
            return true;
        }
    }
    return false;
}

void SettingsWindow::dispatchAction(SettingsAction action, int value) {
    if (action != SettingsAction::None && callbacks_.onAction) {
        callbacks_.onAction(action, value);
    }
}

void SettingsWindow::applySliderAt(int rowIdx, float dipX) {
    auto all = rows();
    if (rowIdx < 0 || rowIdx >= int(all.size())) return;
    auto const& row = all[rowIdx];
    if (!row.enabled || row.kind != SettingsRow::Kind::SliderNumeric || row.options.empty()) return;
    float left = row.options[0].rect.left + 8.f;
    float right = row.options[0].rect.right - 8.f;
    float frac = std::clamp((dipX - left) / std::max(1.f, right - left), 0.f, 1.f);
    int val = int(std::lround(float(row.sliderMin) + frac * float(row.sliderMax - row.sliderMin)));
    val = std::clamp(val, row.sliderMin, row.sliderMax);
    if (val != row.sliderValue) {
        dispatchAction(row.options[0].action, val);
    }
}

void SettingsWindow::beginNumericEdit(int rowIdx) {
    auto all = rows();
    if (rowIdx < 0 || rowIdx >= int(all.size())) return;
    auto const& row = all[rowIdx];
    if (!row.enabled || row.kind != SettingsRow::Kind::SliderNumeric) return;
    numericRow_ = rowIdx;
    numericText_ = std::to_wstring(row.sliderValue);
    numericReplace_ = true;
    focusZone_ = FocusZone::Row;
    focusRow_ = rowIdx;
    focusSub_ = 1;
}

void SettingsWindow::commitNumericEdit(bool cancel) {
    if (numericRow_ < 0) return;
    int r = numericRow_;
    std::wstring buf = numericText_;
    numericRow_ = -1;
    numericText_.clear();
    numericReplace_ = false;
    if (cancel) return;
    auto all = rows();
    if (r >= 0 && r < int(all.size()) && all[r].enabled &&
        all[r].kind == SettingsRow::Kind::SliderNumeric && !all[r].options.empty()) {
        if (auto parsed = parseNumericInput(buf, all[r].sliderMin, all[r].sliderMax)) {
            dispatchAction(all[r].options[0].action, *parsed);
        }
    }
}

bool SettingsWindow::handleKey(
    UINT vk,
    bool shift,
    Settings const& settings,
    int offsetMs,
    bool overlayEditing,
    std::function<void(SettingsAction, int)> const& dispatch) {
    int maxDip = Renderer::adaptiveOverlayMaxDip(settings.look, writeFactory_.get());
    auto all = layoutCategory(category_, settings, offsetMs, overlayEditing, maxDip, frame_);
    auto interactiveRow = [&](int idx) {
        return idx >= 0 && idx < int(all.size()) && all[idx].enabled && all[idx].kind != SettingsRow::Kind::Info;
    };
    auto firstRow = [&]() {
        for (int i = 0; i < int(all.size()); ++i) if (interactiveRow(i)) return i;
        return -1;
    };
    auto lastRow = [&]() {
        for (int i = int(all.size()) - 1; i >= 0; --i) if (interactiveRow(i)) return i;
        return -1;
    };
    auto stepRow = [&](int from, int delta) {
        for (int r = from + delta; r >= 0 && r < int(all.size()); r += delta) {
            if (interactiveRow(r)) return r;
        }
        return -1;
    };
    auto selectInitialSub = [&](SettingsRow const& row) {
        for (int j = 0; j < int(row.options.size()); ++j) {
            if (row.options[j].selected && row.options[j].enabled) return j;
        }
        for (int j = 0; j < int(row.options.size()); ++j) {
            if (row.options[j].enabled) return j;
        }
        return 0;
    };
    auto focusOn = [&](int r) {
        focusZone_ = FocusZone::Row;
        focusRow_ = r;
        focusSub_ = selectInitialSub(all[r]);
    };
    focusVisible_ = true;

    if (numericRow_ >= 0) {
        if (vk == VK_RETURN) {
            if (numericRow_ < int(all.size())) {
                if (auto parsed = parseNumericInput(numericText_, all[numericRow_].sliderMin, all[numericRow_].sliderMax)) {
                    if (dispatch) dispatch(all[numericRow_].options[0].action, *parsed);
                }
            }
            numericRow_ = -1;
            numericText_.clear();
            numericReplace_ = false;
            return true;
        }
        if (vk == VK_ESCAPE) {
            numericRow_ = -1;
            numericText_.clear();
            numericReplace_ = false;
            return true;
        }
    }

    if (confirmingReset_) {
        if (vk == VK_ESCAPE) {
            confirmingReset_ = false;
            focusZone_ = FocusZone::ResetButton;
            return true;
        }
        if (vk == VK_TAB || vk == VK_LEFT || vk == VK_RIGHT) {
            confirmFocus_ = confirmFocus_ == 0 ? 1 : 0;
            return true;
        }
        if (vk == VK_RETURN || vk == VK_SPACE) {
            bool accepted = (confirmFocus_ == 1);
            confirmingReset_ = false;
            focusZone_ = accepted ? FocusZone::Sidebar : FocusZone::ResetButton;
            if (accepted && dispatch) dispatch(SettingsAction::ResetToDefaults, 0);
            return true;
        }
        return true;
    }

    if (vk == VK_TAB) {
        if (numericRow_ >= 0) {
            if (numericRow_ < int(all.size())) {
                if (auto parsed = parseNumericInput(numericText_, all[numericRow_].sliderMin, all[numericRow_].sliderMax)) {
                    if (dispatch) dispatch(all[numericRow_].options[0].action, *parsed);
                }
            }
            numericRow_ = -1;
            numericText_.clear();
            numericReplace_ = false;
        }
        if (focusZone_ == FocusZone::Sidebar) {
            if (shift) {
                focusZone_ = FocusZone::Close;
            } else {
                int r = firstRow();
                if (r >= 0) focusOn(r);
                else focusZone_ = FocusZone::ResetButton;
            }
        } else if (focusZone_ == FocusZone::Row) {
            int nextR = stepRow(focusRow_, shift ? -1 : 1);
            if (nextR >= 0) focusOn(nextR);
            else focusZone_ = shift ? FocusZone::Sidebar : FocusZone::ResetButton;
        } else if (focusZone_ == FocusZone::ResetButton) {
            if (shift) {
                int r = lastRow();
                if (r >= 0) focusOn(r);
                else focusZone_ = FocusZone::Sidebar;
            } else {
                focusZone_ = FocusZone::Close;
            }
        } else {
            focusZone_ = shift ? FocusZone::ResetButton : FocusZone::Sidebar;
        }
        revealFocus();
        return true;
    }

    if (focusZone_ == FocusZone::ResetButton) {
        if (vk == VK_RETURN || vk == VK_SPACE) {
            confirmingReset_ = true;
            confirmFocus_ = 0;
            focusZone_ = FocusZone::Confirm;
            return true;
        }
        if (vk == VK_RIGHT) {
            int r = firstRow();
            if (r >= 0) {
                focusOn(r);
                revealFocus();
                return true;
            }
        }
        return false;
    }

    if (focusZone_ == FocusZone::Sidebar) {
        if (vk == VK_UP || vk == VK_DOWN) {
            int cur = int(category_);
            cur = (cur + (vk == VK_DOWN ? 1 : int(SettingsCategory::Count) - 1)) % int(SettingsCategory::Count);
            category_ = SettingsCategory(cur);
            focusRow_ = 0;
            focusSub_ = 0;
            scroll_ = 0.f;
            return true;
        }
        if (vk == VK_RIGHT || vk == VK_RETURN || vk == VK_SPACE) {
            int r = firstRow();
            if (r >= 0) {
                focusOn(r);
                revealFocus();
                return true;
            }
        }
        return false;
    }

    if (focusZone_ == FocusZone::Close) {
        if (vk == VK_LEFT || vk == VK_UP) {
            int r = lastRow();
            if (r >= 0) {
                focusOn(r);
                revealFocus();
            } else {
                focusZone_ = FocusZone::Sidebar;
            }
            return true;
        }
        return false;
    }

    if (!interactiveRow(focusRow_)) return false;
    auto const& row = all[focusRow_];
    if (vk == VK_UP || vk == VK_DOWN) {
        int r = stepRow(focusRow_, vk == VK_DOWN ? 1 : -1);
        if (r >= 0) {
            focusOn(r);
            revealFocus();
        } else if (vk == VK_UP) {
            focusZone_ = FocusZone::Sidebar;
        }
        return true;
    }

    if (row.kind == SettingsRow::Kind::SliderNumeric && !row.options.empty()) {
        if (focusSub_ == 0) {
            if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_PRIOR || vk == VK_NEXT || vk == VK_HOME || vk == VK_END) {
                int nextVal = row.sliderValue;
                if (vk == VK_HOME) nextVal = row.sliderMin;
                else if (vk == VK_END) nextVal = row.sliderMax;
                else if (vk == VK_LEFT || vk == VK_RIGHT) nextVal += (vk == VK_RIGHT ? 1 : -1) * (shift ? 5 : 1);
                else nextVal += (vk == VK_PRIOR ? 5 : -5);
                nextVal = std::clamp(nextVal, row.sliderMin, row.sliderMax);
                if (nextVal != row.sliderValue && dispatch) dispatch(row.options[0].action, nextVal);
                return true;
            }
            if (vk == VK_SPACE || vk == VK_RETURN) {
                focusSub_ = 1;
                return true;
            }
        } else if (focusSub_ == 1) {
            if (vk == VK_LEFT) {
                focusSub_ = 0;
                return true;
            }
            if (vk == VK_SPACE || vk == VK_RETURN) {
                beginNumericEdit(focusRow_);
                return true;
            }
        }
    }

    if ((vk == VK_LEFT || vk == VK_RIGHT) && row.options.size() > 1) {
        int delta = (vk == VK_RIGHT) ? 1 : -1;
        int count = int(row.options.size());
        for (int n = 1; n <= count; ++n) {
            int cand = (focusSub_ + n * delta + count) % count;
            if (row.options[cand].enabled) {
                focusSub_ = cand;
                revealFocus();
                if (row.kind == SettingsRow::Kind::Segment && dispatch) {
                    dispatch(row.options[cand].action, 0);
                }
                return true;
            }
        }
        return false;
    }
    if (vk == VK_SPACE || vk == VK_RETURN) {
        if (row.kind == SettingsRow::Kind::Toggle && row.enabled && dispatch) {
            dispatch(row.toggleAction, 0);
            return true;
        }
        if (focusSub_ >= 0 && focusSub_ < int(row.options.size()) &&
            row.options[focusSub_].enabled && dispatch) {
            dispatch(row.options[focusSub_].action, 0);
            return true;
        }
    }
    return false;
}

LRESULT CALLBACK SettingsWindow::route(HWND h, UINT msg, WPARAM w, LPARAM l) noexcept {
    auto self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<SettingsWindow*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(h, msg, w, l);
    try {
        return self->message(h, msg, w, l);
    } catch (...) {
        self->target_ = nullptr;
        if (msg == WM_PAINT) ValidateRect(h, nullptr);
        return 0;
    }
}

LRESULT SettingsWindow::message(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto dip = [h](int px) {
        UINT dpi = GetDpiForWindow(h);
        if (!dpi) dpi = 96;
        return float(px) * 96.f / float(dpi);
    };

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(h, &ps);
        struct End { HWND h; PAINTSTRUCT* ps; ~End() { EndPaint(h, ps); } } end{h, &ps};
        paint();
        return 0;
    }
    case WM_SIZE:
        if (target_) {
            RECT rc{};
            GetClientRect(h, &rc);
            target_->Resize(SizeU(std::max<UINT>(1, rc.right - rc.left), std::max<UINT>(1, rc.bottom - rc.top)));
        }
        return 0;
    case WM_DPICHANGED: {
        auto suggested = reinterpret_cast<RECT const*>(l);
        SetWindowPos(h, nullptr, suggested->left, suggested->top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        fitToMonitor(false);
        return 0;
    }
    case WM_TIMER:
        if (w == kReleaseTimer) {
            KillTimer(h, kReleaseTimer);
            if (!IsWindowVisible(h)) {
                mark_ = nullptr;
                target_ = nullptr;
                factory_ = nullptr;
            }
            return 0;
        }
        break;
    case WM_DISPLAYCHANGE:
        fitToMonitor(false);
        return 0;
    case WM_SETTINGCHANGE:
        if (w == SPI_SETWORKAREA) fitToMonitor(false);
        break;
    case WM_EXITSIZEMOVE: {
        // Only rearrange if the drag landed on a display that needs a different layout.
        MONITORINFO monitor{sizeof(monitor)};
        if (GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &monitor) &&
            SettingsFrame::forWorkArea(monitor.rcWork, GetDpiForWindow(h)) != frame_)
            fitToMonitor(false);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            float dx = dip(pt.x), dy = dip(pt.y);
            if (confirmingReset_) {
                auto r = confirmRects(frame_);
                bool onBtn = ptIn(r.cancel, dx, dy) || ptIn(r.accept, dx, dy);
                SetCursor(LoadCursorW(nullptr, onBtn ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            int sb{}, r{}, sub{};
            bool cl{};
            bool onFixed = ptIn(resetSidebarRect(frame_), dx, dy);
            bool hot = onFixed || hitTestPoint(dx, dy, sb, r, sub, cl);
            bool textCur = false;
            if (!onFixed && hot && r >= 0 && sub == 1) {
                auto all = rows();
                if (r < int(all.size()) && all[r].kind == SettingsRow::Kind::SliderNumeric) textCur = true;
            }
            SetCursor(LoadCursorW(nullptr, textCur ? IDC_IBEAM : (hot ? IDC_HAND : IDC_ARROW)));
            return TRUE;
        }
        break;
    case WM_MOUSEWHEEL:
        if (!confirmingReset_) {
            float before = scroll_;
            scrollTo(scroll_ - float(GET_WHEEL_DELTA_WPARAM(w)) / float(WHEEL_DELTA) * 56.f);
            if (scroll_ != before) InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE: {
        float dx = dip(GET_X_LPARAM(l)), dy = dip(GET_Y_LPARAM(l));
        if (confirmingReset_) {
            auto r = confirmRects(frame_);
            int hc = ptIn(r.cancel, dx, dy) ? 0 : (ptIn(r.accept, dx, dy) ? 1 : -1);
            if (hc != hoverConfirm_) {
                hoverConfirm_ = hc;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        if (dragScroll_) {
            auto bar = scrollBar(rows(), frame_, scroll_);
            float travel = bar.bottom - bar.top - bar.length;
            if (travel > 0) scrollTo((dy - *dragScroll_ - bar.top) / travel * bar.max);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (dragSliderRow_ >= 0) {
            applySliderAt(dragSliderRow_, dx);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
        TrackMouseEvent(&tme);
        int sb{}, r{}, sub{};
        bool cl{};
        bool onReset = ptIn(resetSidebarRect(frame_), dx, dy);
        if (onReset) { sb = r = sub = -1; }
        else hitTestPoint(dx, dy, sb, r, sub, cl);
        if (sb != hoverSidebar_ || r != hoverRow_ || sub != hoverSub_ ||
            cl != hoverClose_ || onReset != hoverReset_) {
            hoverSidebar_ = sb;
            hoverRow_ = r;
            hoverSub_ = sub;
            hoverClose_ = cl;
            hoverReset_ = onReset;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        hoverSidebar_ = -1;
        hoverRow_ = -1;
        hoverSub_ = -1;
        hoverClose_ = false;
        hoverReset_ = false;
        hoverConfirm_ = -1;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(h);
        focusVisible_ = false;
        float dx = dip(GET_X_LPARAM(l)), dy = dip(GET_Y_LPARAM(l));
        if (confirmingReset_) {
            auto cr = confirmRects(frame_);
            if (ptIn(cr.accept, dx, dy)) {
                confirmingReset_ = false;
                hoverConfirm_ = -1;
                focusZone_ = FocusZone::Sidebar;
                dispatchAction(SettingsAction::ResetToDefaults, 0);
            } else if (ptIn(cr.cancel, dx, dy) || !ptIn(cr.card, dx, dy)) {
                confirmingReset_ = false;
                hoverConfirm_ = -1;
                focusZone_ = FocusZone::ResetButton;
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (ptIn(resetSidebarRect(frame_), dx, dy)) {
            if (numericRow_ >= 0) commitNumericEdit(false);
            confirmingReset_ = true;
            focusVisible_ = true;
            confirmFocus_ = 0;
            hoverConfirm_ = -1;
            focusZone_ = FocusZone::Confirm;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        {
            auto bar = scrollBar(rows(), frame_, scroll_);
            if (bar.visible() && dx >= bar.x - 7.f && dx <= bar.x + 7.f && dy >= bar.top && dy <= bar.bottom) {
                bool onThumb = dy >= bar.thumb && dy <= bar.thumb + bar.length;
                dragScroll_ = onThumb ? dy - bar.thumb : bar.length * .5f;
                float travel = bar.bottom - bar.top - bar.length;
                if (!onThumb && travel > 0) scrollTo((dy - *dragScroll_ - bar.top) / travel * bar.max);
                SetCapture(h);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
        }
        int sb{}, r{}, sub{};
        bool cl{};
        if (hitTestPoint(dx, dy, sb, r, sub, cl)) {
            if (cl) {
                commitNumericEdit(true);
                hide();
                return 0;
            }
            if (sb >= 0) {
                focusZone_ = FocusZone::Sidebar;
                setCategory(SettingsCategory(sb));
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (r >= 0) {
                auto all = rows();
                if (r < int(all.size())) {
                    if (numericRow_ >= 0 && !(all[r].kind == SettingsRow::Kind::SliderNumeric && sub == 1 && r == numericRow_)) {
                        commitNumericEdit(false);
                        all = rows();
                    }
                    focusZone_ = FocusZone::Row;
                    focusRow_ = r;
                    focusSub_ = std::max(0, sub);
                    if (all[r].kind == SettingsRow::Kind::SliderNumeric) {
                        if (sub == 0) {
                            dragSliderRow_ = r;
                            SetCapture(h);
                            applySliderAt(r, dx);
                        } else if (sub == 1) {
                            beginNumericEdit(r);
                        }
                        InvalidateRect(h, nullptr, FALSE);
                        return 0;
                    }
                    if (sub >= 0 && sub < int(all[r].options.size()) && all[r].options[sub].enabled) {
                        dispatchAction(all[r].options[sub].action, 0);
                    } else if (all[r].kind == SettingsRow::Kind::Toggle && all[r].enabled) {
                        dispatchAction(all[r].toggleAction, 0);
                    }
                    InvalidateRect(h, nullptr, FALSE);
                    return 0;
                }
            }
        } else {
            if (numericRow_ >= 0) {
                commitNumericEdit(false);
                InvalidateRect(h, nullptr, FALSE);
            }
            if (dy <= kHeader) {
                ReleaseCapture();
                SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                return 0;
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
        if (dragSliderRow_ >= 0 || dragScroll_) {
            dragSliderRow_ = -1;
            dragScroll_.reset();
            if (GetCapture() == h) ReleaseCapture();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_CHAR: {
        wchar_t ch = wchar_t(w);
        if (numericRow_ < 0 && ch >= L'0' && ch <= L'9' && focusZone_ == FocusZone::Row) {
            auto all = rows();
            if (focusRow_ >= 0 && focusRow_ < int(all.size()) &&
                all[focusRow_].kind == SettingsRow::Kind::SliderNumeric &&
                all[focusRow_].enabled && focusSub_ == 1) {
                beginNumericEdit(focusRow_);
            }
        }
        if (numericRow_ >= 0) {
            if (ch == L'\b') {
                if (numericReplace_) {
                    numericText_.clear();
                    numericReplace_ = false;
                } else if (!numericText_.empty()) {
                    numericText_.pop_back();
                }
                InvalidateRect(h, nullptr, FALSE);
            } else if (ch >= L'0' && ch <= L'9') {
                if (numericReplace_) {
                    numericText_.clear();
                    numericReplace_ = false;
                }
                if (numericText_.size() < 4) numericText_.push_back(ch);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        break;
    }
    case WM_KEYDOWN: {
        auto dispatch = [this](SettingsAction act, int val) { dispatchAction(act, val); };
        if (numericRow_ >= 0 && (w == VK_RETURN || w == VK_ESCAPE)) {
            commitNumericEdit(w == VK_ESCAPE);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (confirmingReset_) {
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            handleKey(UINT(w), shift, snapshot_, offsetMs_, overlayEditing_, dispatch);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (w == VK_ESCAPE) {
            hide();
            return 0;
        }
        if (focusZone_ == FocusZone::Close && (w == VK_RETURN || w == VK_SPACE)) {
            hide();
            return 0;
        }
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        bool handled = handleKey(UINT(w), shift, snapshot_, offsetMs_, overlayEditing_, dispatch);
        InvalidateRect(h, nullptr, FALSE);
        if (handled) return 0;
        break;
    }
    case WM_ACTIVATE:
        stack(h,player_,LOWORD(w)!=WA_INACTIVE);
        break;
    case WM_SHOWWINDOW:
        if (!w && !l) stack(h,player_,false);
        break;
    case WM_CLOSE:
        commitNumericEdit(true);
        hide();
        return 0;
    case WM_DESTROY:
        numericRow_ = -1;
        dragSliderRow_ = -1;
        dragScroll_.reset();
        target_ = nullptr;
        hwnd_ = nullptr;
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

} // namespace wave
