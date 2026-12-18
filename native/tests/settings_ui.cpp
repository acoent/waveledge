// Settings window regression tests: adaptive layout, every action by mouse and by
// keyboard, scrolling, branding, and the 2.1 usability fixes.
// Messages go to a window that is never shown and is created disabled, so nothing
// takes focus or activation. No settings file is read or written.
#undef NDEBUG
#include "settings_window.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <set>
#include <vector>
using namespace wave;
using winrt::check_hresult;
using Act = SettingsAction;
using Kind = SettingsRow::Kind;
using Zone = SettingsWindow::FocusZone;
constexpr int categories = int(SettingsCategory::Count);

namespace wave {
struct SettingsProbe {
    SettingsWindow ui;
    std::vector<std::pair<SettingsAction, int>> sent;

    explicit SettingsProbe(Settings const& settings, SettingsFrame frame = {}) {
        ui.ensureFactories();
        ui.snapshot_ = settings;
        ui.offsetMs_ = 300;
        ui.frame_ = frame;
        ui.callbacks_.onAction = [this](SettingsAction a, int v) { sent.emplace_back(a, v); };
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WaveledgeSettingsProbe";
        wc.lpfnWndProc = SettingsWindow::route;
        RegisterClassW(&wc);
        auto h = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"",
                                 WS_POPUP | WS_DISABLED, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, &ui);
        assert(h && ui.hwnd_ == h && !IsWindowVisible(h));
    }
    LRESULT send(UINT m, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(ui.hwnd_, m, w, l); }
    void click(float x, float y) {
        float scale = float(GetDpiForWindow(ui.hwnd_)) / 96.f;
        auto at = MAKELPARAM(int(std::lround(x * scale)), int(std::lround(y * scale)));
        send(WM_LBUTTONDOWN, MK_LBUTTON, at);
        send(WM_LBUTTONUP, 0, at);
    }
    std::vector<SettingsRow> rows() const { return ui.rows(); }
    float maxScroll() const { return SettingsWindow::maxScroll(rows(), ui.frame_); }
    void show(D2D1_RECT_F r) {
        float mid = (r.top + r.bottom) * .5f;
        ui.scrollTo(mid - (SettingsFrame::headerHeight + float(ui.frame_.height)) * .5f);
    }
    void clickOption(D2D1_RECT_F r, float fx = .5f) {
        show(r);
        float y = (r.top + r.bottom) * .5f - ui.scroll_;
        assert(y > SettingsFrame::headerHeight && y < float(ui.frame_.height));
        click(r.left + (r.right - r.left) * fx, y);
    }
    void category(int c) { ui.setCategory(SettingsCategory(c)); }
    void zone(Zone z) { ui.focusZone_ = z; }
    void key(UINT vk, bool shift = false) {
        ui.handleKey(vk, shift, ui.snapshot_, ui.offsetMs_, ui.overlayEditing_,
                     [this](SettingsAction a, int v) { sent.emplace_back(a, v); });
    }
    void monitorFit() { ui.fitToMonitor(true); }
    bool holdsDirect2D() const { return ui.factory_ != nullptr; }
};
}

