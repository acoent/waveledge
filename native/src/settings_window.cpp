#include "settings_window.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <dwmapi.h>
#include <windowsx.h>

namespace wave {
using namespace D2D1;
using winrt::check_hresult;
using Clock = std::chrono::steady_clock;

namespace {

D2D1_COLOR_F toColor(theme::Color c, float opacity = 1.0f) {
    return ColorF(c.to_rgb24(), c.a_f() * opacity);
}

constexpr wchar_t const* kCategoryNames[int(SettingsCategory::Count)] = {
    L"General", L"Appearance", L"Lyrics", L"Floating", L"Typography", L"Animations"
};

constexpr D2D1_RECT_F kCloseRect{562.f, 15.f, 586.f, 39.f};
constexpr float kSidebarWidth = 148.f;
constexpr float kHeaderHeight = 54.f;
constexpr float kContentLeft = 166.f;
constexpr float kContentRight = 582.f;

D2D1_RECT_F resetSidebarRect() {
    float bottom = float(SettingsWindow::windowHeight) - 12.f;
    return RectF(12.f, bottom - 32.f, 136.f, bottom);
}

constexpr D2D1_RECT_F kConfirmCard{118.f, 154.f, 482.f, 354.f};
constexpr D2D1_RECT_F kConfirmCancel{270.f, 306.f, 356.f, 338.f};
constexpr D2D1_RECT_F kConfirmAccept{364.f, 306.f, 466.f, 338.f};

bool ptIn(D2D1_RECT_F r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_RECT_F sidebarItemRect(int idx) {
    float top = 64.f + float(idx) * 38.f;
    return RectF(12.f, top, 136.f, top + 32.f);
}

std::wstring formatOffsetLabel(int offsetMs) {
    if (offsetMs > 0) return L"+" + std::to_wstring(offsetMs) + L" ms";
    return std::to_wstring(offsetMs) + L" ms";
}

struct DrawCtx {
    ID2D1Factory* factory;
    ID2D1RenderTarget* rt;
    IDWriteFactory* fonts;
    winrt::com_ptr<ID2D1SolidColorBrush> brush;

    DrawCtx(ID2D1Factory* fac, ID2D1RenderTarget* target, IDWriteFactory* wr)
        : factory(fac), rt(target), fonts(wr) {
        check_hresult(rt->CreateSolidColorBrush(ColorF(0xffffff), brush.put()));
    }

    void fillRound(D2D1_RECT_F r, float rad, theme::Color c, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->FillRoundedRectangle(RoundedRect(r, rad, rad), brush.get());
    }

    void strokeRound(D2D1_RECT_F r, float rad, theme::Color c, float w = 1.0f, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->DrawRoundedRectangle(RoundedRect(r, rad, rad), brush.get(), w);
    }

    void dot(float cx, float cy, float rad, theme::Color c, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->FillEllipse(Ellipse(Point2F(cx, cy), rad, rad), brush.get());
    }

    void line(float x1, float y1, float x2, float y2, theme::Color c, float w = 1.5f, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        rt->DrawLine(Point2F(x1, y1), Point2F(x2, y2), brush.get(), w);
    }

    winrt::com_ptr<IDWriteTextFormat> format(theme::TypographyStyle const& style, bool wrap = false) {
        auto face = winrt::to_hstring(style.font_family);
        winrt::com_ptr<IDWriteTextFormat> fmt;
        check_hresult(fonts->CreateTextFormat(
            face.c_str(),
            nullptr,
            DWRITE_FONT_WEIGHT(style.weight),
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            style.size_dip,
            L"en-US",
            fmt.put()));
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
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, float alpha = 1.0f) {
        brush->SetColor(toColor(c, alpha));
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rt->DrawText(str.data(), UINT32(str.size()), fmt, rect, brush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void drawToggle(D2D1_RECT_F r, bool on, bool enabled, bool focused, theme::ResolvedTheme const& t) {
        float h = r.bottom - r.top, rad = h * 0.5f;
        theme::Color bg = !enabled ? t.controls.disabled_bg : (on ? t.accents.accent : t.controls.interactive_bg);
        fillRound(r, rad, bg);
        if (!on || !enabled) {
            strokeRound(r, rad, enabled ? t.surfaces.border : t.controls.disabled_bg, 1.0f);
        }
        float knobR = rad - 3.f;
        float knobX = on ? (r.right - rad) : (r.left + rad);
        float knobY = (r.top + r.bottom) * 0.5f;
        theme::Color knobFg = !enabled ? t.controls.disabled_fg : (on ? t.accents.on_accent : t.text.primary);
        dot(knobX, knobY, knobR, knobFg);
        if (focused) {
            strokeRound(RectF(r.left - 3.f, r.top - 3.f, r.right + 3.f, r.bottom + 3.f), rad + 2.f, t.controls.focus_ring, 1.6f);
        }
    }

    void drawCategoryGlyph(int cat, float cx, float cy, theme::Color c) {
        switch (cat) {
        case 0:
            line(cx - 5.f, cy - 3.5f, cx + 5.f, cy - 3.5f, c, 1.4f);
            line(cx - 5.f, cy + 3.5f, cx + 5.f, cy + 3.5f, c, 1.4f);
            dot(cx + 2.f, cy - 3.5f, 2.0f, c);
            dot(cx - 2.f, cy + 3.5f, 2.0f, c);
            break;
        case 1:
            brush->SetColor(toColor(c));
            rt->DrawEllipse(Ellipse(Point2F(cx, cy), 5.5f, 5.5f), brush.get(), 1.4f);
            dot(cx, cy, 2.1f, c);
            break;
        case 2:
            line(cx - 5.f, cy - 3.5f, cx + 5.f, cy - 3.5f, c, 1.5f);
            line(cx - 5.f, cy, cx + 5.f, cy, c, 1.5f);
            line(cx - 5.f, cy + 3.5f, cx + 1.5f, cy + 3.5f, c, 1.5f);
            break;
        case 3:
            strokeRound(RectF(cx - 5.5f, cy - 4.5f, cx + 2.5f, cy + 2.5f), 1.5f, c, 1.3f);
            fillRound(RectF(cx - 2.f, cy - 1.5f, cx + 5.5f, cy + 4.5f), 1.5f, c, 0.35f);
            strokeRound(RectF(cx - 2.f, cy - 1.5f, cx + 5.5f, cy + 4.5f), 1.5f, c, 1.3f);
            break;
        case 4:
            line(cx - 4.f, cy + 4.f, cx - 0.5f, cy - 4.5f, c, 1.4f);
            line(cx - 0.5f, cy - 4.5f, cx + 3.f, cy + 4.f, c, 1.4f);
            line(cx - 2.5f, cy + 1.5f, cx + 1.5f, cy + 1.5f, c, 1.3f);
            line(cx + 4.5f, cy - 1.f, cx + 4.5f, cy + 4.f, c, 1.3f);
            break;
        default:
            line(cx - 5.f, cy + 1.f, cx - 2.f, cy - 3.f, c, 1.5f);
            line(cx - 2.f, cy - 3.f, cx + 2.f, cy + 3.f, c, 1.5f);
            line(cx + 2.f, cy + 3.f, cx + 5.f, cy - 1.f, c, 1.5f);
            break;
        }
    }
};

void renderScene(
    ID2D1Factory* factory,
    ID2D1RenderTarget* rt,
    IDWriteFactory* fonts,
    SettingsCategory category,
    Settings const& settings,
    Visuals const& visuals,
    int offsetMs,
    bool overlayEditing,
    int maxFontDip,
    SettingsWindow::FocusZone focusZone,
    int focusRow,
    int focusSub,
    int hoverSidebar,
    int hoverRow,
    int hoverSub,
    bool hoverClose,
    bool hoverReset,
    bool confirmingReset,
    int confirmFocus,
    int hoverConfirm,
    int numericEditRow,
    std::wstring_view numericText) {

    auto t = visuals.sample(Clock::now());
    DrawCtx c(factory, rt, fonts);

    auto titleFmt = c.format({t.typography.headline.font_family, 16.f, theme::FontWeight::semibold, theme::FontStyle::normal});
    auto sectionFmt = c.format({t.typography.headline.font_family, 17.f, theme::FontWeight::semibold, theme::FontStyle::normal});
    auto labelFmt = c.format({t.typography.body.font_family, 13.f, theme::FontWeight::semibold, theme::FontStyle::normal});
    auto descFmt = c.format({t.typography.caption.font_family, 11.2f, theme::FontWeight::regular, theme::FontStyle::normal}, true);
    auto oneLineFmt = c.format({t.typography.caption.font_family, 11.2f, theme::FontWeight::regular, theme::FontStyle::normal}, false);
    auto optFmt = c.format({t.typography.caption.font_family, 11.5f, theme::FontWeight::semibold, theme::FontStyle::normal});
    auto sideFmt = c.format({t.typography.body.font_family, 12.8f, theme::FontWeight::semibold, theme::FontStyle::normal});

    rt->BeginDraw();
    rt->Clear(toColor(t.surfaces.background));

    c.fillRound(RectF(0.f, 0.f, kSidebarWidth, float(SettingsWindow::windowHeight)), 0.f,
                mix(t.surfaces.background, t.surfaces.surface, 0.45f));
    c.line(kSidebarWidth, 1.f, kSidebarWidth, float(SettingsWindow::windowHeight) - 1.f, t.surfaces.border, 1.0f);
    c.line(kSidebarWidth + 1.f, kHeaderHeight, float(SettingsWindow::windowWidth) - 1.f, kHeaderHeight, t.surfaces.border, 1.0f);

    c.text(L"Settings", titleFmt.get(), RectF(18.f, 14.f, 136.f, 36.f), t.text.primary);
    c.text(L"Waveledge", optFmt.get(), RectF(18.f, 34.f, 136.f, 50.f), t.text.muted);

    for (int i = 0; i < int(SettingsCategory::Count); ++i) {
        auto r = sidebarItemRect(i);
        bool selected = (i == int(category));
        bool hovered = (i == hoverSidebar);
        if (selected) {
            c.fillRound(r, 7.f, t.accents.accent_subtle);
            c.fillRound(RectF(r.left, r.top + 6.f, r.left + 3.f, r.bottom - 6.f), 1.5f, t.accents.accent);
        } else if (hovered) {
            c.fillRound(r, 7.f, t.controls.hover_bg, 0.7f);
        }
        theme::Color fg = selected ? t.accents.accent : (hovered ? t.text.primary : t.text.secondary);
        c.drawCategoryGlyph(i, r.left + 16.f, (r.top + r.bottom) * 0.5f, fg);
        c.text(kCategoryNames[i], sideFmt.get(), RectF(r.left + 30.f, r.top, r.right - 8.f, r.bottom), fg);
        if (selected && focusZone == SettingsWindow::FocusZone::Sidebar) {
            c.strokeRound(r, 7.f, t.controls.focus_ring, 1.6f);
        }
    }

    c.text(kCategoryNames[int(category)], sectionFmt.get(),
           RectF(kContentLeft, 13.f, 540.f, 43.f), t.text.primary);
    if (hoverClose || focusZone == SettingsWindow::FocusZone::Close) {
        c.fillRound(kCloseRect, 6.f, t.controls.hover_bg);
    }
    theme::Color closeFg = (hoverClose || focusZone == SettingsWindow::FocusZone::Close) ? t.text.primary : t.text.muted;
    float ccx = (kCloseRect.left + kCloseRect.right) * 0.5f;
    float ccy = (kCloseRect.top + kCloseRect.bottom) * 0.5f;
    c.line(ccx - 4.5f, ccy - 4.5f, ccx + 4.5f, ccy + 4.5f, closeFg, 1.6f);
    c.line(ccx + 4.5f, ccy - 4.5f, ccx - 4.5f, ccy + 4.5f, closeFg, 1.6f);
    if (focusZone == SettingsWindow::FocusZone::Close) {
        c.strokeRound(kCloseRect, 6.f, t.controls.focus_ring, 1.6f);
    }

    auto rows = SettingsWindow::layoutCategory(category, settings, offsetMs, overlayEditing, maxFontDip);
    for (size_t idx = 0; idx < rows.size(); ++idx) {
        auto const& row = rows[idx];
        bool rowFocused = (focusZone == SettingsWindow::FocusZone::Row && focusRow == int(idx));
        c.fillRound(row.rowRect, 8.f, t.surfaces.surface, row.enabled ? 0.92f : 0.45f);
        c.strokeRound(row.rowRect, 8.f, rowFocused ? t.controls.focus_ring : t.surfaces.border,
                      rowFocused ? 1.5f : 1.0f, row.enabled ? 0.9f : 0.45f);

        theme::Color titleCol = row.enabled ? t.text.primary : t.controls.disabled_fg;
        theme::Color descCol = row.enabled ? t.text.secondary : t.controls.disabled_fg;

        if (row.kind == SettingsRow::Kind::Info) {
            c.text(row.label, labelFmt.get(),
                   RectF(row.rowRect.left + 12.f, row.rowRect.top + 8.f, row.rowRect.right - 12.f, row.rowRect.top + 26.f),
                   titleCol);
            c.text(row.description, descFmt.get(),
                   RectF(row.rowRect.left + 12.f, row.rowRect.top + 28.f, row.rowRect.right - 12.f, row.rowRect.bottom - 8.f),
                   descCol);
            continue;
        }

        if (row.kind == SettingsRow::Kind::Toggle) {
            float textRight = row.options.empty() ? row.rowRect.right - 64.f : row.options[0].rect.left - 12.f;
            c.text(row.label, labelFmt.get(),
                   RectF(row.rowRect.left + 12.f, row.rowRect.top + 5.f, textRight, row.rowRect.top + 22.f),
                   titleCol);
            if (!row.description.empty()) {
                c.text(row.description, oneLineFmt.get(),
                       RectF(row.rowRect.left + 12.f, row.rowRect.top + 22.f, textRight, row.rowRect.bottom - 4.f),
                       descCol);
            }
            if (!row.options.empty()) {
                c.drawToggle(row.options[0].rect, row.checked, row.enabled, rowFocused, t);
            }
            continue;
        }

        float headerBottom = row.rowRect.top + 22.f;
        float valueRight = row.rowRect.right - 12.f;
        if (!row.valueText.empty()) {
            c.text(row.valueText, optFmt.get(),
                   RectF(row.rowRect.left + 190.f, row.rowRect.top + 5.f, valueRight, headerBottom),
                   row.enabled ? t.accents.accent : t.controls.disabled_fg,
                   DWRITE_TEXT_ALIGNMENT_TRAILING);
        }
        c.text(row.label, labelFmt.get(),
               RectF(row.rowRect.left + 12.f, row.rowRect.top + 5.f,
                     row.valueText.empty() ? valueRight : row.rowRect.left + 186.f, headerBottom),
               titleCol);

        if (row.kind == SettingsRow::Kind::SliderNumeric && row.options.size() >= 2) {
            auto const& trOpt = row.options[0];
            auto const& numOpt = row.options[1];
            float trackLeft = trOpt.rect.left + 6.f;
            float trackRight = trOpt.rect.right - 6.f;
            float trackY = (trOpt.rect.top + trOpt.rect.bottom) * 0.5f;
            float span = float(std::max(1, row.sliderMax - row.sliderMin));
            float frac = std::clamp(float(row.sliderValue - row.sliderMin) / span, 0.f, 1.f);
            float thumbX = trackLeft + frac * std::max(1.f, trackRight - trackLeft);

            theme::Color trBg = row.enabled ? t.lyrics.progress_track : t.controls.disabled_bg;
            theme::Color fillCol = row.enabled ? t.accents.accent : t.controls.disabled_fg;
            c.fillRound(RectF(trackLeft, trackY - 2.2f, trackRight, trackY + 2.2f), 2.2f, trBg);
            if (thumbX > trackLeft) {
                c.fillRound(RectF(trackLeft, trackY - 2.2f, thumbX, trackY + 2.2f), 2.2f, fillCol);
            }
            bool sliderHot = (hoverRow == int(idx) && hoverSub == 0 && row.enabled);
            bool sliderFocus = (rowFocused && focusSub == 0);
            c.dot(thumbX, trackY, sliderHot || sliderFocus ? 7.0f : 6.0f, fillCol);
            c.dot(thumbX, trackY, 2.5f, row.enabled ? t.accents.on_accent : t.controls.disabled_bg);
            if (sliderFocus) {
                c.strokeRound(RectF(trOpt.rect.left, trOpt.rect.top, trOpt.rect.right, trOpt.rect.bottom),
                              6.f, t.controls.focus_ring, 1.4f);
            }

            bool isEditingField = (numericEditRow == int(idx));
            bool numFocus = (rowFocused && focusSub == 1) || isEditingField;
            theme::Color boxFill = !row.enabled ? t.controls.disabled_bg
                : (isEditingField ? t.surfaces.background : t.controls.interactive_bg);
            theme::Color boxStroke = !row.enabled ? t.controls.disabled_bg
                : (numFocus ? t.controls.focus_ring : t.surfaces.border);
            c.fillRound(numOpt.rect, 6.f, boxFill);
            c.strokeRound(numOpt.rect, 6.f, boxStroke, numFocus ? 1.6f : 1.0f);

            std::wstring display = isEditingField
                ? (std::wstring(numericText) + L"|")
                : (std::to_wstring(row.sliderValue) + row.unitSuffix);
            c.text(display, optFmt.get(), numOpt.rect,
                   row.enabled ? t.text.primary : t.controls.disabled_fg, DWRITE_TEXT_ALIGNMENT_CENTER);
            continue;
        }

        if (row.hasSwatch) {
            auto sw = RectF(row.rowRect.left + 12.f, row.rowRect.top + 27.f, row.rowRect.left + 32.f, row.rowRect.top + 47.f);
            c.fillRound(sw, 5.f, theme::Color::from_rgb24(row.swatchRgb));
            c.strokeRound(sw, 5.f, t.surfaces.border, 1.0f);
        } else if (!row.description.empty()) {
            float btnTop = row.options.empty() ? row.rowRect.bottom : row.options.front().rect.top;
            float descRight = (btnTop >= row.rowRect.top + 32.f)
                ? row.rowRect.right - 12.f
                : (row.options.empty() ? row.rowRect.right - 12.f : std::max(row.rowRect.left + 20.f, row.options.front().rect.left - 10.f));
            float descBottom = (btnTop >= row.rowRect.top + 32.f) ? btnTop - 2.f : row.rowRect.bottom - 4.f;
            bool recovery=!row.options.empty() && row.options.back().action==SettingsAction::RestoreOverlay;
            c.text(row.description, recovery?descFmt.get():oneLineFmt.get(),
                   RectF(row.rowRect.left + 12.f, row.rowRect.top + 20.f, descRight, descBottom),
                   descCol);
        }

        if (row.kind == SettingsRow::Kind::DualStepper) {
            c.text(row.secondaryValueText, optFmt.get(),
                   RectF(row.rowRect.left + 152.f, row.rowRect.top + 23.f, row.rowRect.right - 152.f, row.rowRect.bottom - 6.f),
                   row.enabled ? t.text.muted : t.controls.disabled_fg, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        for (size_t optIdx = 0; optIdx < row.options.size(); ++optIdx) {
            auto const& opt = row.options[optIdx];
            bool optEnabled = row.enabled && opt.enabled;
            bool isHov = (hoverRow == int(idx) && hoverSub == int(optIdx) && optEnabled);
            bool isSubFocus = (rowFocused && focusSub == int(optIdx));

            theme::Color fill = !optEnabled ? t.controls.disabled_bg
                : (opt.selected ? t.accents.accent : (isHov ? t.controls.hover_bg : t.controls.interactive_bg));
            theme::Color textCol = !optEnabled ? t.controls.disabled_fg
                : (opt.selected ? t.accents.on_accent : t.controls.interactive_fg);

            c.fillRound(opt.rect, 6.f, fill);
            if (!opt.selected && optEnabled) {
                c.strokeRound(opt.rect, 6.f, t.surfaces.border, 1.0f, 0.7f);
            }
            c.text(opt.text, optFmt.get(), opt.rect, textCol, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (isSubFocus) {
                c.strokeRound(RectF(opt.rect.left - 1.5f, opt.rect.top - 1.5f, opt.rect.right + 1.5f, opt.rect.bottom + 1.5f),
                              6.5f, t.controls.focus_ring, 1.6f);
            }
        }
    }

    // Reset defaults button pinned at bottom of sidebar.
    {
        auto rr = resetSidebarRect();
        bool focusReset = (focusZone == SettingsWindow::FocusZone::ResetButton);
        c.fillRound(rr, 7.f, hoverReset ? t.controls.hover_bg : t.controls.interactive_bg);
        c.strokeRound(rr, 7.f, focusReset ? t.controls.focus_ring : t.surfaces.border,
                      focusReset ? 1.6f : 1.0f, focusReset ? 1.0f : 0.75f);
        c.text(L"Reset defaults…", optFmt.get(), rr,
               hoverReset ? t.text.primary : t.text.secondary, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    c.strokeRound(RectF(0.5f, 0.5f, float(SettingsWindow::windowWidth) - 0.5f, float(SettingsWindow::windowHeight) - 0.5f),
                  8.f, t.surfaces.border, 1.0f, 0.9f);

    if (confirmingReset) {
        c.brush->SetColor(ColorF(0x000000, t.is_dark ? 0.58f : 0.36f));
        rt->FillRectangle(RectF(0.f, 0.f, float(SettingsWindow::windowWidth), float(SettingsWindow::windowHeight)), c.brush.get());
        c.fillRound(kConfirmCard, 12.f, t.surfaces.background.with_alpha(255));
        c.fillRound(kConfirmCard, 12.f, t.surfaces.surface.with_alpha(255));
        c.strokeRound(kConfirmCard, 12.f, t.surfaces.border, 1.2f);
        c.text(L"Reset settings to defaults?", titleFmt.get(),
               RectF(kConfirmCard.left + 18.f, kConfirmCard.top + 16.f, kConfirmCard.right - 18.f, kConfirmCard.top + 42.f),
               t.text.primary);
        c.text(L"Reset all preferences, including window positions, close behavior and presentation settings? "
               L"Waveledge will forget your lyrics folder and turn off online lookup. "
               L"Your files and music playback are unaffected.",
               descFmt.get(),
               RectF(kConfirmCard.left + 18.f, kConfirmCard.top + 46.f, kConfirmCard.right - 18.f, kConfirmCard.top + 136.f),
               t.text.secondary);

        bool cancelHov = hoverConfirm == 0;
        bool cancelFoc = confirmFocus == 0;
        c.fillRound(kConfirmCancel, 7.f, cancelHov ? t.controls.hover_bg : t.controls.interactive_bg);
        c.strokeRound(kConfirmCancel, 7.f, cancelFoc ? t.controls.focus_ring : t.surfaces.border,
                      cancelFoc ? 1.8f : 1.0f);
        c.text(L"Cancel", optFmt.get(), kConfirmCancel, t.controls.interactive_fg, DWRITE_TEXT_ALIGNMENT_CENTER);

        bool okHov = hoverConfirm == 1;
        bool okFoc = confirmFocus == 1;
        c.fillRound(kConfirmAccept, 7.f, t.accents.accent, okHov ? 0.88f : 1.0f);
        if (okFoc) {
            c.strokeRound(RectF(kConfirmAccept.left - 1.5f, kConfirmAccept.top - 1.5f, kConfirmAccept.right + 1.5f, kConfirmAccept.bottom + 1.5f),
                          8.f, t.controls.focus_ring, 1.8f);
        }
        c.text(L"Reset defaults", optFmt.get(), kConfirmAccept, t.accents.on_accent, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    auto hr = rt->EndDraw();
    if (hr != D2DERR_RECREATE_TARGET) check_hresult(hr);
}

void addSegmentOptions(
    SettingsRow& row,
    std::initializer_list<std::tuple<wchar_t const*, SettingsAction, bool>> items,
    float top,
    float bottom,
    float leftEdge,
    float rightEdge,
    float gap = 6.f) {
    int n = int(items.size());
    float w = (rightEdge - leftEdge - gap * float(n - 1)) / float(n);
    int i = 0;
    for (auto const& [label, act, sel] : items) {
        float x0 = leftEdge + float(i) * (w + gap);
        row.options.push_back({label, act, sel, true, RectF(x0, top, x0 + w, bottom)});
        ++i;
    }
}

SettingsRow makeToggleRow(float& y, wchar_t const* label, wchar_t const* desc,
                          bool checked, bool enabled, SettingsAction act, float rowHeight = 44.f) {
    SettingsRow row;
    row.kind = SettingsRow::Kind::Toggle;
    row.label = label;
    row.description = desc;
    row.checked = checked;
    row.enabled = enabled;
    row.toggleAction = act;
    row.rowRect = RectF(kContentLeft, y, kContentRight, y + rowHeight);
    float midY = y + rowHeight * 0.5f;
    D2D1_RECT_F sw = RectF(kContentRight - 50.f, midY - 11.f, kContentRight - 12.f, midY + 11.f);
    row.options.push_back({L"", act, checked, enabled, sw});
    y += rowHeight + 6.f;
    return row;
}

SettingsRow makeSliderRow(float& y, wchar_t const* label, std::wstring rightBadge, std::wstring unitSuffix,
                          int val, int minVal, int maxVal, bool enabled, SettingsAction act) {
    SettingsRow row;
    row.kind = SettingsRow::Kind::SliderNumeric;
    row.label = label;
    row.valueText = std::move(rightBadge);
    row.unitSuffix = std::move(unitSuffix);
    row.sliderValue = std::clamp(val, minVal, maxVal);
    row.sliderMin = minVal;
    row.sliderMax = maxVal;
    row.enabled = enabled;
    row.rowRect = RectF(kContentLeft, y, kContentRight, y + 54.f);
    row.options.push_back({L"Slider", act, false, enabled, RectF(kContentLeft + 12.f, y + 24.f, kContentRight - 96.f, y + 46.f)});
    row.options.push_back({L"Value", act, false, enabled, RectF(kContentRight - 86.f, y + 23.f, kContentRight - 12.f, y + 46.f)});
    y += 60.f;
    return row;
}

} // namespace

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
    int maxFontDip) {
    std::vector<SettingsRow> rows;
    float y = 64.f;
    auto const& a = settings.look;
    auto const& l = settings.lyrics;
    bool hasFloating = floating(settings);
    constexpr auto recoveryText=L"Restore shows the overlay on the primary display, always on top, with at least 88% background opacity. It turns off click-through and starts editing.";
    int fontMax = maxFontDip > 0 ? maxFontDip : Renderer::adaptiveOverlayMaxDip(a);

    switch (category) {
    case SettingsCategory::General: {
        rows.push_back(makeToggleRow(
            y, L"Close to notification tray",
            L"Hide mini player to tray on close instead of exiting.",
            settings.closeToTray, true, SettingsAction::ToggleCloseToTray, 46.f));
        rows.push_back(makeToggleRow(
            y, L"Show embedded lyrics in player",
            L"Expand synchronized lyrics beneath playback controls.",
            l.enabled && a.inlineLyrics, true, SettingsAction::ToggleInlineLyrics, 46.f));
        rows.push_back(makeToggleRow(
            y, L"Immersive lyrics mode",
            L"Transform the main player into a resizable lyrics-first view.",
            a.immersive != 0, true, SettingsAction::ToggleImmersive, 46.f));
        rows.push_back(makeToggleRow(
            y, L"Show floating lyrics overlay",
            L"Independent desktop window active even when minimized.",
            hasFloating, true, SettingsAction::ToggleFloatingLyrics, 46.f));

        SettingsRow rec;
        rec.kind = SettingsRow::Kind::Buttons;
        rec.label = L"Overlay recovery";
        rec.description = recoveryText;
        rec.enabled = true;
        rec.rowRect = RectF(kContentLeft, y, kContentRight, y + 84.f);
        rec.options.push_back({L"Restore overlay", SettingsAction::RestoreOverlay, false, true,
                               RectF(kContentRight - 144.f, y + 57.f, kContentRight - 12.f, y + 78.f)});
        rows.push_back(std::move(rec));
        y += 90.f;

        SettingsRow info;
        info.kind = SettingsRow::Kind::Info;
        info.label = L"Keyboard & lyrics interaction";
        info.description = L"Tab navigates controls, Shift+F10 or right-click opens menus, "
                           L"and clicking a synced lyric line seeks playback.";
        info.rowRect = RectF(kContentLeft, y, kContentRight, y + 66.f);
        rows.push_back(std::move(info));
        break;
    }
    case SettingsCategory::Appearance: {
        SettingsRow preset;
        preset.kind = SettingsRow::Kind::Segment;
        preset.label = L"Theme";
        preset.valueText = a.preset == 0 ? L"Dark" : a.preset == 1 ? L"Light" : a.preset == 2 ? L"OLED" : L"Adaptive";
        preset.rowRect = RectF(kContentLeft, y, kContentRight, y + 52.f);
        addSegmentOptions(preset, {
            {L"Dark", SettingsAction::PresetDark, a.preset == 0},
            {L"Light", SettingsAction::PresetLight, a.preset == 1},
            {L"OLED", SettingsAction::PresetOled, a.preset == 2},
            {L"Adaptive", SettingsAction::PresetAdaptive, a.preset == 3},
        }, y + 23.f, y + 46.f, kContentLeft + 12.f, kContentRight - 12.f);
        rows.push_back(std::move(preset));
        y += 58.f;

        SettingsRow accent;
        accent.kind = SettingsRow::Kind::Buttons;
        accent.label = L"Accent color";
        accent.valueText = a.accent < 0 ? L"Automatic" : L"Custom";
        accent.hasSwatch = true;
        accent.swatchRgb = a.accent >= 0 ? uint32_t(a.accent) : (a.preset == 1 ? 0x168068u : 0x59DCBEu);
        accent.rowRect = RectF(kContentLeft, y, kContentRight, y + 52.f);
        accent.options.push_back({L"Choose color…", SettingsAction::ChooseAccent, false, true,
                                  RectF(kContentLeft + 44.f, y + 23.f, kContentRight - 122.f, y + 46.f)});
        accent.options.push_back({L"Automatic", SettingsAction::ClearAccent, a.accent < 0, a.accent >= 0,
                                  RectF(kContentRight - 114.f, y + 23.f, kContentRight - 12.f, y + 46.f)});
        rows.push_back(std::move(accent));
        y += 58.f;

        rows.push_back(makeSliderRow(
            y, L"Player opacity", L"20–100%", L"%",
            std::clamp(a.playerOpacity,20,100), 20, 100, true, SettingsAction::SetPlayerOpacity));

        SettingsRow bgStyle;
        bgStyle.kind = SettingsRow::Kind::Segment;
        bgStyle.label = L"Background style";
        bgStyle.valueText = a.bgStyle == 0 ? L"Solid" : a.bgStyle == 1 ? L"Static gradient" : L"Ambient flow";
        bgStyle.rowRect = RectF(kContentLeft, y, kContentRight, y + 52.f);
        addSegmentOptions(bgStyle, {
            {L"Solid", SettingsAction::BgSolid, a.bgStyle == 0},
            {L"Static gradient", SettingsAction::BgStaticGradient, a.bgStyle == 1},
            {L"Ambient flow", SettingsAction::BgAmbientFlow, a.bgStyle == 2},
        }, y + 23.f, y + 46.f, kContentLeft + 12.f, kContentRight - 12.f);
        rows.push_back(std::move(bgStyle));
        y += 58.f;

        rows.push_back(makeSliderRow(
            y, L"Background effect intensity", a.bgStyle == 0 ? L"Off on Solid" : L"0–100%", L"%",
            a.bgIntensity, 0, 100, a.bgStyle != 0, SettingsAction::SetBgIntensity));

        rows.push_back(makeToggleRow(
            y, L"Active lyric glow",
            L"Restrained contrast-safe luminescence behind the active lyric line.",
            a.lyricGlow != 0, true, SettingsAction::ToggleLyricGlow, 42.f));

        rows.push_back(makeSliderRow(
            y, L"Glow intensity", a.lyricGlow == 0 ? L"Glow disabled" : L"0–100%", L"%",
            a.glowIntensity, 0, 100, a.lyricGlow != 0, SettingsAction::SetGlowIntensity));
        break;
    }
    case SettingsCategory::Lyrics: {
        rows.push_back(makeToggleRow(
            y, L"Enable synchronized lyrics",
            L"Controls lyric retrieval for all views.",
            l.enabled, true, SettingsAction::ToggleLyricsEnabled, 46.f));
        rows.push_back(makeToggleRow(
            y, L"Online lookup (LRCLIB)",
            L"Query LRCLIB when local LRC files are unavailable.",
            l.online, l.enabled, SettingsAction::ToggleOnlineLyrics, 46.f));
        rows.push_back(makeToggleRow(
            y, L"Embedded lyrics in player",
            L"Display lyrics drawer directly inside the compact player.",
            l.enabled && a.inlineLyrics, true, SettingsAction::ToggleInlineLyrics, 46.f));

        SettingsRow folder;
        folder.kind = SettingsRow::Kind::Buttons;
        folder.label = L"Local lyrics folder";
        folder.description = l.directory.empty() ? L"No local folder configured" : l.directory.wstring();
        folder.rowRect = RectF(kContentLeft, y, kContentRight, y + 66.f);
        folder.options.push_back({L"Choose folder…", SettingsAction::ChooseLyricsFolder, false, true,
                                  RectF(kContentRight - 208.f, y + 39.f, kContentRight - 84.f, y + 60.f)});
        folder.options.push_back({L"Clear", SettingsAction::ClearLyricsFolder, false, !l.directory.empty(),
                                  RectF(kContentRight - 78.f, y + 39.f, kContentRight - 12.f, y + 60.f)});
        rows.push_back(std::move(folder));
        y += 72.f;

        SettingsRow offset;
        offset.kind = SettingsRow::Kind::Stepper;
        offset.label = L"Track timing offset";
        offset.description = L"Shift active lyrics earlier (+) or later (−) for this track.";
        offset.valueText = formatOffsetLabel(offsetMs);
        offset.enabled = l.enabled;
        offset.rowRect = RectF(kContentLeft, y, kContentRight, y + 66.f);
        offset.options.push_back({L"−100 ms", SettingsAction::OffsetLater, false, l.enabled,
                                  RectF(kContentRight - 230.f, y + 39.f, kContentRight - 154.f, y + 60.f)});
        offset.options.push_back({L"Reset", SettingsAction::OffsetReset, false, l.enabled && offsetMs != 0,
                                  RectF(kContentRight - 148.f, y + 39.f, kContentRight - 92.f, y + 60.f)});
        offset.options.push_back({L"+100 ms", SettingsAction::OffsetEarlier, false, l.enabled,
                                  RectF(kContentRight - 86.f, y + 39.f, kContentRight - 12.f, y + 60.f)});
        rows.push_back(std::move(offset));
        break;
    }
    case SettingsCategory::Floating: {
        rows.push_back(makeToggleRow(
            y, L"Floating lyrics overlay",
            L"Independent desktop window synchronized with the current track.",
            hasFloating, true, SettingsAction::ToggleFloatingLyrics, 44.f));

        SettingsRow editor;
        editor.kind = SettingsRow::Kind::Buttons;
        editor.label = L"Overlay state & editing";
        editor.description = !hasFloating
            ? L"Enable floating lyrics above to edit or move the overlay."
            : overlayEditing
                ? (a.pass ? L"Drag to move. Done restores click-through." : L"Drag to move. Done restores interactive mode.")
                : (a.pass
                    ? L"Click-through active · edit from here or tray menu."
                    : L"Interactive (locked) · click lyrics to seek · double-click frame to edit.");
        editor.description+=L"\n";
        editor.description+=recoveryText;
        editor.valueText = !hasFloating ? L"Off"
            : overlayEditing ? L"Editing"
            : (a.pass ? L"Click-through" : L"Interactive");
        editor.enabled = true;
        editor.rowRect = RectF(kContentLeft, y, kContentRight, y + 98.f);
        editor.options.push_back({
            overlayEditing ? L"Done editing" : L"Edit placement",
            SettingsAction::ToggleEditOverlay,
            overlayEditing,
            hasFloating,
            RectF(kContentRight - 224.f, y + 71.f, kContentRight - 116.f, y + 92.f)});
        editor.options.push_back({
            L"Restore overlay",
            SettingsAction::RestoreOverlay,
            false,
            true,
            RectF(kContentRight - 110.f, y + 71.f, kContentRight - 12.f, y + 92.f)});
        rows.push_back(std::move(editor));
        y += 104.f;

        rows.push_back(makeToggleRow(
            y, L"Lock position",
            L"Keep placement fixed; unlocking enters overlay editing mode.",
            a.locked != 0, hasFloating, SettingsAction::ToggleOverlayLock, 44.f));
        rows.push_back(makeToggleRow(
            y, L"Click-through",
            L"Pass mouse clicks through; disables hover controls and seek clicks.",
            a.pass != 0, hasFloating, SettingsAction::ToggleOverlayPass, 44.f));
        rows.push_back(makeToggleRow(
            y, L"Always on top",
            L"Keep overlay above standard application windows.",
            a.top != 0, hasFloating, SettingsAction::ToggleOverlayTop, 44.f));

        rows.push_back(makeSliderRow(
            y, L"Overlay background opacity", L"0–100%", L"%",
            a.backdrop, 0, 100, hasFloating, SettingsAction::SetOverlayBackdrop));

        SettingsRow dims;
        dims.kind = SettingsRow::Kind::DualStepper;
        dims.label = L"Overlay dimensions";
        dims.valueText = std::to_wstring(a.w) + L" × " + std::to_wstring(a.h) + L" DIP";
        dims.secondaryValueText = L"W  /  H";
        dims.enabled = hasFloating;
        dims.rowRect = RectF(kContentLeft, y, kContentRight, y + 52.f);
        dims.options.push_back({L"W −", SettingsAction::OverlayNarrower, false, hasFloating && a.w > 280,
                                RectF(kContentLeft + 12.f, y + 23.f, kContentLeft + 76.f, y + 46.f)});
        dims.options.push_back({L"W +", SettingsAction::OverlayWider, false, hasFloating && a.w < 1600,
                                RectF(kContentLeft + 82.f, y + 23.f, kContentLeft + 146.f, y + 46.f)});
        dims.options.push_back({L"H −", SettingsAction::OverlayShorter, false, hasFloating && a.h > 96,
                                RectF(kContentRight - 146.f, y + 23.f, kContentRight - 82.f, y + 46.f)});
        dims.options.push_back({L"H +", SettingsAction::OverlayTaller, false, hasFloating && a.h < 640,
                                RectF(kContentRight - 76.f, y + 23.f, kContentRight - 12.f, y + 46.f)});
        rows.push_back(std::move(dims));
        break;
    }
    case SettingsCategory::Typography: {
        SettingsRow family;
        family.kind = SettingsRow::Kind::Segment;
        family.label = L"Font family";
        family.valueText = a.family == 0 ? L"Segoe UI" : a.family == 1 ? L"Georgia" : L"Calibri";
        family.rowRect = RectF(kContentLeft, y, kContentRight, y + 54.f);
        addSegmentOptions(family, {
            {L"Segoe UI", SettingsAction::FontSegoe, a.family == 0},
            {L"Georgia", SettingsAction::FontGeorgia, a.family == 1},
            {L"Calibri", SettingsAction::FontCalibri, a.family == 2},
        }, y + 24.f, y + 48.f, kContentLeft + 12.f, kContentRight - 12.f);
        rows.push_back(std::move(family));
        y += 60.f;

        std::wstring fontBadge = a.fitToWindow
            ? (L"Auto-fit active (saved " + std::to_wstring(a.lyricSize) + L")")
            : (L"12–" + std::to_wstring(fontMax) + L" DIP adaptive");
        rows.push_back(makeSliderRow(
            y, L"Lyric font size", fontBadge, L" DIP",
            std::min(a.lyricSize, fontMax), 12, fontMax, !a.fitToWindow, SettingsAction::SetFontSize));

        rows.push_back(makeToggleRow(
            y, L"Fit to window",
            L"Fit one line in Classic, Floating and Focus. Scale Full Lyrics.",
            a.fitToWindow != 0, true, SettingsAction::ToggleFitToWindow, 46.f));

        SettingsRow sp;
        sp.kind = SettingsRow::Kind::Stepper;
        sp.label = L"Line spacing";
        sp.description = L"Vertical gap between lyric lines.";
        sp.valueText = std::to_wstring(a.spacing) + L" DIP";
        sp.rowRect = RectF(kContentLeft, y, kContentRight, y + 54.f);
        sp.options.push_back({L"−2 Tighter", SettingsAction::SpacingTighter, false, a.spacing > 2,
                              RectF(kContentRight - 196.f, y + 22.f, kContentRight - 108.f, y + 46.f)});
        sp.options.push_back({L"+2 Looser", SettingsAction::SpacingLooser, false, a.spacing < 30,
                              RectF(kContentRight - 100.f, y + 22.f, kContentRight - 12.f, y + 46.f)});
        rows.push_back(std::move(sp));
        y += 60.f;

        SettingsRow align;
        align.kind = SettingsRow::Kind::Segment;
        align.label = L"Lyric text alignment";
        align.valueText = a.alignment == 0 ? L"Left" : a.alignment == 1 ? L"Center" : L"Right";
        align.rowRect = RectF(kContentLeft, y, kContentRight, y + 54.f);
        addSegmentOptions(align, {
            {L"Left", SettingsAction::AlignLeft, a.alignment == 0},
            {L"Center", SettingsAction::AlignCenter, a.alignment == 1},
            {L"Right", SettingsAction::AlignRight, a.alignment == 2},
        }, y + 24.f, y + 48.f, kContentLeft + 12.f, kContentRight - 12.f);
        rows.push_back(std::move(align));
        y += 60.f;

        rows.push_back(makeToggleRow(
            y, L"Show surrounding lines",
            a.fitToWindow ? L"Off while fitting. Full Lyrics keeps all lines." : L"Classic, Floating and Focus only. Full Lyrics keeps all lines.",
            a.context != 0, a.fitToWindow == 0, SettingsAction::ToggleContextLines, 44.f));
        break;
    }
    case SettingsCategory::Animations: {
        SettingsRow motion;
        motion.kind = SettingsRow::Kind::Segment;
        motion.label = L"Animation intensity";
        motion.valueText = a.motion == 0 ? L"Off" : a.motion == 1 ? L"Subtle" : a.motion == 2 ? L"Standard" : L"Expressive";
        motion.rowRect = RectF(kContentLeft, y, kContentRight, y + 54.f);
        addSegmentOptions(motion, {
            {L"Off", SettingsAction::MotionOff, a.motion == 0},
            {L"Subtle", SettingsAction::MotionSubtle, a.motion == 1},
            {L"Standard", SettingsAction::MotionStandard, a.motion == 2},
            {L"Expressive", SettingsAction::MotionExpressive, a.motion == 3},
        }, y + 24.f, y + 48.f, kContentLeft + 12.f, kContentRight - 12.f);
        rows.push_back(std::move(motion));
        y += 60.f;

        bool ambientMotionAvailable = (a.bgStyle == 2 && !a.reduced && a.motion > 0);
        std::wstring motionHint = (a.bgStyle != 2) ? L"Select Ambient flow"
            : (a.reduced || a.motion == 0) ? L"Paused"
            : L"0–100%";
        rows.push_back(makeSliderRow(
            y, L"Ambient motion intensity", motionHint, L"%",
            a.bgMotion, 0, 100, ambientMotionAvailable, SettingsAction::SetBgMotion));

        rows.push_back(makeToggleRow(
            y, L"Reduce motion",
            L"Use instantaneous transitions and pause ambient flow.",
            a.reduced != 0, true, SettingsAction::ToggleReduceMotion, 46.f));

        SettingsRow info;
        info.kind = SettingsRow::Kind::Info;
        info.label = L"Power & rendering behavior";
        info.description = L"Ambient animations stop completely when backgrounds are Solid or Static, "
                           L"when reduced motion is active, or while windows are hidden or transparent.";
        info.rowRect = RectF(kContentLeft, y, kContentRight, y + 66.f);
        rows.push_back(std::move(info));
        break;
    }
    default:
        break;
    }
    return rows;
}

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
void SettingsWindow::open(
    HICON icon,
    Settings const& settings,
    Visuals const& visuals,
    int offsetMs,
    bool overlayEditing,
    SettingsCategory initial,
    Callbacks callbacks, HWND player) {
    player_=player;
    icon_ = icon;
    snapshot_ = settings;
    visuals_ = visuals;
    offsetMs_ = offsetMs;
    overlayEditing_ = overlayEditing;
    category_ = initial;
    callbacks_ = std::move(callbacks);
    focusZone_ = FocusZone::Sidebar;
    focusRow_ = 0;
    focusSub_ = 0;
    numericRow_ = -1;
    numericText_.clear();
    dragSliderRow_ = -1;
    confirmingReset_ = false;
    confirmFocus_ = 0;
    hoverReset_ = false;
    hoverConfirm_ = -1;

    if (!hwnd_) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WaveledgeSettings";
        wc.lpfnWndProc = route;
        wc.hIcon = icon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) winrt::throw_last_error();

        UINT dpi = GetDpiForSystem();
        int pxW = MulDiv(windowWidth, dpi, 96);
        int pxH = MulDiv(windowHeight, dpi, 96);
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        int pxX = work.left + std::max<int>(0, (work.right - work.left - pxW) / 2);
        int pxY = work.top + std::max<int>(0, (work.bottom - work.top - pxH) / 2);

        hwnd_ = CreateWindowExW(
            WS_EX_APPWINDOW,
            wc.lpszClassName,
            L"Waveledge Settings",
            WS_POPUP | WS_CLIPCHILDREN,
            pxX, pxY, pxW, pxH,
            nullptr, nullptr, wc.hInstance, this);
        winrt::check_pointer(hwnd_);
        DWM_WINDOW_CORNER_PREFERENCE pref = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &pref, sizeof(pref));
        if (icon_) {
            auto smallIcon=LoadImageW(wc.hInstance,MAKEINTRESOURCEW(101),IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON),GetSystemMetrics(SM_CYSMICON),LR_SHARED);
            SendMessageW(hwnd_, WM_SETICON, ICON_SMALL, LPARAM(smallIcon?smallIcon:icon_));
            SendMessageW(hwnd_, WM_SETICON, ICON_BIG, LPARAM(icon_));
        }
    }
    RECT bounds{};
    MONITORINFO monitor{sizeof(monitor)};
    if (GetWindowRect(hwnd_,&bounds) &&
        GetMonitorInfoW(MonitorFromWindow(player_,MONITOR_DEFAULTTONEAREST),&monitor)) {
        auto work=monitor.rcWork;
        LONG w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
        if (bounds.right<=work.left || bounds.left>=work.right || bounds.bottom<=work.top || bounds.top>=work.bottom)
            SetWindowPos(hwnd_,nullptr,std::max(work.left,(work.left+work.right-w)/2),
                std::max(work.top,(work.top+work.bottom-h)/2),0,0,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOSIZE);
    }
    stack(hwnd_,player_,true);
    ShowWindow(hwnd_, IsIconic(hwnd_) ? SW_RESTORE : SW_SHOW);
    BringWindowToTop(hwnd_);
    SetForegroundWindow(hwnd_);
    if (GetForegroundWindow()==hwnd_) SetFocus(hwnd_);
    else stack(hwnd_,player_,false);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::close() {
    numericRow_ = -1;
    dragSliderRow_ = -1;
    confirmingReset_ = false;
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
        auto rows = layoutCategory(category_, snapshot_, offsetMs_, overlayEditing_, effectiveMaxFont());
        if (numericRow_ >= int(rows.size()) || !rows[numericRow_].enabled ||
            rows[numericRow_].kind != SettingsRow::Kind::SliderNumeric) {
            numericRow_ = -1;
            numericText_.clear();
        }
    }
    clampFocus();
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
    hoverRow_ = -1;
    hoverSub_ = -1;
    clampFocus();
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::clampFocus() {
    auto rows = layoutCategory(category_, snapshot_, offsetMs_, overlayEditing_, effectiveMaxFont());
    if (focusZone_ != FocusZone::Row) return;
    if (rows.empty()) {
        focusZone_ = FocusZone::Sidebar;
        return;
    }
    focusRow_ = std::clamp(focusRow_, 0, int(rows.size()) - 1);
    auto findFirstEnabled = [&](int start, int step) {
        for (int n = 0; n < int(rows.size()); ++n) {
            int idx = (start + n * step + int(rows.size())) % int(rows.size());
            if (rows[idx].enabled && rows[idx].kind != SettingsRow::Kind::Info) return idx;
        }
        return -1;
    };
    if (!rows[focusRow_].enabled || rows[focusRow_].kind == SettingsRow::Kind::Info) {
        int alt = findFirstEnabled(focusRow_, 1);
        if (alt < 0) {
            focusZone_ = FocusZone::Sidebar;
            return;
        }
        focusRow_ = alt;
    }
    auto const& row = rows[focusRow_];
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
    ensureFactories();
    ensureTarget();
    renderScene(factory_.get(), target_.get(), writeFactory_.get(),
                category_, snapshot_, visuals_, offsetMs_, overlayEditing_, effectiveMaxFont(),
                focusZone_, focusRow_, focusSub_,
                hoverSidebar_, hoverRow_, hoverSub_, hoverClose_,
                hoverReset_, confirmingReset_, confirmFocus_, hoverConfirm_,
                numericRow_, numericText_);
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
    int confirmFocus) {
    if (!outBitmap) return false;
    winrt::com_ptr<IWICImagingFactory> wic;
    check_hresult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put())));
    UINT pxW = UINT(MulDiv(windowWidth, dpi, 96));
    UINT pxH = UINT(MulDiv(windowHeight, dpi, 96));
    winrt::com_ptr<IWICBitmap> bmp;
    check_hresult(wic->CreateBitmap(pxW, pxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bmp.put()));
    winrt::com_ptr<ID2D1Factory> fac;
    check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, fac.put()));
    winrt::com_ptr<IDWriteFactory> wr;
    check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                      reinterpret_cast<IUnknown**>(wr.put())));
    auto props = RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        float(dpi), float(dpi));
    winrt::com_ptr<ID2D1RenderTarget> rt;
    check_hresult(fac->CreateWicBitmapRenderTarget(bmp.get(), &props, rt.put()));
    int maxDip = Renderer::adaptiveOverlayMaxDip(settings.look, wr.get());
    renderScene(fac.get(), rt.get(), wr.get(),
                category, settings, visuals, offsetMs, overlayEditing, maxDip,
                focusZone, focusRow, focusSub,
                -1, -1, -1, false,
                false, confirmingReset, confirmFocus, -1,
                numericEditRow, numericText);
    *outBitmap = bmp.detach();
    return true;
}

