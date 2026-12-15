#pragma once

#include "wave/theme/color.h"
#include "wave/theme/theme.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace wave::theme {

enum class PixelFormat {
    bgra8_premul,   // Default format matching wave::Cover and Direct2D 32bppPBGRA
    bgra8_straight,
    rgba8_premul,
    rgba8_straight
};

struct ArtworkView {
    const std::uint8_t* pixels{nullptr};
    std::size_t byte_size{};
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t stride_bytes{}; // 0 defaults to width * 4
    PixelFormat format{PixelFormat::bgra8_premul};
};

enum class PaletteStatus {
    ok,
    monochrome,
    low_color,
    transparent_artwork,
    missing_artwork,
    invalid_input
};

struct Swatch {
    Color color{};
    float weight{}; // Fraction of opaque samples in [0.0, 1.0]
};

struct ExtractedPalette {
    PaletteStatus status{PaletteStatus::missing_artwork};
    Color dominant{};
    Color vibrant{};
    Color muted{};
    Color dark_surface{};
    Color light_surface{};
    std::vector<Swatch> swatches;
    float opaque_fraction{0.0f};
    float average_chroma{0.0f};
    float average_lightness{0.0f};
    bool is_monochrome{false};

    [[nodiscard]] bool has_usable_colors() const noexcept {
        return status == PaletteStatus::ok ||
               status == PaletteStatus::monochrome ||
               status == PaletteStatus::low_color;
    }
};

struct PaletteOptions {
    std::uint32_t max_dimension{4096};
    std::uint32_t target_samples{4096};
    std::uint8_t min_alpha{24};
    float min_opaque_fraction{0.05f};
    std::size_t max_swatches{6};
};

/// Extracts a perceptually balanced color palette from decoded album artwork in O(1)-bounded samples.
[[nodiscard]] ExtractedPalette extract_artwork_palette(
    const ArtworkView& artwork,
    const PaletteOptions& options = {});

/// Applies an extracted palette onto a ThemeConfig (falling back cleanly if disabled or unusable).
[[nodiscard]] ResolvedTheme apply_adaptive_palette(
    const ThemeConfig& config,
    const ExtractedPalette& palette);

} // namespace wave::theme