namespace {

// Settings under which every control on every page is enabled.
Settings everythingEnabled() {
    Settings s;
    s.lyrics.enabled = true;
    s.lyrics.directory = L"C:\\Lyrics";
    s.look.floating = 1;
    s.look.bgStyle = 2;
    s.look.lyricGlow = 1;
    s.look.fitToWindow = 0;
    s.look.motion = 2;
    s.look.reduced = 0;
    s.look.accent = 0x3366cc;
    return s;
}

std::set<Act> offeredActions() {
    std::set<Act> all;
    for (int i = int(Act::ToggleCloseToTray); i <= int(Act::ResetToDefaults); ++i) {
        auto a = Act(i);
        if (a != Act::Opacity100 && a != Act::Opacity85 && a != Act::Opacity70) all.insert(a);
    }
    assert(all.size() == 52);
    return all;
}

SettingsFrame const frames[] = {
    SettingsFrame::fit(1900, 1000), // full
    SettingsFrame::fit(760, 496),   // labelled sidebar, short display
    SettingsFrame::fit(667, 344),   // 1366x768 at 200%
};

void layoutMatrix() {
    struct Display { int w, h; };
    int checked = 0;
    for (auto d : {Display{1366, 768}, Display{1920, 1080}}) {
        for (int percent : {100, 125, 150, 200}) {
            UINT dpi = UINT(96 * percent / 100);
            for (int edge = 0; edge < 4; ++edge) { // taskbar bottom, top, left, right
                int bar = 48 * percent / 100;
                RECT work{0, 0, d.w, d.h};
                if (edge == 0) work.bottom -= bar;
                if (edge == 1) work.top += bar;
                if (edge == 2) work.left += 72 * percent / 100;
                if (edge == 3) work.right -= 72 * percent / 100;
                auto f = SettingsFrame::forWorkArea(work, dpi);
                assert(MulDiv(f.width, dpi, 96) <= work.right - work.left);
                assert(MulDiv(f.height, dpi, 96) <= work.bottom - work.top);
                assert(f.contentRight() - f.contentLeft() >= 360.f);
                for (int c = 0; c < categories; ++c) {
                    auto rows = SettingsWindow::layoutCategory(SettingsCategory(c), everythingEnabled(), 300, false, 110, f);
                    float max = SettingsWindow::maxScroll(rows, f);
                    for (size_t i = 0; i < rows.size(); ++i) {
                        auto const& row = rows[i];
                        if (i + 1 < rows.size()) assert(row.rowRect.bottom <= rows[i + 1].rowRect.top + .01f);
                        assert(row.rowRect.left >= f.nav() && row.rowRect.right <= float(f.width));
                        assert(row.rowRect.bottom - max < float(f.height));
                        for (size_t j = 0; j < row.options.size(); ++j) {
                            auto const& o = row.options[j].rect;
                            assert(o.left >= row.rowRect.left - .01f && o.right <= row.rowRect.right + .01f);
                            assert(o.top >= row.rowRect.top && o.bottom <= row.rowRect.bottom);
                            assert(o.right - o.left >= 31.99f && o.bottom - o.top >= 31.99f);
                            for (size_t k = j + 1; k < row.options.size(); ++k) {
                                auto const& p = row.options[k].rect;
                                assert(o.right <= p.left + .01f || p.right <= o.left + .01f ||
                                       o.bottom <= p.top + .01f || p.bottom <= o.top + .01f);
                            }
                            // Some scroll position shows the whole control below the header.
                            float lowest = std::max(0.f, o.bottom - float(f.height));
                            float highest = std::min(max, o.top - SettingsFrame::headerHeight);
                            assert(lowest <= highest + .01f);
                        }
                    }
                }
                ++checked;
            }
        }
    }
    assert(checked == 32);
    assert(frames[0].mode == SettingsFrame::Mode::Wide && frames[0].width == 800 && frames[0].height == 704);
    assert(frames[1].mode == SettingsFrame::Mode::Wide && frames[1].height == 496);
    assert(frames[2].mode == SettingsFrame::Mode::Compact);
    // The full arrangement shows every default page without scrolling.
    Settings defaults;
    defaults.lyrics.enabled = true;
    defaults.look.floating = 1;
    for (int c = 0; c < categories; ++c) {
        if (SettingsCategory(c) == SettingsCategory::Animations) continue; // carries a disabled-reason line by default
        auto rows = SettingsWindow::layoutCategory(SettingsCategory(c), defaults, 0, false, 110);
        assert(SettingsWindow::maxScroll(rows, {}) == 0.f);
    }
    puts("PASS settings layout: 1366x768 and 1920x1080 at 100/125/150/200%, four taskbar edges, 32 DIP targets");
}

void everyActionByMouse() {
    for (auto frame : frames) {
        SettingsProbe p(everythingEnabled(), frame);
        for (int c = 0; c < categories; ++c) {
            p.category(c);
            auto rows = p.rows();
            for (auto const& row : rows) {
                if (row.kind == Kind::Info) continue;
                assert(row.enabled);
                for (size_t i = 0; i < row.options.size(); ++i) {
                    auto const& option = row.options[i];
                    assert(option.enabled);
                    size_t before = p.sent.size();
                    if (row.kind == Kind::SliderNumeric && i == 1) {
                        p.clickOption(option.rect);
                        assert(p.ui.isEditingNumeric() && p.sent.size() == before);
                        p.send(WM_CHAR, L'2');
                        p.send(WM_CHAR, L'4');
                        p.send(WM_KEYDOWN, VK_RETURN);
                        assert(!p.ui.isEditingNumeric());
                    } else if (row.kind == Kind::SliderNumeric) {
                        p.clickOption(option.rect, row.sliderValue == row.sliderMax ? .02f : .995f);
                    } else {
                        p.clickOption(option.rect);
                    }
                    assert(p.sent.size() == before + 1 && p.sent.back().first == option.action);
                }
            }
        }
        // Reset lives in the navigation and goes through its confirmation dialog.
        size_t before = p.sent.size();
        float bottom = float(frame.height) - 24.f;
        p.click(frame.nav() * .5f, bottom);
        assert(p.ui.isConfirmingReset() && p.sent.size() == before);
        float cardW = std::min(392.f, float(frame.width) - 24.f), cardH = std::min(222.f, float(frame.height) - 16.f);
        float left = (float(frame.width) - cardW) * .5f, top = (float(frame.height) - cardH) * .5f;
        p.click(left + cardW - 90.f, top + cardH - 36.f);
        assert(!p.ui.isConfirmingReset() && p.sent.size() == before + 1);

        std::set<Act> reached;
        for (auto const& [action, value] : p.sent) reached.insert(action);
        assert(reached == offeredActions());
    }
    puts("PASS settings mouse: all 52 actions dispatched from each of the three arrangements");
}

void everyActionByKeyboard() {
    for (auto frame : frames) {
        SettingsProbe p(everythingEnabled(), frame);
        for (int c = 0; c < categories; ++c) {
            p.category(c);
            p.zone(Zone::Sidebar);
            auto rows = p.rows();
            p.key(VK_TAB);
            while (p.ui.focusZone() == Zone::Row) {
                auto const& row = rows[size_t(p.ui.focusRow())];
                // Focus is always scrolled into view.
                auto r = row.options.empty() ? row.rowRect : row.options[size_t(p.ui.focusSub())].rect;
                assert(r.top - p.ui.scrollOffset() >= SettingsFrame::headerHeight - .5f);
                assert(r.bottom - p.ui.scrollOffset() <= float(frame.height) + .5f);
                if (row.kind == Kind::SliderNumeric) {
                    p.key(VK_HOME);
                    p.key(VK_END);
                } else if (row.kind == Kind::Toggle) {
                    p.key(VK_SPACE);
                } else if (row.kind == Kind::Segment) {
                    for (size_t i = 0; i < row.options.size(); ++i) p.key(VK_RIGHT);
                } else {
                    for (size_t i = 0; i < row.options.size(); ++i) {
                        p.key(VK_RETURN);
                        p.key(VK_RIGHT);
                    }
                }
                p.key(VK_TAB);
            }
            assert(p.ui.focusZone() == Zone::ResetButton);
            p.key(VK_TAB);
            assert(p.ui.focusZone() == Zone::Close);
            p.key(VK_TAB);
            assert(p.ui.focusZone() == Zone::Sidebar);
        }
        p.zone(Zone::ResetButton);
        p.key(VK_RETURN);
        assert(p.ui.isConfirmingReset() && p.ui.confirmFocus() == 0);
        p.key(VK_ESCAPE);
        assert(!p.ui.isConfirmingReset());
        p.key(VK_RETURN);
        p.key(VK_RIGHT);
        p.key(VK_RETURN);
        assert(p.sent.back().first == Act::ResetToDefaults);

        std::set<Act> reached;
        for (auto const& [action, value] : p.sent) reached.insert(action);
        assert(reached == offeredActions());
    }
    puts("PASS settings keyboard: all 52 actions, focus kept in view, Reset and Close in the tab order");
}

void scrolling() {
    SettingsProbe p(everythingEnabled(), frames[2]);
    p.category(int(SettingsCategory::Appearance));
    float max = p.maxScroll();
    assert(max > 0.f && p.ui.scrollOffset() == 0.f);
    p.send(WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA)));
    assert(p.ui.scrollOffset() > 0.f);
    for (int i = 0; i < 200; ++i) p.send(WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA)));
    assert(p.ui.scrollOffset() == max);
    for (int i = 0; i < 200; ++i) p.send(WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(WHEEL_DELTA)));
    assert(p.ui.scrollOffset() == 0.f);
    // The scrollbar track jumps.
    p.click(float(frames[2].width) - 7.f, float(frames[2].height) - 12.f);
    assert(p.ui.scrollOffset() > max * .8f && p.sent.empty());
    // A new page starts at the top.
    p.category(int(SettingsCategory::Lyrics));
    assert(p.ui.scrollOffset() == 0.f);
    // The first row of the new page takes clicks straight away: nothing covers the column.
    auto toggle = p.rows()[0].options[0].rect;
    p.clickOption(toggle);
    assert(p.sent.size() == 1 && p.sent.back().first == Act::ToggleLyricsEnabled);
    puts("PASS settings scrolling: wheel clamps, scrollbar, page reset");
}

