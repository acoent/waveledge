#include "wave/theme/theme_all.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

namespace {
using namespace wave::theme;

void assert_theme_contrast_invariants(const ResolvedTheme& t) {
    const Color bg = t.surfaces.background;
    const Color surf = t.surfaces.surface;
    const Color overlay_bg = composite_over(t.lyrics.overlay_surface, bg);

    assert(contrast_ratio(t.text.primary, bg) >= 7.0 - 0.05);
    assert(contrast_ratio(t.text.primary, surf) >= 4.5 - 0.05);
    assert(contrast_ratio(t.text.secondary, bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.text.secondary, surf) >= 4.5 - 0.05);
    assert(contrast_ratio(t.text.muted, bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.text.muted, surf) >= 3.5 - 0.05);

    assert(contrast_ratio(t.accents.accent, bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.accents.accent, surf) >= 4.5 - 0.05);
    assert(contrast_ratio(t.accents.on_accent, t.accents.accent) >= 4.5 - 0.05);

    assert(contrast_ratio(t.controls.interactive_fg, t.controls.interactive_bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.controls.hover_fg, t.controls.hover_bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.controls.pressed_fg, t.controls.pressed_bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.controls.active_fg, t.controls.active_bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.controls.disabled_fg, t.controls.disabled_bg) >= 3.0 - 0.05);
    assert(contrast_ratio(t.controls.pending_fg, t.controls.pending_bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.controls.pending_indicator, bg) >= 3.0 - 0.05);
    assert(contrast_ratio(t.controls.pending_indicator, t.controls.interactive_bg) >= 3.0 - 0.05);
    assert(contrast_ratio(t.controls.focus_ring, bg) >= 3.0 - 0.05);
    assert(contrast_ratio(t.controls.focus_ring, t.controls.interactive_bg) >= 3.0 - 0.05);

    assert(contrast_ratio(t.lyrics.active_line, bg) >= 7.0 - 0.05);
    assert(contrast_ratio(t.lyrics.active_word, bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.lyrics.active_word, overlay_bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.lyrics.upcoming_line, bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.lyrics.previous_line, bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.lyrics.overlay_text, overlay_bg) >= 7.0 - 0.05);
    assert(contrast_ratio(t.lyrics.overlay_text_secondary, overlay_bg) >= 4.5 - 0.05);
    assert(contrast_ratio(t.lyrics.progress_fill, t.lyrics.progress_track) >= 3.0 - 0.05);
}

std::vector<std::uint8_t> make_bgra_premul(
    std::uint32_t w,
    std::uint32_t h,
    Color c) {
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(w) * h * 4u);
    const auto premul = [&](std::uint8_t ch) -> std::uint8_t {
        return static_cast<std::uint8_t>((static_cast<std::uint32_t>(ch) * c.a + 127u) / 255u);
    };
    const std::uint8_t pb = premul(c.b);
    const std::uint8_t pg = premul(c.g);
    const std::uint8_t pr = premul(c.r);
    for (std::size_t i = 0; i < buf.size(); i += 4u) {
        buf[i + 0] = pb;
        buf[i + 1] = pg;
        buf[i + 2] = pr;
        buf[i + 3] = c.a;
    }
    return buf;
}

void set_bgra_premul(
    std::vector<std::uint8_t>& buf,
    std::uint32_t w,
    std::uint32_t x,
    std::uint32_t y,
    Color c) {
    const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4u;
    buf[idx + 0] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(c.b) * c.a + 127u) / 255u);
    buf[idx + 1] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(c.g) * c.a + 127u) / 255u);
    buf[idx + 2] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(c.r) * c.a + 127u) / 255u);
    buf[idx + 3] = c.a;
}

