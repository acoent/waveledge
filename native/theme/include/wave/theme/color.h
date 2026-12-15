#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wave::theme {

/// 8-bit per-channel sRGB color with straight alpha, independent of platform graphics APIs.
struct Color {
    std::uint8_t r{};
    std::uint8_t g{};
    std::uint8_t b{};
    std::uint8_t a{255};

    [[nodiscard]] constexpr bool operator==(const Color&) const noexcept = default;

    [[nodiscard]] static constexpr Color rgb(std::uint8_t cr, std::uint8_t cg, std::uint8_t cb) noexcept {
        return Color{cr, cg, cb, 255};
    }

    [[nodiscard]] static constexpr Color rgba(
        std::uint8_t cr,
        std::uint8_t cg,
        std::uint8_t cb,
        std::uint8_t ca) noexcept {
        return Color{cr, cg, cb, ca};
    }

    [[nodiscard]] static constexpr Color from_rgb24(std::uint32_t rgb24, std::uint8_t alpha = 255) noexcept {
        return Color{
            static_cast<std::uint8_t>((rgb24 >> 16u) & 0xFFu),
            static_cast<std::uint8_t>((rgb24 >> 8u) & 0xFFu),
            static_cast<std::uint8_t>(rgb24 & 0xFFu),
            alpha
        };
    }

    [[nodiscard]] static constexpr Color from_argb32(std::uint32_t argb32) noexcept {
        return Color{
            static_cast<std::uint8_t>((argb32 >> 16u) & 0xFFu),
            static_cast<std::uint8_t>((argb32 >> 8u) & 0xFFu),
            static_cast<std::uint8_t>(argb32 & 0xFFu),
            static_cast<std::uint8_t>((argb32 >> 24u) & 0xFFu)
        };
    }

    [[nodiscard]] constexpr std::uint32_t to_rgb24() const noexcept {
        return (static_cast<std::uint32_t>(r) << 16u) |
               (static_cast<std::uint32_t>(g) << 8u) |
               static_cast<std::uint32_t>(b);
    }

    [[nodiscard]] constexpr std::uint32_t to_argb32() const noexcept {
        return (static_cast<std::uint32_t>(a) << 24u) | to_rgb24();
    }

    [[nodiscard]] constexpr float r_f() const noexcept { return static_cast<float>(r) / 255.0f; }
    [[nodiscard]] constexpr float g_f() const noexcept { return static_cast<float>(g) / 255.0f; }
    [[nodiscard]] constexpr float b_f() const noexcept { return static_cast<float>(b) / 255.0f; }
    [[nodiscard]] constexpr float a_f() const noexcept { return static_cast<float>(a) / 255.0f; }

    [[nodiscard]] constexpr Color with_alpha(std::uint8_t alpha) const noexcept {
        return Color{r, g, b, alpha};
    }

    [[nodiscard]] Color with_opacity(float opacity) const noexcept {
        if (!std::isfinite(opacity)) {
            return *this;
        }
        const float clamped = std::clamp(opacity, 0.0f, 1.0f);
        const auto scaled = static_cast<std::uint8_t>(
            std::lround(static_cast<float>(a) * clamped));
        return Color{r, g, b, scaled};
    }
};

struct LinearRgb {
    float r{};
    float g{};
    float b{};
};

struct Oklab {
    float L{};
    float a{};
    float b{};
};

struct Oklch {
    float L{};
    float C{};
    float h{}; // Radians in [0, 2*pi)
};

/// Color-space conversions (sRGB <-> Linear RGB <-> OKLab <-> OKLCh).
[[nodiscard]] float srgb_channel_to_linear(float c) noexcept;
[[nodiscard]] float linear_channel_to_srgb(float c) noexcept;
[[nodiscard]] LinearRgb srgb_to_linear(Color c) noexcept;
[[nodiscard]] Color linear_to_srgb(LinearRgb lin, std::uint8_t alpha = 255) noexcept;

[[nodiscard]] Oklab linear_to_oklab(LinearRgb lin) noexcept;
[[nodiscard]] LinearRgb oklab_to_linear(Oklab lab) noexcept;
[[nodiscard]] Oklab srgb_to_oklab(Color c) noexcept;
[[nodiscard]] Color oklab_to_srgb(Oklab lab, std::uint8_t alpha = 255) noexcept;

[[nodiscard]] Oklch oklab_to_oklch(Oklab lab) noexcept;
[[nodiscard]] Oklab oklch_to_oklab(Oklch lch) noexcept;
[[nodiscard]] Color oklch_to_srgb_gamut(Oklch lch, std::uint8_t alpha = 255) noexcept;

/// Porter-Duff straight-alpha compositing of `fg` over `bg`.
[[nodiscard]] Color composite_over(Color fg, Color bg) noexcept;

/// Linear-light interpolation between two sRGB colors (`t` clamped to [0, 1]).
[[nodiscard]] Color blend_linear(Color a, Color b, float t) noexcept;

/// WCAG 2.1 relative luminance in [0.0, 1.0].
[[nodiscard]] double relative_luminance(Color c) noexcept;

/// WCAG 2.1 contrast ratio in [1.0, 21.0]. Translucent foregrounds are composited over `bg`.
[[nodiscard]] double contrast_ratio(Color fg, Color bg) noexcept;

/// Chooses the higher-contrast foreground candidate (`dark_ink` vs `light_ink`) on `bg`.
[[nodiscard]] Color pick_readable_foreground(
    Color bg,
    Color dark_ink = Color::from_rgb24(0x10141C),
    Color light_ink = Color::from_rgb24(0xF8FAFF)) noexcept;

/// Adjusts `fg` lightness in OKLCh only if needed to meet `min_ratio` against `bg`.
/// Preserves hue and original color if already compliant; retains `fg.a` on opaque/translucent fills.
[[nodiscard]] Color ensure_contrast(
    Color fg,
    Color bg,
    double min_ratio = 4.5) noexcept;

} // namespace wave::theme