void usabilityFixes() {
    auto s = everythingEnabled();
    auto rows = [&](SettingsCategory c) { return SettingsWindow::layoutCategory(c, s, 0, false, 110); };

    // Automatic is a normal, selected choice when no custom accent is set.
    s.look.accent = -1;
    auto accent = rows(SettingsCategory::Appearance)[1];
    assert(accent.options[1].action == Act::ClearAccent && accent.options[1].enabled && accent.options[1].selected);

    // A disabled switch still reports whether it is on.
    s.look.floating = 0;
    s.look.locked = s.look.pass = s.look.top = 1;
    auto floating = rows(SettingsCategory::Floating);
    for (int i : {2, 3, 4}) assert(!floating[size_t(i)].enabled && floating[size_t(i)].checked);
    s.look.floating = 1;

    // One name per setting, wherever it appears.
    auto general = rows(SettingsCategory::General);
    auto lyrics = rows(SettingsCategory::Lyrics);
    floating = rows(SettingsCategory::Floating);
    assert(general[0].toggleAction == lyrics[2].toggleAction && general[0].label == lyrics[2].label);
    assert(general[2].toggleAction == floating[0].toggleAction && general[2].label == floating[0].label);

    // Overlay dimensions sit between their own minus and plus buttons.
    auto size = floating[6];
    assert(size.kind == Kind::DualStepper && size.valueText == L"680" && size.secondaryValueText == L"186");
    assert(size.options[0].rect.top == size.options[1].rect.top && size.options[2].rect.top == size.options[3].rect.top);
    s.look.w = 280;
    s.look.h = 640;
    size = rows(SettingsCategory::Floating)[6];
    assert(!size.options[0].enabled && size.options[1].enabled && size.options[2].enabled && !size.options[3].enabled);

    // Disabled controls say why.
    s.look.bgStyle = 0;
    s.look.lyricGlow = 0;
    auto appearance = rows(SettingsCategory::Appearance);
    assert(!appearance[4].enabled && !appearance[4].description.empty());
    assert(!appearance[6].enabled && !appearance[6].description.empty());
    s.look.fitToWindow = 1;
    auto type = rows(SettingsCategory::Typography);
    assert(!type[1].enabled && type[1].description.find(L"Fit to window") != std::wstring::npos);
    assert(!type[5].enabled && type[5].description.find(L"Fit to window") != std::wstring::npos);
    assert(!rows(SettingsCategory::Animations)[1].description.empty());
    s.lyrics.enabled = false;
    lyrics = rows(SettingsCategory::Lyrics);
    assert(!lyrics[1].enabled && !lyrics[1].description.empty() && !lyrics[4].enabled && !lyrics[4].description.empty());

    // The reset dialog opens on Cancel; destructive emphasis never takes the default.
    SettingsProbe p(everythingEnabled());
    p.zone(Zone::ResetButton);
    p.key(VK_RETURN);
    assert(p.ui.confirmFocus() == 0);
    p.key(VK_RETURN);
    assert(p.sent.empty());
    puts("PASS settings usability: accent, disabled state, names, dimensions, reasons, reset default");
}

