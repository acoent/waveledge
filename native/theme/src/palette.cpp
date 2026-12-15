#include "wave/theme/palette.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace wave::theme {
namespace {

struct QuantBucket {
    std::uint64_t sum_r{};
    std::uint64_t sum_g{};
    std::uint64_t sum_b{};
    std::uint64_t weight{};
};

struct ClusterNode {
    Oklab lab{};
    double weight{};
    float chroma{};
};

ExtractedPalette make_fallback_palette(PaletteStatus status, float opaque_fraction) {
    ExtractedPalette p;
    p.status = status;
    p.dominant = Color::from_rgb24(0x262E40);
    p.vibrant = Color::from_rgb24(0x82E6CB);
    p.muted = Color::from_rgb24(0x74819B);
    p.dark_surface = Color::from_rgb24(0x151923);
    p.light_surface = Color::from_rgb24(0xF4F6FA);
    p.opaque_fraction = opaque_fraction;
    return p;
}

void unpack_pixel(
    const std::uint8_t* px,
    PixelFormat format,
    std::uint8_t& out_r,
    std::uint8_t& out_g,
    std::uint8_t& out_b,
    std::uint8_t& out_a) noexcept {
    std::uint8_t r = 0, g = 0, b = 0, a = 0;
    const bool bgra =
        (format == PixelFormat::bgra8_premul || format == PixelFormat::bgra8_straight);
    const bool premul =
        (format == PixelFormat::bgra8_premul || format == PixelFormat::rgba8_premul);

    if (bgra) {
        b = px[0];
        g = px[1];
        r = px[2];
        a = px[3];
    } else {
        r = px[0];
        g = px[1];
        b = px[2];
        a = px[3];
    }

    if (premul && a > 0 && a < 255) {
        auto unpremul = [a](std::uint8_t c) noexcept -> std::uint8_t {
            const std::uint32_t clamped = std::min<std::uint32_t>(c, a);
            const std::uint32_t val = (clamped * 255u + (a / 2u)) / a;
            return static_cast<std::uint8_t>(std::min<std::uint32_t>(val, 255u));
        };
        r = unpremul(r);
        g = unpremul(g);
        b = unpremul(b);
    }

    out_r = r;
    out_g = g;
    out_b = b;
    out_a = a;
}

double oklab_dist_sq(const Oklab& x, const Oklab& y) noexcept {
    const double dL = static_cast<double>(x.L - y.L);
    const double da = static_cast<double>(x.a - y.a);
    const double db = static_cast<double>(x.b - y.b);
    return dL * dL + da * da + db * db;
}

} // namespace