void test_color_conversions_and_contrast() {
    // Black & white luminance and contrast.
    const Color black = Color::rgb(0, 0, 0);
    const Color white = Color::rgb(255, 255, 255);
    assert(std::abs(relative_luminance(black) - 0.0) < 1e-6);
    assert(std::abs(relative_luminance(white) - 1.0) < 1e-6);
    assert(std::abs(contrast_ratio(white, black) - 21.0) < 1e-3);
    assert(std::abs(contrast_ratio(black, black) - 1.0) < 1e-6);

    // OKLab round-trip accuracy across representative sRGB colors.
    const Color samples[] = {
        Color::rgb(0, 0, 0),
        Color::rgb(255, 255, 255),
        Color::rgb(128, 128, 128),
        Color::rgb(130, 230, 203),
        Color::rgb(244, 63, 94),
        Color::rgb(59, 130, 246),
        Color::rgb(250, 204, 21)
    };
    for (const Color c : samples) {
        const Color rt = oklab_to_srgb(srgb_to_oklab(c), c.a);
        assert(std::abs(int(rt.r) - int(c.r)) <= 1);
        assert(std::abs(int(rt.g) - int(c.g)) <= 1);
        assert(std::abs(int(rt.b) - int(c.b)) <= 1);
    }

    // Contrast correction for failing pairs while leaving compliant pairs unchanged.
    const Color compliant = Color::from_rgb24(0xF8FAFF);
    const Color dark_bg = Color::from_rgb24(0x151923);
    assert(ensure_contrast(compliant, dark_bg, 7.0) == compliant);

    const Color yellow_on_white = ensure_contrast(Color::rgb(255, 255, 0), white, 4.5);
    assert(contrast_ratio(yellow_on_white, white) >= 4.5 - 0.05);

    const Color dark_on_dark = ensure_contrast(Color::rgb(20, 25, 40), dark_bg, 4.5);
    assert(contrast_ratio(dark_on_dark, dark_bg) >= 4.5 - 0.05);

    // Mid-gray background fallback (ensures best achievable contrast).
    const Color mid = Color::rgb(128, 128, 128);
    const Color on_mid = ensure_contrast(Color::rgb(135, 135, 135), mid, 4.5);
    assert(contrast_ratio(on_mid, mid) >= 4.5 - 0.05);

    // Alpha compositing and NaN/out-of-range opacity clamping.
    const Color semi = Color::rgba(255, 0, 0, 128);
    const Color comp = composite_over(semi, Color::rgb(0, 0, 255));
    assert(comp.r > 120 && comp.b > 120 && comp.a == 255);
    assert(white.with_opacity(std::numeric_limits<float>::quiet_NaN()) == white);
    assert(white.with_opacity(-2.0f).a == 0);
    assert(white.with_opacity(5.0f).a == 255);
}

void test_builtin_themes_validation_and_motion() {
    const auto dark = builtin_dark_theme();
    const auto light = builtin_light_theme();
    const auto oled = builtin_oled_theme();

    assert(dark.is_dark);
    assert(!light.is_dark);
    assert(oled.is_dark && oled.surfaces.background == Color::rgb(0, 0, 0));

    assert_theme_contrast_invariants(dark);
    assert_theme_contrast_invariants(light);
    assert_theme_contrast_invariants(oled);

    // Validation clamps NaN/out-of-range values and empty font family.
    ThemeConfig bad;
    bad.preset = ThemePreset::light;
    bad.font_family = "   ";
    bad.font_scale = std::numeric_limits<float>::quiet_NaN();
    bad.lyrics_font_scale = 99.0f;
    bad.opacity.window_opacity = -1.0f;
    bad.opacity.overlay_opacity = std::numeric_limits<float>::infinity();
    bad.custom_background = Color::rgb(255, 255, 255);
    bad.custom_accent = Color::rgb(255, 255, 0); // Yellow accent on white canvas must be contrast-adjusted!
    bad.motion = MotionSettings{MotionIntensity::expressive, true}; // reduced_motion overrides expressive

    const auto resolved = resolve_theme(bad);
    assert(!resolved.validation_notes.empty());
    assert(resolved.typography.body.font_family == "Segoe UI");
    assert(std::abs(resolved.typography.body.size_dip - 14.0f) < 1e-4f);
    assert(resolved.opacity.window_opacity >= 0.25f);
    assert(resolved.opacity.overlay_opacity <= 1.0f);
    assert(!resolved.motion.animations_enabled);
    assert(!resolved.motion.word_sweep_enabled);
    assert(resolved.motion.transition_ms == 0);
    assert_theme_contrast_invariants(resolved);

    // Motion intensity scaling when reduced_motion is false.
    const auto m_sub = resolve_motion({MotionIntensity::subtle, false});
    const auto m_std = resolve_motion({MotionIntensity::standard, false});
    const auto m_exp = resolve_motion({MotionIntensity::expressive, false});
    assert(m_sub.animations_enabled && m_sub.transition_ms < m_std.transition_ms);
    assert(m_std.transition_ms < m_exp.transition_ms);
}