std::vector<uint32_t> renderPage(Settings const& settings, SettingsCategory category) {
    Visuals visuals;
    visuals.update(settings.look, nullptr, Time{});
    winrt::com_ptr<IWICBitmap> bitmap;
    assert(SettingsWindow::drawOffscreen(bitmap.put(), 96, category, settings, visuals, 0, false));
    UINT w{}, h{};
    check_hresult(bitmap->GetSize(&w, &h));
    std::vector<uint32_t> pixels(size_t(w) * h);
    check_hresult(bitmap->CopyPixels(nullptr, w * 4, UINT(pixels.size() * 4), reinterpret_cast<BYTE*>(pixels.data())));
    return pixels;
}

// The header shows the official icon (resource 101). The mark this replaced was
// drawn in code and took its color from the accent, so a changed accent catches it.
void officialBranding() {
    auto logo = [](int accent) {
        Settings s;
        s.look.accent = accent;
        s.look.bgStyle = 0;
        auto page = renderPage(s, SettingsCategory::Lyrics);
        std::vector<uint32_t> out;
        for (int y = 26; y < 52; ++y)
            for (int x = 23; x < 49; ++x) out.push_back(page[size_t(y) * SettingsWindow::windowWidth + x]);
        return out;
    };
    auto pixels = logo(-1);
    int cyan = 0, navy = 0;
    for (auto p : pixels) {
        int b = p & 255, g = (p >> 8) & 255, r = (p >> 16) & 255;
        if (g > 140 && b > 190 && r < 140) ++cyan;
        if (r < 40 && g < 60 && b < 85) ++navy;
    }
    assert(cyan > 60 && navy > 120);
    assert(logo(0xd03020) == pixels);
    puts("PASS settings branding: header draws the official icon, independent of accent color");
}