ExtractedPalette extract_artwork_palette(
    const ArtworkView& artwork,
    const PaletteOptions& options) {
    if (!artwork.pixels || artwork.byte_size == 0 ||
        artwork.width == 0 || artwork.height == 0) {
        return make_fallback_palette(PaletteStatus::missing_artwork, 0.0f);
    }

    if (artwork.width > options.max_dimension || artwork.height > options.max_dimension) {
        return make_fallback_palette(PaletteStatus::invalid_input, 0.0f);
    }

    const std::uint64_t min_stride = static_cast<std::uint64_t>(artwork.width) * 4u;
    const std::uint64_t stride =
        artwork.stride_bytes == 0 ? min_stride : static_cast<std::uint64_t>(artwork.stride_bytes);
    if (stride < min_stride) {
        return make_fallback_palette(PaletteStatus::invalid_input, 0.0f);
    }

    const std::uint64_t required_bytes =
        static_cast<std::uint64_t>(artwork.height - 1u) * stride + min_stride;
    if (artwork.byte_size < required_bytes) {
        return make_fallback_palette(PaletteStatus::invalid_input, 0.0f);
    }

    const std::uint32_t target = std::max<std::uint32_t>(64u, options.target_samples);
    const std::uint64_t total_pixels =
        static_cast<std::uint64_t>(artwork.width) * static_cast<std::uint64_t>(artwork.height);
    const std::uint32_t step = static_cast<std::uint32_t>(std::max<double>(
        1.0,
        std::floor(std::sqrt(static_cast<double>(total_pixels) / static_cast<double>(target)))));

    // 4-bit per channel RGB quantization grid (4096 buckets) with exact weighted RGB sums.
    std::vector<QuantBucket> grid(4096);
    std::uint64_t sampled = 0;
    std::uint64_t opaque_samples = 0;
    std::uint64_t total_weight = 0;

    for (std::uint32_t y = 0; y < artwork.height; y += step) {
        const std::uint8_t* row = artwork.pixels + static_cast<std::size_t>(y) * stride;
        for (std::uint32_t x = 0; x < artwork.width; x += step) {
            ++sampled;
            const std::uint8_t* px = row + static_cast<std::size_t>(x) * 4u;
            std::uint8_t r = 0, g = 0, b = 0, a = 0;
            unpack_pixel(px, artwork.format, r, g, b, a);
            if (a < options.min_alpha) {
                continue;
            }
            ++opaque_samples;
            const std::size_t idx =
                (static_cast<std::size_t>(r >> 4u) << 8u) |
                (static_cast<std::size_t>(g >> 4u) << 4u) |
                static_cast<std::size_t>(b >> 4u);
            auto& bucket = grid[idx];
            const std::uint64_t w = a;
            bucket.sum_r += static_cast<std::uint64_t>(r) * w;
            bucket.sum_g += static_cast<std::uint64_t>(g) * w;
            bucket.sum_b += static_cast<std::uint64_t>(b) * w;
            bucket.weight += w;
            total_weight += w;
        }
    }

    const float opaque_fraction =
        sampled > 0 ? static_cast<float>(opaque_samples) / static_cast<float>(sampled) : 0.0f;
    if (opaque_samples == 0 || total_weight == 0 || opaque_fraction < options.min_opaque_fraction) {
        return make_fallback_palette(PaletteStatus::transparent_artwork, opaque_fraction);
    }

    std::vector<ClusterNode> buckets;
    buckets.reserve(256);
    double sum_chroma = 0.0;
    double sum_L = 0.0;
    for (const auto& qb : grid) {
        if (qb.weight == 0) {
            continue;
        }
        const auto r = static_cast<std::uint8_t>(std::min<std::uint64_t>(255u, qb.sum_r / qb.weight));
        const auto g = static_cast<std::uint8_t>(std::min<std::uint64_t>(255u, qb.sum_g / qb.weight));
        const auto b = static_cast<std::uint8_t>(std::min<std::uint64_t>(255u, qb.sum_b / qb.weight));
        const Oklab lab = srgb_to_oklab(Color::rgb(r, g, b));
        const float c = std::hypot(lab.a, lab.b);
        const double w = static_cast<double>(qb.weight);
        sum_chroma += static_cast<double>(c) * w;
        sum_L += static_cast<double>(lab.L) * w;
        buckets.push_back(ClusterNode{lab, w, c});
    }

    std::sort(
        buckets.begin(),
        buckets.end(),
        [](const ClusterNode& a, const ClusterNode& b) noexcept {
            return a.weight > b.weight;
        });

    if (buckets.size() > 256u) {
        buckets.resize(256u);
    }

    // Stage 1: Merge close buckets in OKLab (radius 0.085) into perceptual proto-clusters.
    constexpr double kMergeRadiusSq = 0.085 * 0.085;
    std::vector<ClusterNode> protos;
    protos.reserve(32);
    for (const auto& b : buckets) {
        std::size_t best_idx = protos.size();
        double best_dist = std::numeric_limits<double>::max();
        for (std::size_t i = 0; i < protos.size(); ++i) {
            const double d2 = oklab_dist_sq(b.lab, protos[i].lab);
            if (d2 < best_dist) {
                best_dist = d2;
                best_idx = i;
            }
        }
        if (best_idx < protos.size() && (best_dist <= kMergeRadiusSq || protos.size() >= 24u)) {
            auto& p = protos[best_idx];
            const double nw = p.weight + b.weight;
            p.lab.L = static_cast<float>((p.lab.L * p.weight + b.lab.L * b.weight) / nw);
            p.lab.a = static_cast<float>((p.lab.a * p.weight + b.lab.a * b.weight) / nw);
            p.lab.b = static_cast<float>((p.lab.b * p.weight + b.lab.b * b.weight) / nw);
            p.weight = nw;
            p.chroma = std::hypot(p.lab.a, p.lab.b);
        } else {
            protos.push_back(b);
        }
    }

    const std::size_t target_k = std::min<std::size_t>(
        std::max<std::size_t>(1, options.max_swatches),
        protos.size());

    // Stage 2: Select diverse salience-weighted seeds (protecting vivid focal accents).
    std::vector<ClusterNode> centers;
    centers.reserve(target_k);
    if (protos.size() <= target_k) {
        centers = protos;
    } else {
        centers.push_back(protos[0]);
        std::vector<bool> chosen(protos.size(), false);
        chosen[0] = true;

        while (centers.size() < target_k) {
            std::size_t next_idx = 0;
            double best_gain = -1.0;
            for (std::size_t i = 0; i < protos.size(); ++i) {
                if (chosen[i]) {
                    continue;
                }
                double min_d2 = std::numeric_limits<double>::max();
                for (const auto& c : centers) {
                    min_d2 = std::min(min_d2, oklab_dist_sq(protos[i].lab, c.lab));
                }
                const double salience =
                    std::sqrt(protos[i].weight) *
                    (1.0 + 2.5 * static_cast<double>(protos[i].chroma)) *
                    min_d2;
                if (salience > best_gain) {
                    best_gain = salience;
                    next_idx = i;
                }
            }
            chosen[next_idx] = true;
            centers.push_back(protos[next_idx]);
        }

        // Stage 3: 4 iterations of weighted K-Means refinement in OKLab.
        std::vector<std::size_t> assign(protos.size(), 0);
        for (int iter = 0; iter < 4; ++iter) {
            for (std::size_t i = 0; i < protos.size(); ++i) {
                std::size_t best_c = 0;
                double best_d2 = std::numeric_limits<double>::max();
                for (std::size_t c = 0; c < centers.size(); ++c) {
                    const double d2 = oklab_dist_sq(protos[i].lab, centers[c].lab);
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best_c = c;
                    }
                }
                assign[i] = best_c;
            }

            std::vector<double> sumL(centers.size(), 0.0);
            std::vector<double> suma(centers.size(), 0.0);
            std::vector<double> sumb(centers.size(), 0.0);
            std::vector<double> sumw(centers.size(), 0.0);
            for (std::size_t i = 0; i < protos.size(); ++i) {
                const std::size_t c = assign[i];
                const double w = protos[i].weight;
                sumL[c] += static_cast<double>(protos[i].lab.L) * w;
                suma[c] += static_cast<double>(protos[i].lab.a) * w;
                sumb[c] += static_cast<double>(protos[i].lab.b) * w;
                sumw[c] += w;
            }
            for (std::size_t c = 0; c < centers.size(); ++c) {
                if (sumw[c] > 0.0) {
                    centers[c].lab = Oklab{
                        static_cast<float>(sumL[c] / sumw[c]),
                        static_cast<float>(suma[c] / sumw[c]),
                        static_cast<float>(sumb[c] / sumw[c])
                    };
                    centers[c].weight = sumw[c];
                    centers[c].chroma = std::hypot(centers[c].lab.a, centers[c].lab.b);
                }
            }
        }
    }

    std::sort(
        centers.begin(),
        centers.end(),
        [](const ClusterNode& a, const ClusterNode& b) noexcept {
            return a.weight > b.weight;
        });

    double cluster_weight_sum = 0.0;
    for (const auto& c : centers) {
        cluster_weight_sum += c.weight;
    }

    ExtractedPalette out;
    out.opaque_fraction = opaque_fraction;
    out.average_chroma = static_cast<float>(sum_chroma / static_cast<double>(total_weight));
    out.average_lightness = static_cast<float>(sum_L / static_cast<double>(total_weight));
    out.swatches.reserve(centers.size());

    float max_chroma = 0.0f;
    for (const auto& c : centers) {
        if (c.weight <= 0.0) {
            continue;
        }
        const Color col = oklab_to_srgb(c.lab, 255);
        const float w_frac =
            cluster_weight_sum > 0.0
                ? static_cast<float>(c.weight / cluster_weight_sum)
                : 0.0f;
        out.swatches.push_back(Swatch{col, w_frac});
        max_chroma = std::max(max_chroma, c.chroma);
    }

    if (out.swatches.empty()) {
        return make_fallback_palette(PaletteStatus::transparent_artwork, opaque_fraction);
    }

    out.dominant = out.swatches.front().color;
    out.is_monochrome = (max_chroma < 0.035f);
    out.status = out.is_monochrome
                     ? PaletteStatus::monochrome
                     : (out.swatches.size() <= 2u ? PaletteStatus::low_color : PaletteStatus::ok);

    // Score clusters for vibrant accent appeal rather than raw pixel frequency.
    std::size_t best_accent_idx = 0;
    double best_accent_score = -1.0;
    for (std::size_t i = 0; i < out.swatches.size(); ++i) {
        const Oklch lch = oklab_to_oklch(srgb_to_oklab(out.swatches[i].color));
        const double chroma_score =
            (lch.C < 0.04f)
                ? 0.12
                : (lch.C <= 0.23f
                       ? static_cast<double>(lch.C / 0.23f)
                       : std::max(0.55, 1.0 - static_cast<double>(lch.C - 0.23f) * 1.5));
        const double light_score =
            1.0 - std::min(1.0, std::abs(static_cast<double>(lch.L) - 0.62) / 0.45);
        const double weight_score = std::sqrt(std::max(0.005, static_cast<double>(out.swatches[i].weight)));
        const double score = (0.58 * chroma_score + 0.24 * light_score + 0.18) * weight_score;
        if (score > best_accent_score) {
            best_accent_score = score;
            best_accent_idx = i;
        }
    }
    out.vibrant = out.swatches[best_accent_idx].color;

    // Pick or synthesize muted tone.
    out.muted = out.dominant;
    for (const auto& sw : out.swatches) {
        const Oklch lch = oklab_to_oklch(srgb_to_oklab(sw.color));
        if (lch.C >= 0.02f && lch.C <= 0.10f && sw.weight >= 0.08f) {
            out.muted = sw.color;
            break;
        }
    }

    // Derive balanced tinted dark and light surfaces capped in chroma so backgrounds never look neon.
    const Oklch dom_lch = oklab_to_oklch(srgb_to_oklab(out.dominant));
    const Oklch vib_lch = oklab_to_oklch(srgb_to_oklab(out.vibrant));
    const float base_hue = (dom_lch.C >= 0.03f) ? dom_lch.h : vib_lch.h;
    const float src_chroma = (dom_lch.C >= 0.03f) ? dom_lch.C : vib_lch.C;

    if (out.is_monochrome) {
        const float dark_L = std::clamp(0.11f + out.average_lightness * 0.06f, 0.11f, 0.16f);
        out.dark_surface = oklch_to_srgb_gamut(Oklch{dark_L, 0.0f, 0.0f});
        out.light_surface = oklch_to_srgb_gamut(Oklch{0.96f, 0.0f, 0.0f});
    } else {
        const float dark_L = std::clamp(0.12f + out.average_lightness * 0.05f, 0.12f, 0.17f);
        const float dark_C = std::min(src_chroma * 0.36f, 0.040f);
        out.dark_surface = oklch_to_srgb_gamut(Oklch{dark_L, dark_C, base_hue});

        const float light_C = std::min(src_chroma * 0.20f, 0.022f);
        out.light_surface = oklch_to_srgb_gamut(Oklch{0.955f, light_C, base_hue});
    }

    return out;
}

