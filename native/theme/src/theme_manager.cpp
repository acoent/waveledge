#include "wave/theme/theme_manager.h"

namespace wave::theme {

ThemeController::ThemeController(ThemeConfig config)
    : config_(validate_theme_config(config)),
      resolved_(resolve_theme(config_)) {}

void ThemeController::rebuild_resolved() {
    if (adaptive_active() && cached_palette_.has_value()) {
        resolved_ = apply_adaptive_palette(config_, *cached_palette_);
    } else {
        resolved_ = resolve_theme(config_);
    }
}

bool ThemeController::set_config(
    const ThemeConfig& new_config,
    std::uint64_t current_artwork_id,
    const ArtworkView* current_artwork,
    const PaletteOptions& options) {
    config_ = validate_theme_config(new_config);

    if (adaptive_active() && current_artwork_id != 0 && current_artwork != nullptr) {
        if (cached_artwork_id_ != current_artwork_id || !cached_palette_.has_value()) {
            cached_palette_ = extract_artwork_palette(*current_artwork, options);
            cached_artwork_id_ = current_artwork_id;
            ++extraction_count_;
        }
    }

    rebuild_resolved();
    return true;
}

bool ThemeController::update_artwork(
    std::uint64_t artwork_id,
    const ArtworkView& artwork,
    const PaletteOptions& options) {
    if (artwork_id == 0 || !artwork.pixels || artwork.byte_size == 0 ||
        artwork.width == 0 || artwork.height == 0) {
        return clear_artwork();
    }

    // Do not spend CPU extracting palettes when adaptive theming is disabled.
    if (!adaptive_active()) {
        if (cached_artwork_id_ != artwork_id) {
            cached_palette_.reset();
            cached_artwork_id_ = 0;
        }
        return false;
    }

    if (cached_artwork_id_ == artwork_id && cached_palette_.has_value()) {
        return false;
    }

    cached_palette_ = extract_artwork_palette(artwork, options);
    cached_artwork_id_ = artwork_id;
    ++extraction_count_;
    rebuild_resolved();
    return true;
}

bool ThemeController::clear_artwork() {
    if (!cached_palette_.has_value() && cached_artwork_id_ == 0) {
        return false;
    }
    const bool was_using_adaptive = resolved_.using_adaptive_palette;
    cached_palette_.reset();
    cached_artwork_id_ = 0;
    rebuild_resolved();
    return was_using_adaptive;
}

} // namespace wave::theme