// Every theme tile shows its own theme, whichever theme is selected.
void illustrations() {
    Settings s;
    s.look.bgStyle = 0;
    auto rows = SettingsWindow::layoutCategory(SettingsCategory::Appearance, s, 0, false, 110);
    auto page = renderPage(s, SettingsCategory::Appearance);
    auto at = [&](float x, float y) { return page[size_t(y) * SettingsWindow::windowWidth + size_t(x)]; };
    auto luma = [](uint32_t p) { return int(((p >> 16) & 255) + ((p >> 8) & 255) + (p & 255)); };
    auto corner = [&](int i) { auto r = rows[0].options[size_t(i)].rect; return at(r.left + 12.f, r.top + 12.f); };
    assert(luma(corner(1)) > 650);            // Light is light
    assert(luma(corner(2)) < 12);             // OLED is true black
    assert(luma(corner(0)) > luma(corner(2)) && luma(corner(0)) < 200);
    // Adaptive is one player, like the other three, with the colors of several covers
    // melting into each other across it. It is not three players side by side.
    auto apart = [](uint32_t p, uint32_t q) {
        auto ch = [](uint32_t v, int shift) { return int((v >> shift) & 255); };
        return std::abs(ch(p, 16) - ch(q, 16)) + std::abs(ch(p, 8) - ch(q, 8)) + std::abs(ch(p, 0) - ch(q, 0));
    };
    auto adaptive = rows[0].options[3].rect;
    float y = adaptive.top + 12.f, from = adaptive.left + 8.f, to = adaptive.right - 8.f;
    std::set<uint32_t> shades;
    int widest = 0;
    for (float x = from; x < to; x += 1.f) {
        shades.insert(at(x, y));
        if (x > from) widest = std::max(widest, apart(at(x, y), at(x - 1.f, y)));
    }
    assert(apart(at(from, y), at((from + to) / 2.f, y)) > 20 && apart(at((from + to) / 2.f, y), at(to - 1.f, y)) > 20);
    assert(shades.size() >= 20 && widest <= 8); // a smooth blend: no steps, no gaps between players
    // The same geometry in all four: a title line and a progress line at the same place.
    for (int i = 0; i < 4; ++i) {
        auto tile = rows[0].options[size_t(i)].rect;
        auto ground = at(tile.left + 12.f, tile.top + 12.f);
        assert(apart(at(tile.left + 30.f, tile.top + 32.f), ground) > 150);        // title line
        assert(apart(at(tile.left + 30.f, tile.top + 58.f), ground) > 60);         // progress line
    }
    auto general = SettingsWindow::layoutCategory(SettingsCategory::General, s, 0, false, 110);
    using Art = SettingsRow::Art;
    assert(general[0].art == Art::InPlayer && general[1].art == Art::Immersive && general[2].art == Art::Floating);
    puts("PASS settings illustrations: lyric mode schematics present, theme tiles match their themes");
}

void realWindowFit() {
    // The production fitting path against this machine's actual work area.
    SettingsProbe p(everythingEnabled());
    p.monitorFit();
    RECT bounds{};
    assert(GetWindowRect(p.ui.handle(), &bounds) && !IsWindowVisible(p.ui.handle()));
    MONITORINFO monitor{sizeof(monitor)};
    assert(GetMonitorInfoW(MonitorFromWindow(p.ui.handle(), MONITOR_DEFAULTTONEAREST), &monitor));
    assert(bounds.left >= monitor.rcWork.left && bounds.top >= monitor.rcWork.top);
    assert(bounds.right <= monitor.rcWork.right && bounds.bottom <= monitor.rcWork.bottom);
    puts("PASS settings window: production sizing stays inside the current work area");
}

void releaseAfterClose() {
    SettingsProbe p(everythingEnabled());
    assert(p.holdsDirect2D());
    p.send(WM_CLOSE);
    assert(p.holdsDirect2D()); // still warm, so reopening is instant
    p.send(WM_TIMER, 1);
    assert(!p.holdsDirect2D());
    puts("PASS settings resources: kept warm on close, released by the one-shot timer");
}

} // namespace

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    layoutMatrix();
    everyActionByMouse();
    everyActionByKeyboard();
    scrolling();
    usabilityFixes();
    officialBranding();
    illustrations();
    realWindowFit();
    releaseAfterClose();
    winrt::uninit_apartment();
}