ResolvedTheme apply_adaptive_palette(
    const ThemeConfig& config,
    const ExtractedPalette& palette) {
    ResolvedTheme theme = resolve_theme(config);

    if (config.preset != ThemePreset::adaptive || !config.adaptive_enabled) {
        return theme;
    }

    if (!palette.has_usable_colors()) {
        theme.using_adaptive_palette = false;
        theme.validation_notes.emplace_back(
            "Adaptive artwork unusable or missing; using fallback base palette");
        return theme;
    }

    theme.effective_preset = ThemePreset::adaptive;
    theme.using_adaptive_palette = true;

    const bool is_oled = (config.adaptive_base == AdaptiveBaseMode::oled);
    const bool is_light = (config.adaptive_base == AdaptiveBaseMode::light);

    if (!config.custom_background) {
        const Color bg = is_oled
                             ? Color::from_rgb24(0x000000)
                             : (is_light ? palette.light_surface : palette.dark_surface);
        theme.surfaces.background = bg;
        theme.is_dark = !is_light;

        if (!config.custom_surface) {
            if (is_oled) {
                theme.surfaces.surface = blend_linear(bg, palette.dark_surface, 0.72f);
                theme.surfaces.surface_elevated = blend_linear(
                    theme.surfaces.surface, Color::rgb(255, 255, 255), 0.08f);
                theme.surfaces.surface_sunken = Color::from_rgb24(0x06070A);
            } else if (is_light) {
                theme.surfaces.surface = Color::from_rgb24(0xFFFFFF);
                theme.surfaces.surface_elevated = blend_linear(bg, Color::rgb(0, 0, 0), 0.05f);
                theme.surfaces.surface_sunken = blend_linear(bg, Color::rgb(0, 0, 0), 0.09f);
            } else {
                theme.surfaces.surface = blend_linear(bg, Color::rgb(255, 255, 255), 0.075f);
                theme.surfaces.surface_elevated = blend_linear(bg, Color::rgb(255, 255, 255), 0.13f);
                theme.surfaces.surface_sunken = blend_linear(bg, Color::rgb(0, 0, 0), 0.25f);
            }

            theme.surfaces.border = blend_linear(
                bg, is_light ? Color::rgb(0, 0, 0) : Color::rgb(255, 255, 255),
                is_light ? 0.13f : 0.15f);
            theme.surfaces.border_strong = blend_linear(
                bg, is_light ? Color::rgb(0, 0, 0) : Color::rgb(255, 255, 255),
                is_light ? 0.26f : 0.28f);

            theme.controls.interactive_bg = theme.surfaces.surface;
            theme.controls.hover_bg = theme.surfaces.surface_elevated;
            theme.controls.pressed_bg = theme.surfaces.surface_sunken;
            theme.controls.disabled_bg = blend_linear(theme.surfaces.surface, bg, 0.55f);
            theme.controls.interactive_fg = pick_readable_foreground(theme.controls.interactive_bg);
            theme.controls.hover_fg = theme.controls.interactive_fg;
            theme.controls.pressed_fg = theme.controls.interactive_fg;
            theme.controls.disabled_fg = blend_linear(
                theme.controls.interactive_fg, theme.controls.disabled_bg, 0.45f);
            theme.controls.interactive_border = theme.surfaces.border;
            theme.controls.disabled_border = blend_linear(theme.surfaces.border, bg, 0.5f);
            theme.lyrics.progress_track = theme.surfaces.border;
        }

        const Color ink = is_light ? Color::from_rgb24(0x111827) : Color::from_rgb24(0xF8FAFF);
        theme.text.primary = ink;
        theme.text.secondary = blend_linear(ink, bg, 0.22f);
        theme.text.muted = blend_linear(ink, bg, 0.38f);

        theme.lyrics.active_line = ink;
        theme.lyrics.upcoming_line = theme.text.secondary;
        theme.lyrics.previous_line = theme.text.muted;
        theme.lyrics.overlay_text = ink;
        theme.lyrics.overlay_text_secondary = theme.text.secondary;
    }

    if (!config.custom_accent) {
        Color chosen_accent;
        if (palette.is_monochrome) {
            chosen_accent = is_light
                                ? Color::from_rgb24(0x334155)
                                : Color::from_rgb24(0xCBD5E1);
        } else {
            // Clamp excessive hyper-neon chroma while keeping perceptual hue & richness.
            Oklch lch = oklab_to_oklch(srgb_to_oklab(palette.vibrant));
            lch.C = std::min(lch.C, is_light ? 0.19f : 0.20f);
            lch.L = is_light ? std::clamp(lch.L, 0.35f, 0.52f) : std::clamp(lch.L, 0.65f, 0.82f);
            chosen_accent = oklch_to_srgb_gamut(lch);
        }
        theme.accents.accent = chosen_accent;
        theme.controls.active_bg = blend_linear(
            theme.surfaces.surface, chosen_accent, is_light ? 0.16f : 0.22f);
        theme.controls.active_fg = chosen_accent;
    }

    theme.surfaces.overlay_backdrop =
        theme.surfaces.background.with_opacity(theme.opacity.overlay_opacity);
    theme.lyrics.overlay_surface =
        theme.surfaces.surface.with_opacity(theme.opacity.overlay_opacity);

    finalize_theme_contrast(theme);
    return theme;
}

} // namespace wave::theme