void test_adaptive_artwork_extraction_and_edge_cases() {
    // 1. Dark artwork (85% near-black + 15% vivid cyan focal band) selects cyan accent, not black.
    {
        constexpr std::uint32_t W = 192, H = 192;
        auto buf = make_bgra_premul(W, H, Color::rgb(12, 15, 22));
        for (std::uint32_t y = 80; y < 112; ++y) {
            for (std::uint32_t x = 20; x < 172; ++x) {
                set_bgra_premul(buf, W, x, y, Color::rgb(34, 211, 238));
            }
        }
        const auto pal = extract_artwork_palette({buf.data(), buf.size(), W, H});
        assert(pal.status == PaletteStatus::low_color || pal.status == PaletteStatus::ok);
        assert(!pal.is_monochrome);
        assert(pal.vibrant.g > 150 && pal.vibrant.b > 180);

        ThemeConfig cfg;
        cfg.preset = ThemePreset::adaptive;
        cfg.adaptive_base = AdaptiveBaseMode::dark;
        assert_theme_contrast_invariants(apply_adaptive_palette(cfg, pal));

        cfg.adaptive_base = AdaptiveBaseMode::light;
        assert_theme_contrast_invariants(apply_adaptive_palette(cfg, pal));

        cfg.adaptive_base = AdaptiveBaseMode::oled;
        const auto oled_ad = apply_adaptive_palette(cfg, pal);
        assert(oled_ad.surfaces.background == Color::rgb(0, 0, 0));
        assert_theme_contrast_invariants(oled_ad);
    }

    // 2. Bright artwork (90% off-white + 10% coral).
    {
        constexpr std::uint32_t W = 128, H = 128;
        auto buf = make_bgra_premul(W, H, Color::rgb(250, 248, 242));
        for (std::uint32_t y = 40; y < 80; ++y) {
            for (std::uint32_t x = 40; x < 80; ++x) {
                set_bgra_premul(buf, W, x, y, Color::rgb(244, 63, 94));
            }
        }
        const auto pal = extract_artwork_palette({buf.data(), buf.size(), W, H});
        assert(pal.has_usable_colors());
        assert(pal.vibrant.r > 200);
        assert(relative_luminance(pal.dark_surface) < 0.05);
        assert(relative_luminance(pal.light_surface) > 0.80);

        ThemeConfig cfg{ThemePreset::adaptive, AdaptiveBaseMode::dark};
        assert_theme_contrast_invariants(apply_adaptive_palette(cfg, pal));
        cfg.adaptive_base = AdaptiveBaseMode::light;
        assert_theme_contrast_invariants(apply_adaptive_palette(cfg, pal));
    }

    // 3. Monochrome artwork stays achromatic without inventing neon saturation.
    {
        constexpr std::uint32_t W = 96, H = 96;
        std::vector<std::uint8_t> buf(W * H * 4u);
        for (std::uint32_t y = 0; y < H; ++y) {
            const auto gray = static_cast<std::uint8_t>((y * 220u) / H + 20u);
            for (std::uint32_t x = 0; x < W; ++x) {
                set_bgra_premul(buf, W, x, y, Color::rgb(gray, gray, gray));
            }
        }
        const auto pal = extract_artwork_palette({buf.data(), buf.size(), W, H});
        assert(pal.status == PaletteStatus::monochrome);
        assert(pal.is_monochrome);
        ThemeConfig cfg{ThemePreset::adaptive, AdaptiveBaseMode::dark};
        const auto themed = apply_adaptive_palette(cfg, pal);
        assert(themed.using_adaptive_palette);
        assert_theme_contrast_invariants(themed);
    }

    // 4. Extreme hyper-saturated neon artwork still yields bounded background chroma & full contrast.
    {
        constexpr std::uint32_t W = 128, H = 128;
        auto buf = make_bgra_premul(W, H, Color::rgb(255, 0, 255));
        for (std::uint32_t y = 0; y < H; y += 2) {
            for (std::uint32_t x = 0; x < W; x += 2) {
                set_bgra_premul(buf, W, x, y, Color::rgb(0, 255, 102));
            }
        }
        const auto pal = extract_artwork_palette({buf.data(), buf.size(), W, H});
        assert(pal.has_usable_colors());
        const Oklch dark_lch = oklab_to_oklch(srgb_to_oklab(pal.dark_surface));
        assert(dark_lch.C <= 0.045f);

        ThemeConfig cfg{ThemePreset::adaptive, AdaptiveBaseMode::dark};
        assert_theme_contrast_invariants(apply_adaptive_palette(cfg, pal));
    }

    // 5. Transparent pixels, fully transparent image, and premultiplied un-premultiplication.
    {
        auto empty_alpha = make_bgra_premul(64, 64, Color::rgba(0, 0, 0, 0));
        const auto tp = extract_artwork_palette({empty_alpha.data(), empty_alpha.size(), 64, 64});
        assert(tp.status == PaletteStatus::transparent_artwork);
        assert(!tp.has_usable_colors());

        ThemeConfig cfg{ThemePreset::adaptive, AdaptiveBaseMode::dark};
        const auto fb = apply_adaptive_palette(cfg, tp);
        assert(!fb.using_adaptive_palette);
        assert_theme_contrast_invariants(fb);

        // Mostly transparent image with semi-transparent premultiplied pure red (r=255,a=128 -> premul 128,0,0).
        auto partial = make_bgra_premul(64, 64, Color::rgba(0, 0, 0, 0));
        for (std::uint32_t y = 16; y < 48; ++y) {
            for (std::uint32_t x = 16; x < 48; ++x) {
                set_bgra_premul(partial, 64, x, y, Color::rgba(255, 0, 0, 128));
            }
        }
        const auto pp = extract_artwork_palette({partial.data(), partial.size(), 64, 64});
        assert(pp.has_usable_colors());
        assert(pp.dominant.r > 230 && pp.dominant.g < 25 && pp.dominant.b < 25);
    }

    // 6. Visually noisy artwork & pixel format consistency.
    {
        constexpr std::uint32_t W = 192, H = 192;
        std::mt19937 rng(2026);
        std::uniform_int_distribution<int> jitter(-18, 18);
        std::vector<std::uint8_t> bgra(W * H * 4u);
        std::vector<std::uint8_t> rgba(W * H * 4u);

        for (std::uint32_t y = 0; y < H; ++y) {
            for (std::uint32_t x = 0; x < W; ++x) {
                int br = 42, bg = 48, bb = 95;
                if (x > 30 && x < 90 && y > 30 && y < 90) {
                    br = 235; bg = 130; bb = 55;
                } else if (x >= 100 && x < 165 && y >= 100 && y < 165) {
                    br = 45; bg = 195; bb = 145;
                }
                const auto r = static_cast<std::uint8_t>(std::clamp(br + jitter(rng), 0, 255));
                const auto g = static_cast<std::uint8_t>(std::clamp(bg + jitter(rng), 0, 255));
                const auto b = static_cast<std::uint8_t>(std::clamp(bb + jitter(rng), 0, 255));
                const std::size_t idx = (static_cast<std::size_t>(y) * W + x) * 4u;
                bgra[idx + 0] = b; bgra[idx + 1] = g; bgra[idx + 2] = r; bgra[idx + 3] = 255;
                rgba[idx + 0] = r; rgba[idx + 1] = g; rgba[idx + 2] = b; rgba[idx + 3] = 255;
            }
        }
        const auto p_bgra = extract_artwork_palette(
            {bgra.data(), bgra.size(), W, H, 0, PixelFormat::bgra8_premul});
        const auto p_rgba = extract_artwork_palette(
            {rgba.data(), rgba.size(), W, H, 0, PixelFormat::rgba8_premul});
        assert(p_bgra.status == PaletteStatus::ok);
        assert(p_bgra.swatches.size() <= 4u); // Noise coalesced cleanly into perceptual clusters.
        assert(p_bgra.dominant == p_rgba.dominant);
        assert(p_bgra.vibrant == p_rgba.vibrant);
    }

    // 7. Missing and invalid artwork buffers.
    {
        const auto missing = extract_artwork_palette(ArtworkView{});
        assert(missing.status == PaletteStatus::missing_artwork);

        std::uint8_t tiny[8]{};
        const auto bad_stride = extract_artwork_palette(ArtworkView{tiny, sizeof(tiny), 2, 1, 4});
        assert(bad_stride.status == PaletteStatus::invalid_input);

        const auto truncated = extract_artwork_palette(ArtworkView{tiny, sizeof(tiny), 4, 4, 16});
        assert(truncated.status == PaletteStatus::invalid_input);

        const auto huge_dim = extract_artwork_palette(ArtworkView{tiny, sizeof(tiny), 10000, 10000, 40000});
        assert(huge_dim.status == PaletteStatus::invalid_input);
    }
}

