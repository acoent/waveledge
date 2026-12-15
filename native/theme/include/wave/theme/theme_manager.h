#pragma once

#include "wave/theme/palette.h"
#include "wave/theme/theme.h"

#include <cstdint>
#include <optional>

namespace wave::theme {

/// Stateful, render-loop-safe theme coordinator.
/// Caches extracted artwork palettes by artwork identity and skips extraction when adaptive
/// theming is disabled or artwork has not changed.
class ThemeController {
public:
    explicit ThemeController(ThemeConfig config = {});

    [[nodiscard]] const ThemeConfig& config() const noexcept { return config_; }
    [[nodiscard]] const ResolvedTheme& current() const noexcept { return resolved_; }
    [[nodiscard]] const std::optional<ExtractedPalette>& palette() const noexcept { return cached_palette_; }
    [[nodiscard]] std::uint64_t extraction_count() const noexcept { return extraction_count_; }
    [[nodiscard]] std::uint64_t cached_artwork_id() const noexcept { return cached_artwork_id_; }

    /// Updates user theme configuration. Re-resolves theme immediately without re-extracting
    /// if the artwork palette for the current artwork ID is already cached.
    /// Optionally accepts the current artwork in case adaptive mode was just enabled.
    bool set_config(
        const ThemeConfig& new_config,
        std::uint64_t current_artwork_id = 0,
        const ArtworkView* current_artwork = nullptr,
        const PaletteOptions& options = {});

    /// Updates the active artwork. Pass `artwork_id == 0` when cover art is absent.
    /// Extraction is skipped if `artwork_id` matches the cached palette or adaptive mode is off.
    bool update_artwork(
        std::uint64_t artwork_id,
        const ArtworkView& artwork,
        const PaletteOptions& options = {});

    /// Clears cached artwork palette and reverts to base preset when in adaptive mode.
    bool clear_artwork();

private:
    ThemeConfig config_;
    ResolvedTheme resolved_;
    std::optional<ExtractedPalette> cached_palette_;
    std::uint64_t cached_artwork_id_{0};
    std::uint64_t extraction_count_{0};

    [[nodiscard]] bool adaptive_active() const noexcept {
        return config_.preset == ThemePreset::adaptive && config_.adaptive_enabled;
    }
    void rebuild_resolved();
};

} // namespace wave::theme
