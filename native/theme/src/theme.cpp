#include "wave/theme/theme.h"

#include <algorithm>
#include <cmath>

namespace wave::theme {
namespace {

float clamp_finite(float value, float fallback, float lo, float hi, const char* label,
                   std::vector<std::string>* notes) {
    if (!std::isfinite(value)) {
        if (notes) {
            notes->push_back(std::string("Non-finite ") + label + " reset to default");
        }
        return fallback;
    }
    const float clamped = std::clamp(value, lo, hi);
    if (clamped != value && notes) {
        notes->push_back(std::string("Clamped ") + label + " into valid range");
    }
    return clamped;
}

std::string sanitize_font_family(std::string_view family, std::vector<std::string>* notes) {
    while (!family.empty() && (family.front() == ' ' || family.front() == '\t')) {
        family.remove_prefix(1);
    }
    while (!family.empty() && (family.back() == ' ' || family.back() == '\t')) {
        family.remove_suffix(1);
    }
    if (family.empty() || family.size() > 128) {
        if (notes) {
            notes->emplace_back("Invalid or empty font_family reset to Segoe UI");
        }
        return "Segoe UI";
    }
    return std::string{family};
}

void scale_style(TypographyStyle& style, float scale, const std::string& fallback_family,
                 std::vector<std::string>* notes) {
    style.font_family = style.font_family.empty()
                            ? fallback_family
                            : sanitize_font_family(style.font_family, notes);
    style.size_dip = clamp_finite(style.size_dip, 14.0f, 8.0f, 96.0f, "font size", notes);
    style.size_dip = std::clamp(style.size_dip * scale, 8.0f, 120.0f);
    style.line_height = clamp_finite(style.line_height, 1.25f, 0.9f, 2.5f, "line_height", notes);
    style.letter_spacing_em = clamp_finite(
        style.letter_spacing_em, 0.0f, -0.05f, 0.35f, "letter_spacing_em", notes);
}

Color derive_pending_indicator(bool is_dark, Color bg, Color interactive_bg) noexcept {
    Color base = is_dark ? Color::from_rgb24(0xFFCC79) : Color::from_rgb24(0xB45309);
    base = ensure_contrast(base, bg, 3.5);
    base = ensure_contrast(base, interactive_bg, 3.0);
    return base;
}

} // namespace

ResolvedTheme builtin_dark_theme() {
    ResolvedTheme t;
    t.effective_preset = ThemePreset::dark;
    t.is_dark = true;
    t.surfaces = SurfaceColors{
        Color::from_rgb24(0x151923), // background (matches native Waveledge canvas)
        Color::from_rgb24(0x262E40), // surface
        Color::from_rgb24(0x2E384E), // surface_elevated
        Color::from_rgb24(0x10141D), // surface_sunken
        Color::from_rgb24(0x0D1119, 224), // overlay_backdrop
        Color::from_rgb24(0x343D50), // border
        Color::from_rgb24(0x4C5872)  // border_strong
    };
    t.text = TextColors{
        Color::from_rgb24(0xF8FAFF), // primary
        Color::from_rgb24(0xCDD5E3), // secondary
        Color::from_rgb24(0xA6B1C4)  // muted
    };
    t.accents = AccentColors{
        Color::from_rgb24(0x82E6CB), // accent
        Color::from_rgb24(0x82E6CB, 38),
        Color::from_rgb24(0x0F151A)
    };
    t.controls = ControlColors{
        Color::from_rgb24(0x283344), // interactive_bg
        Color::from_rgb24(0xF8FAFF), // interactive_fg
        Color::from_rgb24(0x3A4760), // interactive_border
        Color::from_rgb24(0x334157), // hover_bg
        Color::from_rgb24(0xFFFFFF), // hover_fg
        Color::from_rgb24(0x1F2836), // pressed_bg
        Color::from_rgb24(0xE8EEF8), // pressed_fg
        Color::from_rgb24(0x234446), // active_bg
        Color::from_rgb24(0x82E6CB), // active_fg
        Color::from_rgb24(0x1C222E), // disabled_bg
        Color::from_rgb24(0x8893A6), // disabled_fg
        Color::from_rgb24(0x273041), // disabled_border
        Color::from_rgb24(0x382F22), // pending_bg
        Color::from_rgb24(0xFFD58E), // pending_fg
        Color::from_rgb24(0xFFCC79), // pending_indicator
        Color::from_rgb24(0x82E6CB)  // focus_ring
    };
    t.lyrics = LyricsThemeColors{
        Color::from_rgb24(0xF8FAFF), // active_line
        Color::from_rgb24(0x82E6CB), // active_word
        Color::from_rgb24(0xC2CBDB), // upcoming_line
        Color::from_rgb24(0x9EA9BD), // previous_line
        Color::from_rgb24(0x82E6CB), // instrumental_hint
        Color::from_rgb24(0x141924, 224), // overlay_surface
        Color::from_rgb24(0xF8FAFF), // overlay_text
        Color::from_rgb24(0xC5CEDE), // overlay_text_secondary
        Color::from_rgb24(0x82E6CB), // progress_fill
        Color::from_rgb24(0x343D50)  // progress_track
    };
    finalize_theme_contrast(t);
    return t;
}

ResolvedTheme builtin_light_theme() {
    ResolvedTheme t;
    t.effective_preset = ThemePreset::light;
    t.is_dark = false;
    t.surfaces = SurfaceColors{
        Color::from_rgb24(0xF4F6FA), // background
        Color::from_rgb24(0xFFFFFF), // surface
        Color::from_rgb24(0xE9EEF6), // surface_elevated
        Color::from_rgb24(0xDFE6F1), // surface_sunken
        Color::from_rgb24(0xF4F6FA, 235), // overlay_backdrop
        Color::from_rgb24(0xCBD4E2), // border
        Color::from_rgb24(0x94A3B8)  // border_strong
    };
    t.text = TextColors{
        Color::from_rgb24(0x111827), // primary
        Color::from_rgb24(0x334155), // secondary
        Color::from_rgb24(0x4E5B6E)  // muted
    };
    t.accents = AccentColors{
        Color::from_rgb24(0x0D7C66), // crisp deep teal with strong light-mode contrast
        Color::from_rgb24(0x0D7C66, 28),
        Color::from_rgb24(0xFFFFFF)
    };
    t.controls = ControlColors{
        Color::from_rgb24(0xE5EBF4), // interactive_bg
        Color::from_rgb24(0x111827), // interactive_fg
        Color::from_rgb24(0xC6D1E0), // interactive_border
        Color::from_rgb24(0xD8E1EE), // hover_bg
        Color::from_rgb24(0x0B1220), // hover_fg
        Color::from_rgb24(0xC8D4E5), // pressed_bg
        Color::from_rgb24(0x0B1220), // pressed_fg
        Color::from_rgb24(0xD4F2E9), // active_bg
        Color::from_rgb24(0x0A5E4D), // active_fg
        Color::from_rgb24(0xECEFF5), // disabled_bg
        Color::from_rgb24(0x647185), // disabled_fg
        Color::from_rgb24(0xD7DFEA), // disabled_border
        Color::from_rgb24(0xFEF3C7), // pending_bg
        Color::from_rgb24(0x78350F), // pending_fg
        Color::from_rgb24(0xB45309), // pending_indicator
        Color::from_rgb24(0x0D7C66)  // focus_ring
    };
    t.lyrics = LyricsThemeColors{
        Color::from_rgb24(0x111827),
        Color::from_rgb24(0x0A6856),
        Color::from_rgb24(0x374151),
        Color::from_rgb24(0x4E5B6E),
        Color::from_rgb24(0x0D7C66),
        Color::from_rgb24(0xFFFFFF, 232),
        Color::from_rgb24(0x111827),
        Color::from_rgb24(0x3E4C5E),
        Color::from_rgb24(0x0D7C66),
        Color::from_rgb24(0xCBD4E2)
    };
    finalize_theme_contrast(t);
    return t;
}

ResolvedTheme builtin_oled_theme() {
    ResolvedTheme t;
    t.effective_preset = ThemePreset::oled;
    t.is_dark = true;
    t.surfaces = SurfaceColors{
        Color::from_rgb24(0x000000), // pure black OLED canvas
        Color::from_rgb24(0x0E1117), // surface
        Color::from_rgb24(0x181D27), // surface_elevated
        Color::from_rgb24(0x07090D), // surface_sunken
        Color::from_rgb24(0x000000, 232), // overlay_backdrop
        Color::from_rgb24(0x272E3D), // border
        Color::from_rgb24(0x465169)  // border_strong
    };
    t.text = TextColors{
        Color::from_rgb24(0xFFFFFF),
        Color::from_rgb24(0xC8D0DF),
        Color::from_rgb24(0x9BA6BA)
    };
    t.accents = AccentColors{
        Color::from_rgb24(0x6EE7C8),
        Color::from_rgb24(0x6EE7C8, 36),
        Color::from_rgb24(0x000000)
    };
    t.controls = ControlColors{
        Color::from_rgb24(0x12161F),
        Color::from_rgb24(0xFFFFFF),
        Color::from_rgb24(0x2A3244),
        Color::from_rgb24(0x1D2432),
        Color::from_rgb24(0xFFFFFF),
        Color::from_rgb24(0x0D1118),
        Color::from_rgb24(0xE8EEF8),
        Color::from_rgb24(0x133832),
        Color::from_rgb24(0x6EE7C8),
        Color::from_rgb24(0x0B0E14),
        Color::from_rgb24(0x7C879B),
        Color::from_rgb24(0x1E2533),
        Color::from_rgb24(0x2B2112),
        Color::from_rgb24(0xFFD58E),
        Color::from_rgb24(0xFFCC79),
        Color::from_rgb24(0x6EE7C8)
    };
    t.lyrics = LyricsThemeColors{
        Color::from_rgb24(0xFFFFFF),
        Color::from_rgb24(0x6EE7C8),
        Color::from_rgb24(0xB8C2D4),
        Color::from_rgb24(0x94A0B5),
        Color::from_rgb24(0x6EE7C8),
        Color::from_rgb24(0x05070B, 232),
        Color::from_rgb24(0xFFFFFF),
        Color::from_rgb24(0xBAC4D6),
        Color::from_rgb24(0x6EE7C8),
        Color::from_rgb24(0x272E3D)
    };
    finalize_theme_contrast(t);
    return t;
}

ThemeConfig validate_theme_config(
    const ThemeConfig& config,
    std::vector<std::string>* notes) {
    ThemeConfig out = config;
    out.font_family = sanitize_font_family(config.font_family, notes);
    out.font_scale = clamp_finite(config.font_scale, 1.0f, 0.75f, 2.0f, "font_scale", notes);
    out.lyrics_font_scale = clamp_finite(
        config.lyrics_font_scale, 1.0f, 0.75f, 2.5f, "lyrics_font_scale", notes);

    out.opacity.window_opacity = clamp_finite(
        config.opacity.window_opacity, 1.0f, 0.25f, 1.0f, "window_opacity", notes);
    out.opacity.surface_opacity = clamp_finite(
        config.opacity.surface_opacity, 1.0f, 0.20f, 1.0f, "surface_opacity", notes);
    out.opacity.overlay_opacity = clamp_finite(
        config.opacity.overlay_opacity, 0.88f, 0.25f, 1.0f, "overlay_opacity", notes);
    out.opacity.inactive_lyric_opacity = clamp_finite(
        config.opacity.inactive_lyric_opacity, 0.72f, 0.25f, 1.0f, "inactive_lyric_opacity", notes);
    out.opacity.backdrop_blur_strength = clamp_finite(
        config.opacity.backdrop_blur_strength, 0.50f, 0.0f, 1.0f, "backdrop_blur_strength", notes);

    if (out.custom_typography) {
        scale_style(out.custom_typography->headline, 1.f, out.font_family, notes);
        scale_style(out.custom_typography->body, 1.f, out.font_family, notes);
        scale_style(out.custom_typography->caption, 1.f, out.font_family, notes);
        scale_style(out.custom_typography->lyric_active, 1.f, out.font_family, notes);
        scale_style(out.custom_typography->lyric_context, 1.f, out.font_family, notes);
        scale_style(out.custom_typography->lyric_overlay, 1.f, out.font_family, notes);
    }

    return out;
}

ResolvedMotion resolve_motion(const MotionSettings& motion) noexcept {
    ResolvedMotion out;
    if (motion.reduced_motion || motion.intensity == MotionIntensity::off) {
        out.animations_enabled = false;
        out.word_sweep_enabled = false;
        out.duration_scale = 0.0f;
        out.transition_ms = 0;
        out.lyric_scroll_ms = 0;
        out.palette_crossfade_ms = 0;
        return out;
    }

    switch (motion.intensity) {
    case MotionIntensity::subtle:
        out.duration_scale = 0.6f;
        out.transition_ms = 110;
        out.lyric_scroll_ms = 160;
        out.palette_crossfade_ms = 200;
        break;
    case MotionIntensity::standard:
        out.duration_scale = 1.0f;
        out.transition_ms = 180;
        out.lyric_scroll_ms = 260;
        out.palette_crossfade_ms = 320;
        break;
    case MotionIntensity::expressive:
        out.duration_scale = 1.25f;
        out.transition_ms = 225;
        out.lyric_scroll_ms = 325;
        out.palette_crossfade_ms = 400;
        break;
    case MotionIntensity::off:
        break;
    }
    return out;
}

void finalize_theme_contrast(ResolvedTheme& theme) {
    // Keep background opaque as the canonical contrast reference.
    theme.surfaces.background = theme.surfaces.background.with_alpha(255);
    theme.surfaces.surface = theme.surfaces.surface.with_alpha(255);
    theme.surfaces.surface_elevated = theme.surfaces.surface_elevated.with_alpha(255);
    theme.surfaces.surface_sunken = theme.surfaces.surface_sunken.with_alpha(255);

    const Color bg = theme.surfaces.background;
    const Color surf = theme.surfaces.surface;
    theme.is_dark = relative_luminance(bg) < 0.179;

    // Text hierarchy against both canvas and card surface.
    theme.text.primary = ensure_contrast(theme.text.primary, bg, 7.0);
    theme.text.primary = ensure_contrast(theme.text.primary, surf, 4.5);

    theme.text.secondary = ensure_contrast(theme.text.secondary, bg, 4.5);
    theme.text.secondary = ensure_contrast(theme.text.secondary, surf, 4.5);

    theme.text.muted = ensure_contrast(theme.text.muted, bg, 4.5);
    theme.text.muted = ensure_contrast(theme.text.muted, surf, 3.5);

    // Accent readability (used for labels, icons, progress fill, active words, focus rings)
    // plus guaranteed foreground on accent-filled pills.
    theme.accents.accent = ensure_contrast(theme.accents.accent, bg, 4.5);
    theme.accents.accent = ensure_contrast(theme.accents.accent, surf, 4.5);
    theme.accents.accent_subtle = theme.accents.accent.with_alpha(theme.is_dark ? 38 : 30);
    theme.accents.on_accent = pick_readable_foreground(
        theme.accents.accent,
        Color::from_rgb24(0x0B0E14),
        Color::from_rgb24(0xFFFFFF));

    // Control states.
    theme.controls.interactive_fg = ensure_contrast(
        theme.controls.interactive_fg, theme.controls.interactive_bg, 4.5);
    theme.controls.hover_fg = ensure_contrast(
        theme.controls.hover_fg, theme.controls.hover_bg, 4.5);
    theme.controls.pressed_fg = ensure_contrast(
        theme.controls.pressed_fg, theme.controls.pressed_bg, 4.5);
    theme.controls.active_fg = ensure_contrast(
        theme.controls.active_fg, theme.controls.active_bg, 4.5);
    theme.controls.disabled_fg = ensure_contrast(
        theme.controls.disabled_fg, theme.controls.disabled_bg, 3.0);
    theme.controls.pending_fg = ensure_contrast(
        theme.controls.pending_fg, theme.controls.pending_bg, 4.5);
    theme.controls.pending_indicator = derive_pending_indicator(
        theme.is_dark, bg, theme.controls.interactive_bg);
    theme.controls.focus_ring = ensure_contrast(theme.accents.accent, bg, 3.0);
    theme.controls.focus_ring = ensure_contrast(
        theme.controls.focus_ring, theme.controls.interactive_bg, 3.0);

    // Lyrics hierarchy & overlay readability.
    const Color overlay_bg = composite_over(theme.lyrics.overlay_surface, bg);
    theme.lyrics.active_line = ensure_contrast(theme.lyrics.active_line, bg, 7.0);
    theme.lyrics.active_word = ensure_contrast(theme.accents.accent, bg, 4.5);
    theme.lyrics.active_word = ensure_contrast(theme.lyrics.active_word, overlay_bg, 4.5);
    theme.lyrics.upcoming_line = ensure_contrast(theme.lyrics.upcoming_line, bg, 4.5);
    theme.lyrics.previous_line = ensure_contrast(theme.lyrics.previous_line, bg, 4.5);
    theme.lyrics.instrumental_hint = ensure_contrast(theme.accents.accent, bg, 4.5);
    theme.lyrics.overlay_text = ensure_contrast(theme.lyrics.overlay_text, overlay_bg, 7.0);
    theme.lyrics.overlay_text_secondary = ensure_contrast(
        theme.lyrics.overlay_text_secondary, overlay_bg, 4.5);
    theme.lyrics.progress_fill = ensure_contrast(theme.accents.accent, theme.lyrics.progress_track, 3.0);
}

ResolvedTheme resolve_theme(const ThemeConfig& raw_config) {
    std::vector<std::string> notes;
    const ThemeConfig cfg = validate_theme_config(raw_config, &notes);

    ThemePreset base_preset = cfg.preset;
    if (base_preset == ThemePreset::adaptive) {
        switch (cfg.adaptive_base) {
        case AdaptiveBaseMode::dark: base_preset = ThemePreset::dark; break;
        case AdaptiveBaseMode::light: base_preset = ThemePreset::light; break;
        case AdaptiveBaseMode::oled: base_preset = ThemePreset::oled; break;
        }
        if (!cfg.adaptive_enabled) {
            notes.emplace_back("Adaptive theming disabled; resolved fallback base theme");
        }
    }

    ResolvedTheme theme;
    switch (base_preset) {
    case ThemePreset::light: theme = builtin_light_theme(); break;
    case ThemePreset::oled: theme = builtin_oled_theme(); break;
    case ThemePreset::dark:
    case ThemePreset::adaptive:
        theme = builtin_dark_theme();
        break;
    }

    theme.effective_preset =
        (cfg.preset == ThemePreset::adaptive && cfg.adaptive_enabled)
            ? ThemePreset::adaptive
            : base_preset;
    theme.using_adaptive_palette = false;

    // Apply custom background / surface / accent overrides before contrast enforcement.
    if (cfg.custom_background) {
        const Color cbg = cfg.custom_background->with_alpha(255);
        theme.surfaces.background = cbg;
        theme.is_dark = relative_luminance(cbg) < 0.179;
        if (!cfg.custom_surface) {
            theme.surfaces.surface = blend_linear(
                cbg, theme.is_dark ? Color::rgb(255, 255, 255) : Color::rgb(0, 0, 0),
                theme.is_dark ? 0.07f : 0.04f);
            theme.surfaces.surface_elevated = blend_linear(
                cbg, theme.is_dark ? Color::rgb(255, 255, 255) : Color::rgb(0, 0, 0),
                theme.is_dark ? 0.12f : 0.08f);
            theme.surfaces.surface_sunken = blend_linear(
                cbg, theme.is_dark ? Color::rgb(0, 0, 0) : Color::rgb(20, 24, 34), 0.25f);
            theme.surfaces.border = blend_linear(
                cbg, theme.is_dark ? Color::rgb(255, 255, 255) : Color::rgb(0, 0, 0), 0.14f);
            theme.surfaces.border_strong = blend_linear(
                cbg, theme.is_dark ? Color::rgb(255, 255, 255) : Color::rgb(0, 0, 0), 0.26f);
            theme.controls.interactive_bg = theme.surfaces.surface;
            theme.controls.hover_bg = theme.surfaces.surface_elevated;
            theme.controls.pressed_bg = theme.surfaces.surface_sunken;
            theme.controls.disabled_bg = blend_linear(theme.surfaces.surface, cbg, 0.55f);
            theme.controls.interactive_fg = pick_readable_foreground(theme.controls.interactive_bg);
            theme.controls.hover_fg = theme.controls.interactive_fg;
            theme.controls.pressed_fg = theme.controls.interactive_fg;
            theme.controls.disabled_fg = blend_linear(
                theme.controls.interactive_fg, theme.controls.disabled_bg, 0.45f);
            theme.lyrics.progress_track = theme.surfaces.border;
        }
        theme.text.primary = pick_readable_foreground(cbg);
        theme.text.secondary = blend_linear(theme.text.primary, cbg, 0.22f);
        theme.text.muted = blend_linear(theme.text.primary, cbg, 0.38f);
        theme.lyrics.active_line = theme.text.primary;
        theme.lyrics.upcoming_line = theme.text.secondary;
        theme.lyrics.previous_line = theme.text.muted;
        theme.lyrics.overlay_surface = cbg.with_opacity(cfg.opacity.overlay_opacity);
        theme.lyrics.overlay_text = theme.text.primary;
        theme.lyrics.overlay_text_secondary = theme.text.secondary;
    }

    if (cfg.custom_surface) {
        const Color cs = cfg.custom_surface->with_alpha(255);
        theme.surfaces.surface = cs;
        theme.surfaces.surface_elevated = blend_linear(
            cs, theme.is_dark ? Color::rgb(255, 255, 255) : Color::rgb(0, 0, 0), 0.06f);
        theme.controls.interactive_bg = cs;
        theme.controls.hover_bg = theme.surfaces.surface_elevated;
        theme.controls.pressed_bg = blend_linear(
            cs, theme.surfaces.background, 0.35f);
        theme.controls.disabled_bg = blend_linear(
            cs, theme.surfaces.background, 0.55f);
        theme.controls.interactive_fg = pick_readable_foreground(cs);
        theme.controls.hover_fg = theme.controls.interactive_fg;
        theme.controls.pressed_fg = theme.controls.interactive_fg;
        theme.controls.disabled_fg = blend_linear(
            theme.controls.interactive_fg, theme.controls.disabled_bg, 0.45f);
    }

    if (cfg.custom_accent) {
        const Color orig_accent = *cfg.custom_accent;
        theme.accents.accent = orig_accent;
        theme.controls.active_bg = blend_linear(
            theme.surfaces.surface, orig_accent.with_alpha(255), theme.is_dark ? 0.20f : 0.16f);
        theme.controls.active_fg = orig_accent.with_alpha(255);
    }

    // Apply typography & scale preferences.
    if (cfg.custom_typography) {
        theme.typography = *cfg.custom_typography;
        auto& t=theme.typography;
        for (auto* s : {&t.headline,&t.body,&t.caption})
            scale_style(*s,cfg.font_scale,cfg.font_family,nullptr);
        for (auto* s : {&t.lyric_active,&t.lyric_context,&t.lyric_overlay})
            scale_style(*s,cfg.lyrics_font_scale,cfg.font_family,nullptr);
    } else {
        theme.typography = TypographyScale{};
        auto apply_ui = [&](TypographyStyle& s) {
            s.font_family = cfg.font_family;
            s.size_dip = std::clamp(s.size_dip * cfg.font_scale, 8.0f, 120.0f);
        };
        auto apply_lyric = [&](TypographyStyle& s) {
            s.font_family = cfg.font_family;
            s.size_dip = std::clamp(s.size_dip * cfg.lyrics_font_scale, 8.0f, 120.0f);
        };
        apply_ui(theme.typography.headline);
        apply_ui(theme.typography.body);
        apply_ui(theme.typography.caption);
        apply_lyric(theme.typography.lyric_active);
        apply_lyric(theme.typography.lyric_context);
        apply_lyric(theme.typography.lyric_overlay);
    }

    theme.opacity = cfg.opacity;
    theme.surfaces.overlay_backdrop = theme.surfaces.background.with_opacity(cfg.opacity.overlay_opacity);
    theme.lyrics.overlay_surface = theme.surfaces.surface.with_opacity(cfg.opacity.overlay_opacity);
    theme.motion = resolve_motion(cfg.motion);

    finalize_theme_contrast(theme);
    theme.validation_notes = std::move(notes);
    return theme;
}

} // namespace wave::theme