void test_theme_controller_on_demand_and_disabled_adaptive() {
    auto art1 = make_bgra_premul(192, 192, Color::rgb(28, 120, 210));
    auto art2 = make_bgra_premul(192, 192, Color::rgb(215, 70, 95));
    ArtworkView v1{art1.data(), art1.size(), 192, 192};
    ArtworkView v2{art2.data(), art2.size(), 192, 192};

    // 1. Adaptive disabled -> zero extractions across artwork updates.
    ThemeConfig cfg;
    cfg.preset = ThemePreset::adaptive;
    cfg.adaptive_enabled = false;
    ThemeConfig custom;
    custom.custom_typography=TypographyScale{};
    custom.lyrics_font_scale=1.5f;
    ThemeController typography(custom);
    assert(typography.current().typography.lyric_overlay.size_dip==33.f);
    typography.set_config(typography.config());
    assert(typography.current().typography.lyric_overlay.size_dip==33.f);
    ThemeController ctrl(cfg);

    assert(!ctrl.update_artwork(1, v1));
    assert(ctrl.extraction_count() == 0);
    assert(!ctrl.current().using_adaptive_palette);

    // 2. Enable adaptive with current artwork -> extracts once.
    cfg.adaptive_enabled = true;
    ctrl.set_config(cfg, 1, &v1);
    assert(ctrl.extraction_count() == 1);
    assert(ctrl.current().using_adaptive_palette);
    const Color accent1 = ctrl.current().accents.accent;

    // 3. Repeated render-frame artwork notifications for same ID do zero work.
    for (int i = 0; i < 100; ++i) {
        assert(!ctrl.update_artwork(1, v1));
    }
    assert(ctrl.extraction_count() == 1);

    // 4. Changing opacity/typography config reuses cached palette without re-extracting.
    cfg.opacity.overlay_opacity = 0.75f;
    cfg.lyrics_font_scale = 1.25f;
    ctrl.set_config(cfg, 1, &v1);
    assert(ctrl.extraction_count() == 1);
    assert(std::abs(ctrl.current().opacity.overlay_opacity - 0.75f) < 1e-4f);

    // 5. New artwork ID triggers new extraction & updates palette.
    assert(ctrl.update_artwork(2, v2));
    assert(ctrl.extraction_count() == 2);
    assert(ctrl.current().accents.accent != accent1);

    // 6. Clearing artwork falls back cleanly.
    assert(ctrl.clear_artwork());
    assert(!ctrl.current().using_adaptive_palette);
    assert_theme_contrast_invariants(ctrl.current());
}

} // namespace

int main() {
    test_color_conversions_and_contrast();
    test_builtin_themes_validation_and_motion();
    test_adaptive_artwork_extraction_and_edge_cases();
    test_theme_controller_on_demand_and_disabled_adaptive();
    std::puts("PASS all native/theme unit tests");
    return 0;
}
