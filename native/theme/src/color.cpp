#include "wave/theme/color.h"

#include <algorithm>
#include <cmath>

namespace wave::theme {
namespace {

constexpr float kTwoPi = 6.28318530717958647692f;

bool in_linear_srgb_gamut(LinearRgb lin) noexcept {
    constexpr float kEps = 1e-4f;
    return lin.r >= -kEps && lin.r <= 1.0f + kEps &&
           lin.g >= -kEps && lin.g <= 1.0f + kEps &&
           lin.b >= -kEps && lin.b <= 1.0f + kEps;
}

Color adjust_toward(Oklch lch, float target_l, Color bg, double min_ratio, std::uint8_t alpha) noexcept {
    // Check endpoint first.
    const Color end_color = oklch_to_srgb_gamut(Oklch{target_l, lch.C, lch.h}, alpha);
    const double end_ratio = contrast_ratio(end_color, bg);
    if (end_ratio < min_ratio) {
        return end_color;
    }

    float lo = lch.L;
    float hi = target_l;
    Color best = end_color;
    for (int iter = 0; iter < 16; ++iter) {
        const float mid = 0.5f * (lo + hi);
        const Color candidate = oklch_to_srgb_gamut(Oklch{mid, lch.C, lch.h}, alpha);
        if (contrast_ratio(candidate, bg) >= min_ratio) {
            best = candidate;
            hi = mid; // Move closer to original lightness while preserving contrast.
        } else {
            lo = mid;
        }
    }
    return best;
}

} // namespace

float srgb_channel_to_linear(float c) noexcept {
    if (!std::isfinite(c)) {
        return 0.0f;
    }
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.04045f) ? (c / 12.92f) : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linear_channel_to_srgb(float c) noexcept {
    if (!std::isfinite(c)) {
        return 0.0f;
    }
    c = std::clamp(c, 0.0f, 1.0f);
    return (c <= 0.0031308f) ? (12.92f * c) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
}

LinearRgb srgb_to_linear(Color c) noexcept {
    return LinearRgb{
        srgb_channel_to_linear(c.r_f()),
        srgb_channel_to_linear(c.g_f()),
        srgb_channel_to_linear(c.b_f())
    };
}

Color linear_to_srgb(LinearRgb lin, std::uint8_t alpha) noexcept {
    const auto quantize = [](float v) noexcept -> std::uint8_t {
        const float s = linear_channel_to_srgb(v);
        return static_cast<std::uint8_t>(std::clamp<long>(std::lround(s * 255.0f), 0L, 255L));
    };
    return Color{quantize(lin.r), quantize(lin.g), quantize(lin.b), alpha};
}

Oklab linear_to_oklab(LinearRgb lin) noexcept {
    const float l = 0.4122214708f * lin.r + 0.5363325363f * lin.g + 0.0514459929f * lin.b;
    const float m = 0.2119034982f * lin.r + 0.6806995451f * lin.g + 0.1073969566f * lin.b;
    const float s = 0.0883024619f * lin.r + 0.2817188376f * lin.g + 0.6299787005f * lin.b;

    const float l_ = std::cbrt(std::max(0.0f, l));
    const float m_ = std::cbrt(std::max(0.0f, m));
    const float s_ = std::cbrt(std::max(0.0f, s));

    return Oklab{
        0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_,
        1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_,
        0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_
    };
}

LinearRgb oklab_to_linear(Oklab lab) noexcept {
    const float l_ = lab.L + 0.3963377774f * lab.a + 0.2158037573f * lab.b;
    const float m_ = lab.L - 0.1055613458f * lab.a - 0.0638541728f * lab.b;
    const float s_ = lab.L - 0.0894841775f * lab.a - 1.2914855480f * lab.b;

    const float l = l_ * l_ * l_;
    const float m = m_ * m_ * m_;
    const float s = s_ * s_ * s_;

    return LinearRgb{
        +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
        -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
        -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s
    };
}

Oklab srgb_to_oklab(Color c) noexcept {
    return linear_to_oklab(srgb_to_linear(c));
}

Color oklab_to_srgb(Oklab lab, std::uint8_t alpha) noexcept {
    return linear_to_srgb(oklab_to_linear(lab), alpha);
}

Oklch oklab_to_oklch(Oklab lab) noexcept {
    const float C = std::hypot(lab.a, lab.b);
    float h = std::atan2(lab.b, lab.a);
    if (h < 0.0f) {
        h += kTwoPi;
    }
    return Oklch{lab.L, C, h};
}

Oklab oklch_to_oklab(Oklch lch) noexcept {
    return Oklab{
        lch.L,
        lch.C * std::cos(lch.h),
        lch.C * std::sin(lch.h)
    };
}

Color oklch_to_srgb_gamut(Oklch lch, std::uint8_t alpha) noexcept {
    lch.L = std::clamp(lch.L, 0.0f, 1.0f);
    lch.C = std::max(0.0f, lch.C);

    if (lch.L <= 0.0005f) {
        return Color{0, 0, 0, alpha};
    }
    if (lch.L >= 0.9995f) {
        return Color{255, 255, 255, alpha};
    }

    const LinearRgb direct = oklab_to_linear(oklch_to_oklab(lch));
    if (in_linear_srgb_gamut(direct)) {
        return linear_to_srgb(direct, alpha);
    }

    // Bisect chroma at constant perceptual lightness & hue until inside sRGB gamut.
    float lo = 0.0f;
    float hi = lch.C;
    LinearRgb best = oklab_to_linear(Oklab{lch.L, 0.0f, 0.0f});
    for (int iter = 0; iter < 12; ++iter) {
        const float mid = 0.5f * (lo + hi);
        const LinearRgb cand = oklab_to_linear(oklch_to_oklab(Oklch{lch.L, mid, lch.h}));
        if (in_linear_srgb_gamut(cand)) {
            best = cand;
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return linear_to_srgb(best, alpha);
}

Color composite_over(Color fg, Color bg) noexcept {
    if (fg.a == 255) {
        return fg;
    }
    if (fg.a == 0) {
        return bg;
    }
    const float fa = fg.a_f();
    const float ba = bg.a_f();
    const float out_a = fa + ba * (1.0f - fa);
    if (out_a <= 1e-6f) {
        return Color{0, 0, 0, 0};
    }
    auto mix_ch = [&](float fc, float bc) noexcept -> std::uint8_t {
        const float val = (fc * fa + bc * ba * (1.0f - fa)) / out_a;
        return static_cast<std::uint8_t>(std::clamp<long>(std::lround(val * 255.0f), 0L, 255L));
    };
    return Color{
        mix_ch(fg.r_f(), bg.r_f()),
        mix_ch(fg.g_f(), bg.g_f()),
        mix_ch(fg.b_f(), bg.b_f()),
        static_cast<std::uint8_t>(std::clamp<long>(std::lround(out_a * 255.0f), 0L, 255L))
    };
}

Color blend_linear(Color a, Color b, float t) noexcept {
    if (!std::isfinite(t)) {
        return a;
    }
    t = std::clamp(t, 0.0f, 1.0f);
    const LinearRgb la = srgb_to_linear(a);
    const LinearRgb lb = srgb_to_linear(b);
    const LinearRgb mixed{
        la.r + (lb.r - la.r) * t,
        la.g + (lb.g - la.g) * t,
        la.b + (lb.b - la.b) * t
    };
    const auto alpha = static_cast<std::uint8_t>(
        std::clamp<long>(std::lround(static_cast<float>(a.a) + (static_cast<float>(b.a) - static_cast<float>(a.a)) * t),
                         0L, 255L));
    return linear_to_srgb(mixed, alpha);
}

double relative_luminance(Color c) noexcept {
    const LinearRgb lin = srgb_to_linear(c);
    return 0.2126 * static_cast<double>(lin.r) +
           0.7152 * static_cast<double>(lin.g) +
           0.0722 * static_cast<double>(lin.b);
}

double contrast_ratio(Color fg, Color bg) noexcept {
    const Color opaque_bg = bg.with_alpha(255);
    const Color effective_fg = (fg.a < 255) ? composite_over(fg, opaque_bg) : fg;
    const double l1 = relative_luminance(effective_fg);
    const double l2 = relative_luminance(opaque_bg);
    const double hi = std::max(l1, l2);
    const double lo = std::min(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

Color pick_readable_foreground(Color bg, Color dark_ink, Color light_ink) noexcept {
    const Color opaque_bg = bg.with_alpha(255);
    const double dark_ratio = contrast_ratio(dark_ink, opaque_bg);
    const double light_ratio = contrast_ratio(light_ink, opaque_bg);
    return (light_ratio >= dark_ratio) ? light_ink : dark_ink;
}

Color ensure_contrast(Color fg, Color bg, double min_ratio) noexcept {
    if (!std::isfinite(min_ratio) || min_ratio <= 1.0) {
        return fg;
    }
    min_ratio = std::min(min_ratio, 21.0);
    const Color opaque_bg = bg.with_alpha(255);
    if (contrast_ratio(fg, opaque_bg) >= min_ratio) {
        return fg;
    }

    const Oklch lch = oklab_to_oklch(srgb_to_oklab(fg));
    const double bg_lum = relative_luminance(opaque_bg);
    const float preferred_target = (bg_lum < 0.179) ? 1.0f : 0.0f;
    const float alt_target = (bg_lum < 0.179) ? 0.0f : 1.0f;

    const Color first = adjust_toward(lch, preferred_target, opaque_bg, min_ratio, fg.a);
    if (contrast_ratio(first, opaque_bg) >= min_ratio) {
        return first;
    }
    const Color second = adjust_toward(lch, alt_target, opaque_bg, min_ratio, fg.a);
    return (contrast_ratio(second, opaque_bg) > contrast_ratio(first, opaque_bg))
               ? second
               : first;
}

} // namespace wave::theme
