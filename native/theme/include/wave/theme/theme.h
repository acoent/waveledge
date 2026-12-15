#pragma once

#include "wave/theme/color.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace wave::theme {

enum class ThemePreset {
    dark,
    light,
    oled,
    adaptive
};

enum class AdaptiveBaseMode {
    dark,
    light,
    oled
};

enum class FontWeight : std::uint16_t {
    thin = 100,
    light = 300,
    regular = 400,
    medium = 500,
    semibold = 600,
    bold = 700,
    heavy = 800
};

enum class FontStyle {
    normal,
    italic
};

struct TypographyStyle {
    std::string font_family{"Segoe UI"};
    float size_dip{14.0f};
    FontWeight weight{FontWeight::regular};
    FontStyle style{FontStyle::normal};
    float line_height{1.25f};
    float letter_spacing_em{0.0f};
};

struct TypographyScale {
    TypographyStyle headline{"Segoe UI", 19.0f, FontWeight::semibold, FontStyle::normal, 1.25f, 0.0f};
    TypographyStyle body{"Segoe UI", 14.0f, FontWeight::regular, FontStyle::normal, 1.30f, 0.0f};
    TypographyStyle caption{"Segoe UI", 12.0f, FontWeight::semibold, FontStyle::normal, 1.20f, 0.01f};
    TypographyStyle lyric_active{"Segoe UI", 20.0f, FontWeight::semibold, FontStyle::normal, 1.35f, 0.0f};
    TypographyStyle lyric_context{"Segoe UI", 14.0f, FontWeight::regular, FontStyle::normal, 1.35f, 0.0f};
    TypographyStyle lyric_overlay{"Segoe UI", 22.0f, FontWeight::bold, FontStyle::normal, 1.30f, 0.0f};
};

struct OpacitySettings {
    float window_opacity{1.0f};
    float surface_opacity{1.0f};
    float overlay_opacity{0.88f};
    float inactive_lyric_opacity{0.72f};
    float backdrop_blur_strength{0.50f};
};

enum class MotionIntensity {
    off,
    subtle,
    standard,
    expressive
};

struct MotionSettings {
    MotionIntensity intensity{MotionIntensity::standard};
    bool reduced_motion{false};
};

struct ResolvedMotion {
    bool animations_enabled{true};
    bool word_sweep_enabled{true};
    float duration_scale{1.0f};
    std::uint32_t transition_ms{180};
    std::uint32_t lyric_scroll_ms{260};
    std::uint32_t palette_crossfade_ms{320};
};

struct SurfaceColors {
    Color background;
    Color surface;
    Color surface_elevated;
    Color surface_sunken;
    Color overlay_backdrop;
    Color border;
    Color border_strong;
};

struct TextColors {
    Color primary;
    Color secondary;
    Color muted;
};

struct AccentColors {
    Color accent;
    Color accent_subtle;
    Color on_accent;
};

struct ControlColors {
    Color interactive_bg;
    Color interactive_fg;
    Color interactive_border;
    Color hover_bg;
    Color hover_fg;
    Color pressed_bg;
    Color pressed_fg;
    Color active_bg;
    Color active_fg;
    Color disabled_bg;
    Color disabled_fg;
    Color disabled_border;
    Color pending_bg;
    Color pending_fg;
    Color pending_indicator;
    Color focus_ring;
};

struct LyricsThemeColors {
    Color active_line;
    Color active_word;
    Color upcoming_line;
    Color previous_line;
    Color instrumental_hint;
    Color overlay_surface;
    Color overlay_text;
    Color overlay_text_secondary;
    Color progress_fill;
    Color progress_track;
};

struct ThemeConfig {
    ThemePreset preset{ThemePreset::dark};
    AdaptiveBaseMode adaptive_base{AdaptiveBaseMode::dark};
    bool adaptive_enabled{true};
    std::optional<Color> custom_accent;
    std::optional<Color> custom_background;
    std::optional<Color> custom_surface;
    std::string font_family{"Segoe UI"};
    float font_scale{1.0f};
    float lyrics_font_scale{1.0f};
    std::optional<TypographyScale> custom_typography;
    OpacitySettings opacity{};
    MotionSettings motion{};
};

struct ResolvedTheme {
    ThemePreset effective_preset{ThemePreset::dark};
    bool is_dark{true};
    bool using_adaptive_palette{false};
    SurfaceColors surfaces;
    TextColors text;
    AccentColors accents;
    ControlColors controls;
    LyricsThemeColors lyrics;
    TypographyScale typography;
    OpacitySettings opacity;
    ResolvedMotion motion;
    std::vector<std::string> validation_notes;
};

/// Built-in base themes.
[[nodiscard]] ResolvedTheme builtin_dark_theme();
[[nodiscard]] ResolvedTheme builtin_light_theme();
[[nodiscard]] ResolvedTheme builtin_oled_theme();

/// Validates and clamps a ThemeConfig (safe against NaN/Inf, out-of-range scales/opacities, empty font family).
[[nodiscard]] ThemeConfig validate_theme_config(
    const ThemeConfig& config,
    std::vector<std::string>* notes = nullptr);

/// Resolves motion preferences into concrete timings and feature flags.
[[nodiscard]] ResolvedMotion resolve_motion(const MotionSettings& motion) noexcept;

/// Derives derived control/lyrics tokens and enforces WCAG contrast across a ResolvedTheme.
void finalize_theme_contrast(ResolvedTheme& theme);

/// Resolves a ThemeConfig without artwork (falls back cleanly to base preset if adaptive).
[[nodiscard]] ResolvedTheme resolve_theme(const ThemeConfig& config);

} // namespace wave::theme