bool SettingsWindow::hitTestPoint(float dipX, float dipY, int& outSidebar, int& outRow, int& outSub, bool& outClose) const {
    outSidebar = -1;
    outRow = -1;
    outSub = -1;
    outClose = (dipX >= kCloseRect.left && dipX <= kCloseRect.right && dipY >= kCloseRect.top && dipY <= kCloseRect.bottom);
    if (outClose) return true;
    for (int i = 0; i < int(SettingsCategory::Count); ++i) {
        auto r = sidebarItemRect(i);
        if (dipX >= r.left && dipX <= r.right && dipY >= r.top && dipY <= r.bottom) {
            outSidebar = i;
            return true;
        }
    }
    auto rows = layoutCategory(category_, snapshot_, offsetMs_, overlayEditing_, effectiveMaxFont());
    for (int r = 0; r < int(rows.size()); ++r) {
        auto const& row = rows[r];
        if (!row.enabled || row.kind == SettingsRow::Kind::Info) continue;
        for (int s = 0; s < int(row.options.size()); ++s) {
            auto const& rect = row.options[s].rect;
            if (row.options[s].enabled && dipX >= rect.left && dipX <= rect.right && dipY >= rect.top && dipY <= rect.bottom) {
                outRow = r;
                outSub = s;
                return true;
            }
        }
        if (row.kind == SettingsRow::Kind::Toggle &&
            dipX >= row.rowRect.left && dipX <= row.rowRect.right && dipY >= row.rowRect.top && dipY <= row.rowRect.bottom) {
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
    auto rows = layoutCategory(category_, snapshot_, offsetMs_, overlayEditing_, effectiveMaxFont());
    if (rowIdx < 0 || rowIdx >= int(rows.size())) return;
    auto const& row = rows[rowIdx];
    if (!row.enabled || row.kind != SettingsRow::Kind::SliderNumeric || row.options.empty()) return;
    float left = row.options[0].rect.left + 6.f;
    float right = row.options[0].rect.right - 6.f;
    float frac = std::clamp((dipX - left) / std::max(1.f, right - left), 0.f, 1.f);
    int val = int(std::lround(float(row.sliderMin) + frac * float(row.sliderMax - row.sliderMin)));
    val = std::clamp(val, row.sliderMin, row.sliderMax);
    if (val != row.sliderValue) {
        dispatchAction(row.options[0].action, val);
    }
}

void SettingsWindow::beginNumericEdit(int rowIdx) {
    auto rows = layoutCategory(category_, snapshot_, offsetMs_, overlayEditing_, effectiveMaxFont());
    if (rowIdx < 0 || rowIdx >= int(rows.size())) return;
    auto const& row = rows[rowIdx];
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
    auto rows = layoutCategory(category_, snapshot_, offsetMs_, overlayEditing_, effectiveMaxFont());
    if (r >= 0 && r < int(rows.size()) && rows[r].enabled &&
        rows[r].kind == SettingsRow::Kind::SliderNumeric && !rows[r].options.empty()) {
        if (auto parsed = parseNumericInput(buf, rows[r].sliderMin, rows[r].sliderMax)) {
            dispatchAction(rows[r].options[0].action, *parsed);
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
    auto rows = layoutCategory(category_, settings, offsetMs, overlayEditing, maxDip);
    auto interactiveRow = [&](int idx) {
        return idx >= 0 && idx < int(rows.size()) && rows[idx].enabled && rows[idx].kind != SettingsRow::Kind::Info;
    };
    auto firstRow = [&]() {
        for (int i = 0; i < int(rows.size()); ++i) if (interactiveRow(i)) return i;
        return -1;
    };
    auto lastRow = [&]() {
        for (int i = int(rows.size()) - 1; i >= 0; --i) if (interactiveRow(i)) return i;
        return -1;
    };
    auto stepRow = [&](int from, int delta) {
        for (int r = from + delta; r >= 0 && r < int(rows.size()); r += delta) {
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

    if (numericRow_ >= 0) {
        if (vk == VK_RETURN) {
            if (numericRow_ < int(rows.size())) {
                if (auto parsed = parseNumericInput(numericText_, rows[numericRow_].sliderMin, rows[numericRow_].sliderMax)) {
                    if (dispatch) dispatch(rows[numericRow_].options[0].action, *parsed);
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
            if (numericRow_ < int(rows.size())) {
                if (auto parsed = parseNumericInput(numericText_, rows[numericRow_].sliderMin, rows[numericRow_].sliderMax)) {
                    if (dispatch) dispatch(rows[numericRow_].options[0].action, *parsed);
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
                if (r >= 0) {
                    focusZone_ = FocusZone::Row;
                    focusRow_ = r;
                    focusSub_ = selectInitialSub(rows[r]);
                } else {
                    focusZone_ = FocusZone::ResetButton;
                }
            }
        } else if (focusZone_ == FocusZone::Row) {
            int nextR = stepRow(focusRow_, shift ? -1 : 1);
            if (nextR >= 0) {
                focusRow_ = nextR;
                focusSub_ = selectInitialSub(rows[nextR]);
            } else {
                focusZone_ = shift ? FocusZone::Sidebar : FocusZone::ResetButton;
            }
        } else if (focusZone_ == FocusZone::ResetButton) {
            if (shift) {
                int r = lastRow();
                if (r >= 0) {
                    focusZone_ = FocusZone::Row;
                    focusRow_ = r;
                    focusSub_ = selectInitialSub(rows[r]);
                } else {
                    focusZone_ = FocusZone::Sidebar;
                }
            } else {
                focusZone_ = FocusZone::Close;
            }
        } else {
            if (shift) {
                focusZone_ = FocusZone::ResetButton;
            } else {
                focusZone_ = FocusZone::Sidebar;
            }
        }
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
                focusZone_ = FocusZone::Row;
                focusRow_ = r;
                focusSub_ = selectInitialSub(rows[r]);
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
            return true;
        }
        if (vk == VK_RIGHT || vk == VK_RETURN || vk == VK_SPACE) {
            int r = firstRow();
            if (r >= 0) {
                focusZone_ = FocusZone::Row;
                focusRow_ = r;
                focusSub_ = selectInitialSub(rows[r]);
                return true;
            }
        }
        return false;
    }

    if (focusZone_ == FocusZone::Close) {
        if (vk == VK_LEFT || vk == VK_UP) {
            int r = lastRow();
            if (r >= 0) {
                focusZone_ = FocusZone::Row;
                focusRow_ = r;
                focusSub_ = selectInitialSub(rows[r]);
            } else {
                focusZone_ = FocusZone::Sidebar;
            }
            return true;
        }
        return false;
    }

    if (!interactiveRow(focusRow_)) return false;
    auto const& row = rows[focusRow_];
    if (vk == VK_UP || vk == VK_DOWN) {
        int r = stepRow(focusRow_, vk == VK_DOWN ? 1 : -1);
        if (r >= 0) {
            focusRow_ = r;
            focusSub_ = selectInitialSub(rows[r]);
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

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(h, &ps);
        try {
            self->paint();
        } catch (...) {
            self->target_ = nullptr;
        }
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SIZE:
        if (self->target_) {
            RECT rc{};
            GetClientRect(h, &rc);
            self->target_->Resize(SizeU(std::max<UINT>(1, rc.right - rc.left), std::max<UINT>(1, rc.bottom - rc.top)));
        }
        return 0;
    case WM_DPICHANGED: {
        auto suggested = reinterpret_cast<RECT const*>(l);
        SetWindowPos(h, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        self->target_ = nullptr;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            UINT dpi = GetDpiForWindow(h);
            if (!dpi) dpi = 96;
            float dx = float(MulDiv(pt.x, 96, dpi));
            float dy = float(MulDiv(pt.y, 96, dpi));
            if (self->confirmingReset_) {
                bool onBtn = ptIn(kConfirmCancel, dx, dy) || ptIn(kConfirmAccept, dx, dy);
                SetCursor(LoadCursorW(nullptr, onBtn ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            int sb{}, r{}, sub{};
            bool cl{};
            bool onReset = ptIn(resetSidebarRect(), dx, dy);
            bool hot = onReset || self->hitTestPoint(dx, dy, sb, r, sub, cl);
            bool textCur = false;
            if (!onReset && hot && r >= 0 && sub == 1) {
                auto rows = layoutCategory(self->category_, self->snapshot_, self->offsetMs_,
                                           self->overlayEditing_, self->effectiveMaxFont());
                if (r < int(rows.size()) && rows[r].kind == SettingsRow::Kind::SliderNumeric) textCur = true;
            }
            SetCursor(LoadCursorW(nullptr, textCur ? IDC_IBEAM : (hot ? IDC_HAND : IDC_ARROW)));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE: {
        UINT dpi = GetDpiForWindow(h);
        if (!dpi) dpi = 96;
        float dx = float(MulDiv(GET_X_LPARAM(l), 96, dpi));
        float dy = float(MulDiv(GET_Y_LPARAM(l), 96, dpi));
        if (self->confirmingReset_) {
            int hc = ptIn(kConfirmCancel, dx, dy) ? 0 : (ptIn(kConfirmAccept, dx, dy) ? 1 : -1);
            if (hc != self->hoverConfirm_) {
                self->hoverConfirm_ = hc;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        if (self->dragSliderRow_ >= 0) {
            self->applySliderAt(self->dragSliderRow_, dx);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
        TrackMouseEvent(&tme);
        int sb{}, r{}, sub{};
        bool cl{};
        bool onReset = ptIn(resetSidebarRect(), dx, dy);
        if (!onReset) self->hitTestPoint(dx, dy, sb, r, sub, cl);
        if (sb != self->hoverSidebar_ || r != self->hoverRow_ || sub != self->hoverSub_ ||
            cl != self->hoverClose_ || onReset != self->hoverReset_) {
            self->hoverSidebar_ = sb;
            self->hoverRow_ = r;
            self->hoverSub_ = sub;
            self->hoverClose_ = cl;
            self->hoverReset_ = onReset;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->hoverSidebar_ = -1;
        self->hoverRow_ = -1;
        self->hoverSub_ = -1;
        self->hoverClose_ = false;
        self->hoverReset_ = false;
        self->hoverConfirm_ = -1;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(h);
        UINT dpi = GetDpiForWindow(h);
        if (!dpi) dpi = 96;
        float dx = float(MulDiv(GET_X_LPARAM(l), 96, dpi));
        float dy = float(MulDiv(GET_Y_LPARAM(l), 96, dpi));
        if (self->confirmingReset_) {
            if (ptIn(kConfirmAccept, dx, dy)) {
                self->confirmingReset_ = false;
                self->hoverConfirm_ = -1;
                self->focusZone_ = FocusZone::Sidebar;
                self->dispatchAction(SettingsAction::ResetToDefaults, 0);
            } else if (ptIn(kConfirmCancel, dx, dy) || !ptIn(kConfirmCard, dx, dy)) {
                self->confirmingReset_ = false;
                self->hoverConfirm_ = -1;
                self->focusZone_ = FocusZone::ResetButton;
            }
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (ptIn(resetSidebarRect(), dx, dy)) {
            if (self->numericRow_ >= 0) self->commitNumericEdit(false);
            self->confirmingReset_ = true;
            self->confirmFocus_ = 0;
            self->hoverConfirm_ = -1;
            self->focusZone_ = FocusZone::Confirm;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        int sb{}, r{}, sub{};
        bool cl{};
        if (self->hitTestPoint(dx, dy, sb, r, sub, cl)) {
            if (cl) {
                self->commitNumericEdit(true);
                ShowWindow(h, SW_HIDE);
                if (self->callbacks_.onClosed) self->callbacks_.onClosed();
                return 0;
            }
            if (sb >= 0) {
                self->focusZone_ = FocusZone::Sidebar;
                self->setCategory(SettingsCategory(sb));
                return 0;
            }
            if (r >= 0) {
                auto rows = layoutCategory(self->category_, self->snapshot_, self->offsetMs_,
                                           self->overlayEditing_, self->effectiveMaxFont());
                if (r < int(rows.size())) {
                    if (self->numericRow_ >= 0 && !(rows[r].kind == SettingsRow::Kind::SliderNumeric && sub == 1 && r == self->numericRow_)) {
                        self->commitNumericEdit(false);
                        rows = layoutCategory(self->category_, self->snapshot_, self->offsetMs_,
                                              self->overlayEditing_, self->effectiveMaxFont());
                    }
                    self->focusZone_ = FocusZone::Row;
                    self->focusRow_ = r;
                    self->focusSub_ = std::max(0, sub);
                    if (rows[r].kind == SettingsRow::Kind::SliderNumeric) {
                        if (sub == 0) {
                            self->dragSliderRow_ = r;
                            SetCapture(h);
                            self->applySliderAt(r, dx);
                        } else if (sub == 1) {
                            self->beginNumericEdit(r);
                        }
                        InvalidateRect(h, nullptr, FALSE);
                        return 0;
                    }
                    if (sub >= 0 && sub < int(rows[r].options.size()) && rows[r].options[sub].enabled) {
                        self->dispatchAction(rows[r].options[sub].action, 0);
                    } else if (rows[r].kind == SettingsRow::Kind::Toggle && rows[r].enabled) {
                        self->dispatchAction(rows[r].toggleAction, 0);
                    }
                    InvalidateRect(h, nullptr, FALSE);
                    return 0;
                }
            }
        } else {
            if (self->numericRow_ >= 0) {
                self->commitNumericEdit(false);
                InvalidateRect(h, nullptr, FALSE);
            }
            if (dy <= kHeaderHeight) {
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
        if (self->dragSliderRow_ >= 0) {
            self->dragSliderRow_ = -1;
            if (GetCapture() == h) ReleaseCapture();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_CHAR: {
        wchar_t ch = wchar_t(w);
        if (self->numericRow_ < 0 && ch >= L'0' && ch <= L'9' && self->focusZone_ == FocusZone::Row) {
            auto rows = layoutCategory(self->category_, self->snapshot_, self->offsetMs_,
                                       self->overlayEditing_, self->effectiveMaxFont());
            if (self->focusRow_ >= 0 && self->focusRow_ < int(rows.size()) &&
                rows[self->focusRow_].kind == SettingsRow::Kind::SliderNumeric &&
                rows[self->focusRow_].enabled && self->focusSub_ == 1) {
                self->beginNumericEdit(self->focusRow_);
            }
        }
        if (self->numericRow_ >= 0) {
            if (ch == L'\b') {
                if (self->numericReplace_) {
                    self->numericText_.clear();
                    self->numericReplace_ = false;
                } else if (!self->numericText_.empty()) {
                    self->numericText_.pop_back();
                }
                InvalidateRect(h, nullptr, FALSE);
            } else if (ch >= L'0' && ch <= L'9') {
                if (self->numericReplace_) {
                    self->numericText_.clear();
                    self->numericReplace_ = false;
                }
                if (self->numericText_.size() < 4) self->numericText_.push_back(ch);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        break;
    }
    case WM_KEYDOWN: {
        if (self->numericRow_ >= 0 && (w == VK_RETURN || w == VK_ESCAPE)) {
            self->commitNumericEdit(w == VK_ESCAPE);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (self->confirmingReset_) {
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            self->handleKey(UINT(w), shift, self->snapshot_, self->offsetMs_, self->overlayEditing_,
                            [&](SettingsAction act, int val) { self->dispatchAction(act, val); });
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (w == VK_ESCAPE) {
            ShowWindow(h, SW_HIDE);
            if (self->callbacks_.onClosed) self->callbacks_.onClosed();
            return 0;
        }
        if (self->focusZone_ == FocusZone::Close && (w == VK_RETURN || w == VK_SPACE)) {
            ShowWindow(h, SW_HIDE);
            if (self->callbacks_.onClosed) self->callbacks_.onClosed();
            return 0;
        }
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (self->handleKey(UINT(w), shift, self->snapshot_, self->offsetMs_, self->overlayEditing_,
                            [&](SettingsAction act, int val) { self->dispatchAction(act, val); })) {
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        break;
    }
    case WM_ACTIVATE:
        stack(h,self->player_,LOWORD(w)!=WA_INACTIVE);
        break;
    case WM_SHOWWINDOW:
        if (!w && !l) stack(h,self->player_,false);
        break;
    case WM_CLOSE:
        self->commitNumericEdit(true);
        ShowWindow(h, SW_HIDE);
        if (self->callbacks_.onClosed) self->callbacks_.onClosed();
        return 0;
    case WM_DESTROY:
        self->numericRow_ = -1;
        self->dragSliderRow_ = -1;
        self->target_ = nullptr;
        self->hwnd_ = nullptr;
        return 0;
    }
    return DefWindowProcW(h, msg, w, l);
}

} // namespace wave
